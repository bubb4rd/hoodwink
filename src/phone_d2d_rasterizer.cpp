#include "hoodwink/phone_d2d_rasterizer.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#endif

namespace hoodwink {

#ifdef _WIN32

namespace {

std::wstring utf8_to_wide(const char* s, size_t len)
{
    if (!s || len == 0u)
        return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, s, static_cast<int>(len), nullptr, 0);
    if (needed <= 0)
        return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, static_cast<int>(len), out.data(), needed);
    return out;
}

DWRITE_FONT_WEIGHT map_weight(int32_t w) noexcept
{
    switch (w) {
    case VISE_TEXT_WEIGHT_BOLD:     return DWRITE_FONT_WEIGHT_BOLD;
    case VISE_TEXT_WEIGHT_SEMIBOLD: return DWRITE_FONT_WEIGHT_SEMI_BOLD;
    default:                        return DWRITE_FONT_WEIGHT_NORMAL;
    }
}

struct D2DCanvasEntry {
    ID2D1Bitmap* bitmap = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    uint64_t last_used = 0;
};

struct CachedTextLayout {
    IDWriteTextLayout* layout = nullptr;
    float width = 0.0f;
    float height = 0.0f;
    uint64_t last_used = 0;
    std::string text;
};

struct CachedGradBrush {
    ID2D1LinearGradientBrush* brush = nullptr;
    uint64_t last_used = 0;
};

uint64_t hash_text_key(const char* data, size_t len, uint32_t qsize, int32_t weight) noexcept
{
    uint64_t h = 14695981039346656037ull;
    for (size_t i = 0; i < len; ++i) {
        h ^= static_cast<uint8_t>(data[i]);
        h *= 1099511628211ull;
    }
    h ^= (static_cast<uint64_t>(qsize) << 16u) ^ static_cast<uint64_t>(static_cast<uint32_t>(weight));
    h *= 1099511628211ull;
    return h;
}

uint64_t hash_grad_key(float r0, float g0, float b0, float a0,
                       float r1, float g1, float b1, float a1) noexcept
{
    auto q8 = [](float v) noexcept -> uint64_t {
        return static_cast<uint64_t>(std::clamp(static_cast<int>(std::lround(v * 255.0f)), 0, 255));
    };
    return q8(r0) | (q8(g0) << 8u) | (q8(b0) << 16u) | (q8(a0) << 24u) |
           (q8(r1) << 32u) | (q8(g1) << 40u) | (q8(b1) << 48u) | (q8(a1) << 56u);
}

} // namespace

struct PhoneD2DRasterizer::Impl {
    bool com_uninit = false;
    IWICImagingFactory* wic = nullptr;
    IWICBitmap* wic_bmp = nullptr;
    ID2D1Factory* d2d = nullptr;
    ID2D1RenderTarget* rt = nullptr;
    ID2D1SolidColorBrush* brush = nullptr;
    ID2D1StrokeStyle* round_stroke = nullptr;
    IDWriteFactory* dwrite = nullptr;
    IDWriteTypography* tabular_typo = nullptr;

    std::unordered_map<uint64_t, IDWriteTextFormat*> text_formats;
    std::unordered_map<uint64_t, CachedTextLayout> text_layouts;
    std::unordered_map<uint64_t, CachedGradBrush> grad_brushes;
    std::unordered_map<uint32_t, D2DCanvasEntry> canvases;
    uint32_t next_canvas_id = 1u;
    uint64_t use_seq = 0u;
    int32_t clip_depth = 0;

    const CachedTextLayout* get_or_create_layout(const char* data, size_t len, float size_px, int32_t weight)
    {
        if (!dwrite || !data || len == 0u || !std::isfinite(size_px) || size_px <= 0.5f)
            return nullptr;
        const float clamped = std::clamp(size_px, 6.0f, 128.0f);
        const uint32_t qsize = static_cast<uint32_t>(std::lround(clamped * 4.0f));
        const uint64_t key = hash_text_key(data, len, qsize, weight);
        if (auto it = text_layouts.find(key); it != text_layouts.end()) {
            if (it->second.text.size() == len && std::memcmp(it->second.text.data(), data, len) == 0) {
                it->second.last_used = ++use_seq;
                return &it->second;
            }
            if (it->second.layout)
                it->second.layout->Release();
            text_layouts.erase(it);
        }

        if (text_layouts.size() >= 512u) {
            auto oldest = text_layouts.end();
            for (auto it = text_layouts.begin(); it != text_layouts.end(); ++it) {
                if (oldest == text_layouts.end() || it->second.last_used < oldest->second.last_used)
                    oldest = it;
            }
            if (oldest != text_layouts.end()) {
                if (oldest->second.layout)
                    oldest->second.layout->Release();
                text_layouts.erase(oldest);
            }
        }

        IDWriteTextFormat* fmt = get_format(size_px, weight);
        if (!fmt)
            return nullptr;
        const std::wstring ws = utf8_to_wide(data, len);
        if (ws.empty())
            return nullptr;
        IDWriteTextLayout* layout = nullptr;
        if (FAILED(dwrite->CreateTextLayout(
                ws.c_str(), static_cast<UINT32>(ws.size()), fmt, 4096.0f, 512.0f, &layout)) ||
            !layout) {
            return nullptr;
        }
        if (tabular_typo) {
            bool has_digit = false;
            for (wchar_t ch : ws) {
                if (ch >= L'0' && ch <= L'9') {
                    has_digit = true;
                    break;
                }
            }
            if (has_digit) {
                const DWRITE_TEXT_RANGE range{0u, static_cast<UINT32>(ws.size())};
                (void)layout->SetTypography(tabular_typo, range);
            }
        }
        DWRITE_TEXT_METRICS tm{};
        (void)layout->GetMetrics(&tm);
        CachedTextLayout entry;
        entry.layout = layout;
        entry.width = tm.widthIncludingTrailingWhitespace;
        entry.height = tm.height;
        entry.last_used = ++use_seq;
        entry.text.assign(data, len);
        auto [ins_it, ok] = text_layouts.emplace(key, std::move(entry));
        return &ins_it->second;
    }

    ID2D1LinearGradientBrush* get_or_create_grad(float r0, float g0, float b0, float a0,
                                                 float r1, float g1, float b1, float a1)
    {
        const uint64_t key = hash_grad_key(r0, g0, b0, a0, r1, g1, b1, a1);
        if (auto it = grad_brushes.find(key); it != grad_brushes.end()) {
            it->second.last_used = ++use_seq;
            return it->second.brush;
        }
        if (grad_brushes.size() >= 64u) {
            auto oldest = grad_brushes.end();
            for (auto it = grad_brushes.begin(); it != grad_brushes.end(); ++it) {
                if (oldest == grad_brushes.end() || it->second.last_used < oldest->second.last_used)
                    oldest = it;
            }
            if (oldest != grad_brushes.end()) {
                if (oldest->second.brush)
                    oldest->second.brush->Release();
                grad_brushes.erase(oldest);
            }
        }
        D2D1_GRADIENT_STOP stops[2]{};
        stops[0].position = 0.0f;
        stops[0].color = D2D1::ColorF(r0, g0, b0, a0);
        stops[1].position = 1.0f;
        stops[1].color = D2D1::ColorF(r1, g1, b1, a1);

        ID2D1GradientStopCollection* coll = nullptr;
        if (FAILED(rt->CreateGradientStopCollection(stops, 2u, &coll)) || !coll)
            return nullptr;
        ID2D1LinearGradientBrush* gbrush = nullptr;
        const HRESULT hr = rt->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(0.0f, 0.0f), D2D1::Point2F(0.0f, 1.0f)),
            coll, &gbrush);
        coll->Release();
        if (FAILED(hr) || !gbrush)
            return nullptr;
        grad_brushes.emplace(key, CachedGradBrush{gbrush, ++use_seq});
        return gbrush;
    }

    IDWriteTextFormat* get_format(float size_px, int32_t weight)
    {
        const float clamped = std::clamp(size_px, 6.0f, 128.0f);
        const uint32_t qsize = static_cast<uint32_t>(std::lround(clamped * 4.0f));
        const uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(weight)) << 32u) | qsize;
        if (auto it = text_formats.find(key); it != text_formats.end()) {
            return it->second;
        }
        IDWriteTextFormat* fmt = nullptr;
        const float actual_px = static_cast<float>(qsize) * 0.25f;
        HRESULT hr = dwrite->CreateTextFormat(
            L"Segoe UI", nullptr, map_weight(weight),
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            actual_px, L"en-us", &fmt);
        if (FAILED(hr) || !fmt)
            return nullptr;
        (void)fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        text_formats.emplace(key, fmt);
        return fmt;
    }

    void evict_canvases_if_needed()
    {
        constexpr size_t kMaxCanvases = 96u;
        while (canvases.size() >= kMaxCanvases) {
            auto oldest = canvases.end();
            for (auto it = canvases.begin(); it != canvases.end(); ++it) {
                if (oldest == canvases.end() || it->second.last_used < oldest->second.last_used) {
                    oldest = it;
                }
            }
            if (oldest == canvases.end())
                break;
            if (oldest->second.bitmap)
                oldest->second.bitmap->Release();
            canvases.erase(oldest);
        }
    }

    static void VISE_CALL cb_draw_rect(
        void* ctx, float x, float y, float w, float h,
        float r, float g, float b, float a, float rounding)
    {
        auto* s = static_cast<Impl*>(ctx);
        if (!s || !s->rt || !s->brush || w <= 0.0f || h <= 0.0f || a <= 0.001f)
            return;
        s->brush->SetColor(D2D1::ColorF(r, g, b, a));
        const D2D1_RECT_F rc = D2D1::RectF(x, y, x + w, y + h);
        if (rounding > 0.25f) {
            const float rad = std::min(rounding, std::min(w, h) * 0.5f);
            s->rt->FillRoundedRectangle(D2D1::RoundedRect(rc, rad, rad), s->brush);
        } else {
            s->rt->FillRectangle(rc, s->brush);
        }
    }

    static void VISE_CALL cb_draw_rect_outline(
        void* ctx, float x, float y, float w, float h,
        float r, float g, float b, float a, float rounding, float thickness)
    {
        auto* s = static_cast<Impl*>(ctx);
        if (!s || !s->rt || !s->brush || w <= 0.0f || h <= 0.0f || a <= 0.001f || thickness <= 0.0f)
            return;
        s->brush->SetColor(D2D1::ColorF(r, g, b, a));
        const float half = thickness * 0.5f;
        const D2D1_RECT_F rc = D2D1::RectF(x + half, y + half, x + w - half, y + h - half);
        if (rounding > 0.25f) {
            const float rad = std::max(0.0f, std::min(rounding - half, std::min(w, h) * 0.5f));
            s->rt->DrawRoundedRectangle(D2D1::RoundedRect(rc, rad, rad), s->brush, thickness);
        } else {
            s->rt->DrawRectangle(rc, s->brush, thickness);
        }
    }

    static void VISE_CALL cb_draw_line(
        void* ctx, float x1, float y1, float x2, float y2,
        float r, float g, float b, float a, float thickness)
    {
        auto* s = static_cast<Impl*>(ctx);
        if (!s || !s->rt || !s->brush || a <= 0.001f || thickness <= 0.0f)
            return;
        s->brush->SetColor(D2D1::ColorF(r, g, b, a));
        s->rt->DrawLine(D2D1::Point2F(x1, y1), D2D1::Point2F(x2, y2),
                        s->brush, thickness, s->round_stroke);
    }

    static void VISE_CALL cb_draw_text_px(
        void* ctx, float x, float y, vise_str_view_t text,
        float size_px, int32_t weight,
        float r, float g, float b, float a, int32_t align)
    {
        auto* s = static_cast<Impl*>(ctx);
        if (!s || !s->rt || !s->brush || !text.data || text.len == 0u || a <= 0.001f)
            return;
        const CachedTextLayout* cached = s->get_or_create_layout(text.data, text.len, size_px, weight);
        if (!cached || !cached->layout)
            return;

        float draw_x = x;
        if (align == VISE_TEXT_ALIGN_CENTER) {
            draw_x -= cached->width * 0.5f;
        } else if (align == VISE_TEXT_ALIGN_RIGHT) {
            draw_x -= cached->width;
        }

        s->brush->SetColor(D2D1::ColorF(r, g, b, a));
        s->rt->DrawTextLayout(D2D1::Point2F(draw_x, y), cached->layout, s->brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    static void VISE_CALL cb_measure_text_px(
        void* ctx, vise_str_view_t text, float size_px, int32_t weight,
        float* out_w, float* out_h)
    {
        auto* s = static_cast<Impl*>(ctx);
        if (out_w) *out_w = 0.0f;
        if (out_h) *out_h = 0.0f;
        if (!s || !text.data || text.len == 0u)
            return;
        const CachedTextLayout* cached = s->get_or_create_layout(text.data, text.len, size_px, weight);
        if (!cached)
            return;
        if (out_w) *out_w = cached->width;
        if (out_h) *out_h = cached->height;
    }

    static void VISE_CALL cb_draw_text(
        void* ctx, float x, float y, vise_str_view_t text,
        float font_scale, float r, float g, float b, float a, int32_t align)
    {
        cb_draw_text_px(ctx, x, y, text, std::max(8.0f, font_scale * 16.0f),
                        VISE_TEXT_WEIGHT_REGULAR, r, g, b, a, align);
    }

    static void VISE_CALL cb_measure_text(
        void* ctx, vise_str_view_t text, float font_scale, float* out_w, float* out_h)
    {
        cb_measure_text_px(ctx, text, std::max(8.0f, font_scale * 16.0f),
                           VISE_TEXT_WEIGHT_REGULAR, out_w, out_h);
    }

    static void VISE_CALL cb_draw_rect_gradient(
        void* ctx, float x, float y, float w, float h,
        float r0, float g0, float b0, float a0,
        float r1, float g1, float b1, float a1, int32_t direction)
    {
        auto* s = static_cast<Impl*>(ctx);
        if (!s || !s->rt || w <= 0.0f || h <= 0.0f)
            return;
        ID2D1LinearGradientBrush* gbrush = s->get_or_create_grad(r0, g0, b0, a0, r1, g1, b1, a1);
        if (!gbrush)
            return;
        gbrush->SetStartPoint(D2D1::Point2F(x, y));
        gbrush->SetEndPoint((direction == VISE_GRADIENT_HORIZONTAL)
                                ? D2D1::Point2F(x + w, y)
                                : D2D1::Point2F(x, y + h));
        s->rt->FillRectangle(D2D1::RectF(x, y, x + w, y + h), gbrush);
    }

    static void VISE_CALL cb_push_clip(void* ctx, float x, float y, float w, float h)
    {
        auto* s = static_cast<Impl*>(ctx);
        if (!s || !s->rt)
            return;
        s->rt->PushAxisAlignedClip(
            D2D1::RectF(x, y, x + std::max(0.0f, w), y + std::max(0.0f, h)),
            D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        ++s->clip_depth;
    }

    static void VISE_CALL cb_pop_clip(void* ctx)
    {
        auto* s = static_cast<Impl*>(ctx);
        if (!s || !s->rt || s->clip_depth <= 0)
            return;
        s->rt->PopAxisAlignedClip();
        --s->clip_depth;
    }

    static uint32_t VISE_CALL cb_create_canvas(void* ctx, uint32_t width, uint32_t height)
    {
        auto* s = static_cast<Impl*>(ctx);
        if (!s || !s->rt || width == 0u || height == 0u || width > 2048u || height > 2048u)
            return 0u;
        s->evict_canvases_if_needed();
        const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        ID2D1Bitmap* bmp = nullptr;
        if (FAILED(s->rt->CreateBitmap(D2D1::SizeU(width, height), props, &bmp)) || !bmp)
            return 0u;
        const uint32_t id = s->next_canvas_id++;
        s->canvases.emplace(id, D2DCanvasEntry{bmp, width, height, ++s->use_seq});
        return id;
    }

    static int32_t VISE_CALL cb_update_canvas(
        void* ctx, uint32_t canvas_id,
        const uint8_t* rgba, size_t byte_len, uint32_t stride_bytes)
    {
        auto* s = static_cast<Impl*>(ctx);
        if (!s || !rgba || canvas_id == 0u)
            return 0;
        auto it = s->canvases.find(canvas_id);
        if (it == s->canvases.end() || !it->second.bitmap)
            return 0;
        const uint32_t w = it->second.width;
        const uint32_t h = it->second.height;
        const uint32_t row_bytes = w * 4u;
        if (stride_bytes < row_bytes || byte_len < static_cast<size_t>(stride_bytes) * static_cast<size_t>(h))
            return 0;

        // Convert straight RGBA8 -> premultiplied BGRA8 for ID2D1Bitmap
        std::vector<uint8_t> pbgra(static_cast<size_t>(row_bytes) * static_cast<size_t>(h));
        for (uint32_t y = 0; y < h; ++y) {
            const uint8_t* src = rgba + static_cast<size_t>(y) * stride_bytes;
            uint8_t* dst = pbgra.data() + static_cast<size_t>(y) * row_bytes;
            for (uint32_t x = 0; x < w; ++x) {
                const uint32_t r = src[x * 4u + 0u];
                const uint32_t g = src[x * 4u + 1u];
                const uint32_t b = src[x * 4u + 2u];
                const uint32_t a = src[x * 4u + 3u];
                dst[x * 4u + 0u] = static_cast<uint8_t>((b * a + 127u) / 255u);
                dst[x * 4u + 1u] = static_cast<uint8_t>((g * a + 127u) / 255u);
                dst[x * 4u + 2u] = static_cast<uint8_t>((r * a + 127u) / 255u);
                dst[x * 4u + 3u] = static_cast<uint8_t>(a);
            }
        }
        const D2D1_RECT_U rect = D2D1::RectU(0u, 0u, w, h);
        const HRESULT hr = it->second.bitmap->CopyFromMemory(&rect, pbgra.data(), row_bytes);
        it->second.last_used = ++s->use_seq;
        return SUCCEEDED(hr) ? 1 : 0;
    }

    static int32_t VISE_CALL cb_draw_canvas(
        void* ctx, uint32_t canvas_id,
        float x, float y, float w, float h,
        float /*r*/, float /*g*/, float /*b*/, float a)
    {
        auto* s = static_cast<Impl*>(ctx);
        if (!s || !s->rt || canvas_id == 0u || w <= 0.0f || h <= 0.0f || a <= 0.001f)
            return 0;
        auto it = s->canvases.find(canvas_id);
        if (it == s->canvases.end() || !it->second.bitmap)
            return 0;
        it->second.last_used = ++s->use_seq;
        s->rt->DrawBitmap(
            it->second.bitmap,
            D2D1::RectF(x, y, x + w, y + h),
            std::clamp(a, 0.0f, 1.0f),
            D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        return 1;
    }

    static void VISE_CALL cb_destroy_canvas(void* ctx, uint32_t canvas_id)
    {
        auto* s = static_cast<Impl*>(ctx);
        if (!s || canvas_id == 0u)
            return;
        auto it = s->canvases.find(canvas_id);
        if (it != s->canvases.end()) {
            if (it->second.bitmap)
                it->second.bitmap->Release();
            s->canvases.erase(it);
        }
    }
};

PhoneD2DRasterizer::PhoneD2DRasterizer() = default;

PhoneD2DRasterizer::~PhoneD2DRasterizer()
{
    shutdown();
}

bool PhoneD2DRasterizer::initialize()
{
    if (impl_ != nullptr)
        return true;

    auto* s = new Impl();
    const HRESULT co_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    s->com_uninit = (co_hr == S_OK || co_hr == S_FALSE);

    HRESULT hr = CoCreateInstance(
        CLSID_WICImagingFactory2, nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&s->wic));
    if (FAILED(hr)) {
        hr = CoCreateInstance(
            CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&s->wic));
    }
    if (FAILED(hr) || !s->wic) {
        impl_ = s;
        shutdown();
        return false;
    }

    hr = s->wic->CreateBitmap(
        kWidth, kHeight, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &s->wic_bmp);
    if (FAILED(hr) || !s->wic_bmp) {
        impl_ = s;
        shutdown();
        return false;
    }

    hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &s->d2d);
    if (FAILED(hr) || !s->d2d) {
        impl_ = s;
        shutdown();
        return false;
    }

    const D2D1_RENDER_TARGET_PROPERTIES rt_props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);
    hr = s->d2d->CreateWicBitmapRenderTarget(s->wic_bmp, rt_props, &s->rt);
    if (FAILED(hr) || !s->rt) {
        impl_ = s;
        shutdown();
        return false;
    }

    s->rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    s->rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    hr = s->rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &s->brush);
    if (FAILED(hr) || !s->brush) {
        impl_ = s;
        shutdown();
        return false;
    }

    const D2D1_STROKE_STYLE_PROPERTIES stroke_props = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
    (void)s->d2d->CreateStrokeStyle(stroke_props, nullptr, 0u, &s->round_stroke);

    hr = DWriteCreateFactory(
        DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown**>(&s->dwrite));
    if (FAILED(hr) || !s->dwrite) {
        impl_ = s;
        shutdown();
        return false;
    }

    if (SUCCEEDED(s->dwrite->CreateTypography(&s->tabular_typo)) && s->tabular_typo) {
        DWRITE_FONT_FEATURE feat{};
        feat.nameTag = DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES;
        feat.parameter = 1u;
        (void)s->tabular_typo->AddFontFeature(feat);
    }

    impl_ = s;
    return true;
}

void PhoneD2DRasterizer::shutdown() noexcept
{
    if (!impl_)
        return;
    Impl* s = impl_;
    impl_ = nullptr;

    for (auto& [k, c] : s->canvases) {
        if (c.bitmap)
            c.bitmap->Release();
    }
    s->canvases.clear();
    for (auto& [k, tl] : s->text_layouts) {
        if (tl.layout)
            tl.layout->Release();
    }
    s->text_layouts.clear();
    for (auto& [k, gb] : s->grad_brushes) {
        if (gb.brush)
            gb.brush->Release();
    }
    s->grad_brushes.clear();
    for (auto& [k, f] : s->text_formats) {
        if (f)
            f->Release();
    }
    s->text_formats.clear();

    if (s->tabular_typo) s->tabular_typo->Release();
    if (s->dwrite)       s->dwrite->Release();
    if (s->round_stroke) s->round_stroke->Release();
    if (s->brush)        s->brush->Release();
    if (s->rt)           s->rt->Release();
    if (s->d2d)          s->d2d->Release();
    if (s->wic_bmp)      s->wic_bmp->Release();
    if (s->wic)          s->wic->Release();
    if (s->com_uninit)   CoUninitialize();
    delete s;
}

bool PhoneD2DRasterizer::initialized() const noexcept
{
    return impl_ != nullptr && impl_->rt != nullptr;
}

bool PhoneD2DRasterizer::render_frame(
    const std::function<void(const vise_draw_api_v1&)>& draw_fn,
    std::vector<uint8_t>& out_rgba8)
{
    if (!impl_ || !impl_->rt || !impl_->wic_bmp || !draw_fn)
        return false;

    Impl* s = impl_;
    s->clip_depth = 0;

    vise_draw_api_v1 api{};
    api.size = sizeof(api);
    api.ctx = s;
    api.viewport_width = static_cast<float>(kWidth);
    api.viewport_height = static_cast<float>(kHeight);
    api.draw_rect = &Impl::cb_draw_rect;
    api.draw_rect_outline = &Impl::cb_draw_rect_outline;
    api.draw_line = &Impl::cb_draw_line;
    api.draw_text = &Impl::cb_draw_text;
    api.measure_text = &Impl::cb_measure_text;
    api.draw_text_px = &Impl::cb_draw_text_px;
    api.measure_text_px = &Impl::cb_measure_text_px;
    api.draw_rect_gradient = &Impl::cb_draw_rect_gradient;
    api.push_clip_rect = &Impl::cb_push_clip;
    api.pop_clip_rect = &Impl::cb_pop_clip;
    api.create_canvas = &Impl::cb_create_canvas;
    api.update_canvas = &Impl::cb_update_canvas;
    api.draw_canvas = &Impl::cb_draw_canvas;
    api.destroy_canvas = &Impl::cb_destroy_canvas;

    s->rt->BeginDraw();
    // Solid Hoodwink OLED Night background (#08090B) so the entire 512x1024 phone glass is opaque
    s->rt->Clear(D2D1::ColorF(0.0314f, 0.0353f, 0.0431f, 1.0f));
    draw_fn(api);
    while (s->clip_depth > 0) {
        s->rt->PopAxisAlignedClip();
        --s->clip_depth;
    }
    const HRESULT end_hr = s->rt->EndDraw();
    if (FAILED(end_hr))
        return false;

    const WICRect lock_rc{0, 0, static_cast<INT>(kWidth), static_cast<INT>(kHeight)};
    IWICBitmapLock* lock = nullptr;
    if (FAILED(s->wic_bmp->Lock(&lock_rc, WICBitmapLockRead, &lock)) || !lock)
        return false;

    UINT buf_sz = 0u;
    UINT stride = 0u;
    BYTE* data = nullptr;
    const bool got = SUCCEEDED(lock->GetStride(&stride)) &&
                     SUCCEEDED(lock->GetDataPointer(&buf_sz, &data)) &&
                     data != nullptr && stride >= kWidth * 4u;
    if (got) {
        const size_t dst_row = static_cast<size_t>(kWidth) * 4u;
        out_rgba8.resize(dst_row * static_cast<size_t>(kHeight));
        for (uint32_t y = 0; y < kHeight; ++y) {
            const auto* src = reinterpret_cast<const uint32_t*>(data + static_cast<size_t>(y) * stride);
            auto* dst = reinterpret_cast<uint32_t*>(out_rgba8.data() + static_cast<size_t>(y) * dst_row);
            for (uint32_t x = 0; x < kWidth; ++x) {
                // Opaque PBGRA8 (B,G,R,255) -> opaque RGBA8 sRGB (R,G,B,255)
                const uint32_t px = src[x];
                dst[x] = 0xFF000000u |
                         ((px & 0x0000FF00u)) |
                         ((px & 0x00FF0000u) >> 16u) |
                         ((px & 0x000000FFu) << 16u);
            }
        }
    }
    lock->Release();
    return got;
}

#else

PhoneD2DRasterizer::PhoneD2DRasterizer() = default;
PhoneD2DRasterizer::~PhoneD2DRasterizer() = default;
bool PhoneD2DRasterizer::initialize() { return false; }
void PhoneD2DRasterizer::shutdown() noexcept {}
bool PhoneD2DRasterizer::initialized() const noexcept { return false; }
bool PhoneD2DRasterizer::render_frame(
    const std::function<void(const vise_draw_api_v1&)>&, std::vector<uint8_t>&)
{
    return false;
}

#endif

} // namespace hoodwink
