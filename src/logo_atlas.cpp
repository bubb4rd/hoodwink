#include "hoodwink/logo_atlas.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <system_error>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <wincodec.h>
#endif

namespace hoodwink {

namespace {

#ifdef _WIN32
template <typename T>
struct ComPtr {
    T* ptr = nullptr;
    ComPtr() = default;
    ~ComPtr() { reset(); }
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    void reset() noexcept {
        if (ptr) {
            ptr->Release();
            ptr = nullptr;
        }
    }
    T** put() noexcept {
        reset();
        return &ptr;
    }
    T* operator->() const noexcept { return ptr; }
    explicit operator bool() const noexcept { return ptr != nullptr; }
};

struct WicSession {
    bool need_uninit = false;
    ComPtr<IWICImagingFactory> factory;

    WicSession()
    {
        const HRESULT co_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        need_uninit = (co_hr == S_OK || co_hr == S_FALSE);
        HRESULT hr = CoCreateInstance(
            CLSID_WICImagingFactory2, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(factory.put()));
        if (FAILED(hr)) {
            (void)CoCreateInstance(
                CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                IID_PPV_ARGS(factory.put()));
        }
    }

    ~WicSession()
    {
        factory.reset();
        if (need_uninit) {
            CoUninitialize();
        }
    }
};

bool decode_png_wic_with_factory(IWICImagingFactory* factory,
                                 const std::filesystem::path& path,
                                 RgbaImage& out,
                                 uint32_t max_dim)
{
    if (!factory)
        return false;

    const std::wstring wpath = path.wstring();
    ComPtr<IWICBitmapDecoder> decoder;
    HRESULT hr = factory->CreateDecoderFromFilename(
        wpath.c_str(), nullptr, GENERIC_READ,
        WICDecodeMetadataCacheOnLoad, decoder.put());
    if (FAILED(hr) || !decoder)
        return false;

    ComPtr<IWICBitmapFrameDecode> frame;
    hr = decoder->GetFrame(0, frame.put());
    if (FAILED(hr) || !frame)
        return false;

    UINT w = 0;
    UINT h = 0;
    hr = frame->GetSize(&w, &h);
    if (FAILED(hr) || w == 0 || h == 0 || w > 4096 || h > 4096)
        return false;

    IWICBitmapSource* source = frame.ptr;
    ComPtr<IWICBitmapScaler> scaler;
    if (max_dim > 0u && (w > max_dim || h > max_dim)) {
        const double scale = static_cast<double>(max_dim) / static_cast<double>(std::max(w, h));
        const UINT dw = std::max<UINT>(1u, static_cast<UINT>(std::lround(static_cast<double>(w) * scale)));
        const UINT dh = std::max<UINT>(1u, static_cast<UINT>(std::lround(static_cast<double>(h) * scale)));
        hr = factory->CreateBitmapScaler(scaler.put());
        if (SUCCEEDED(hr) && scaler) {
            hr = scaler->Initialize(frame.ptr, dw, dh, WICBitmapInterpolationModeFant);
            if (FAILED(hr))
                hr = scaler->Initialize(frame.ptr, dw, dh, WICBitmapInterpolationModeHighQualityCubic);
            if (FAILED(hr))
                hr = scaler->Initialize(frame.ptr, dw, dh, WICBitmapInterpolationModeLinear);
            if (SUCCEEDED(hr)) {
                source = scaler.ptr;
                w = dw;
                h = dh;
            }
        }
    }

    ComPtr<IWICFormatConverter> converter;
    hr = factory->CreateFormatConverter(converter.put());
    if (FAILED(hr) || !converter)
        return false;

    hr = converter->Initialize(
        source,
        GUID_WICPixelFormat32bppRGBA,
        WICBitmapDitherTypeNone,
        nullptr,
        0.0,
        WICBitmapPaletteTypeCustom);
    if (FAILED(hr))
        return false;

    const uint32_t stride = w * 4u;
    const size_t total_bytes = static_cast<size_t>(stride) * static_cast<size_t>(h);
    std::vector<uint8_t> pixels(total_bytes);
    hr = converter->CopyPixels(
        nullptr, stride, static_cast<UINT>(total_bytes), pixels.data());
    if (FAILED(hr))
        return false;

    out.width = w;
    out.height = h;
    out.rgba = std::move(pixels);
    return true;
}

bool decode_png_wic(const std::filesystem::path& path, RgbaImage& out, uint32_t max_dim)
{
    WicSession session;
    return decode_png_wic_with_factory(session.factory.ptr, path, out, max_dim);
}
#else
bool decode_png_wic(const std::filesystem::path&, RgbaImage&, uint32_t)
{
    return false;
}
#endif

// Crops transparent border margins so inline wordmarks (e.g. XRO) align cleanly to text baseline.
RgbaImage trim_alpha_bounds(const RgbaImage& src)
{
    if (!src.valid())
        return {};
    uint32_t min_x = src.width;
    uint32_t min_y = src.height;
    uint32_t max_x = 0u;
    uint32_t max_y = 0u;
    for (uint32_t y = 0u; y < src.height; ++y) {
        for (uint32_t x = 0u; x < src.width; ++x) {
            const size_t idx = (static_cast<size_t>(y) * src.width + x) * 4u;
            if (src.rgba[idx + 3u] > 12u) {
                min_x = std::min(min_x, x);
                min_y = std::min(min_y, y);
                max_x = std::max(max_x, x);
                max_y = std::max(max_y, y);
            }
        }
    }
    if (min_x > max_x || min_y > max_y)
        return src;
    const uint32_t cw = max_x - min_x + 1u;
    const uint32_t ch = max_y - min_y + 1u;
    RgbaImage out;
    out.width = cw;
    out.height = ch;
    out.rgba.resize(static_cast<size_t>(cw) * static_cast<size_t>(ch) * 4u, 0u);
    for (uint32_t y = 0u; y < ch; ++y) {
        const size_t src_off = (static_cast<size_t>(min_y + y) * src.width + min_x) * 4u;
        const size_t dst_off = static_cast<size_t>(y) * cw * 4u;
        std::copy_n(src.rgba.data() + src_off, static_cast<size_t>(cw) * 4u, out.rgba.data() + dst_off);
    }
    return out;
}

// Adapts light-ink wordmarks (white letters on transparent) for light frosted surfaces (like
// GTA VI's light grey SMS bubble) by remapping low-saturation bright pixels to rich charcoal
// #181B22 while preserving saturated brand accents (RON orange, Fleeca green, YHT orange, etc.).
RgbaImage make_dark_ink_variant(const RgbaImage& src)
{
    RgbaImage out = trim_alpha_bounds(src);
    if (!out.valid())
        return out;
    const size_t n_px = static_cast<size_t>(out.width) * static_cast<size_t>(out.height);
    for (size_t i = 0; i < n_px; ++i) {
        const size_t off = i * 4u;
        const uint8_t a = out.rgba[off + 3u];
        if (a == 0u)
            continue;
        const float r = static_cast<float>(out.rgba[off + 0u]);
        const float g = static_cast<float>(out.rgba[off + 1u]);
        const float b = static_cast<float>(out.rgba[off + 2u]);
        const float mx = std::max({r, g, b});
        const float mn = std::min({r, g, b});
        const float sat = (mx - mn) / 255.0f;
        const float lum = (0.299f * r + 0.587f * g + 0.114f * b) / 255.0f;
        if (sat < 0.18f && lum > 0.62f) {
            const float t = std::clamp((lum - 0.62f) / 0.24f, 0.0f, 1.0f);
            out.rgba[off + 0u] = static_cast<uint8_t>(std::lround(r * (1.0f - t) + 24.0f * t));
            out.rgba[off + 1u] = static_cast<uint8_t>(std::lround(g * (1.0f - t) + 27.0f * t));
            out.rgba[off + 2u] = static_cast<uint8_t>(std::lround(b * (1.0f - t) + 34.0f * t));
        }
    }
    return out;
}

// Bakes a clean anti-aliased circular badge (size_px x size_px) from any ticker logo.
// If the source has transparent corners/edges (bare emblem like YHT), adds a dark obsidian disc
// behind the scaled emblem so every circular brand logo sits crisply inline on light bubbles.
RgbaImage make_circular_badge(const RgbaImage& src, uint32_t size_px)
{
    RgbaImage out;
    if (!src.valid() || size_px == 0u)
        return out;

    // Detect whether the source is a bare transparent mark (edges mostly transparent) vs a full tile.
    size_t border_opaque = 0u;
    size_t border_total = 0u;
    const uint32_t inset = std::max<uint32_t>(1u, std::min(src.width, src.height) / 6u);
    for (uint32_t y : {inset, src.height - 1u - inset}) {
        for (uint32_t x = inset; x < src.width - inset; x += std::max<uint32_t>(1u, src.width / 12u)) {
            ++border_total;
            if (src.rgba[(static_cast<size_t>(y) * src.width + x) * 4u + 3u] > 180u)
                ++border_opaque;
        }
    }
    const bool bare_emblem = (border_total > 0u) && (border_opaque * 3u < border_total);
    const RgbaImage trimmed = bare_emblem ? trim_alpha_bounds(src) : src;
    const RgbaImage& use = trimmed.valid() ? trimmed : src;

    out.width = size_px;
    out.height = size_px;
    out.rgba.resize(static_cast<size_t>(size_px) * static_cast<size_t>(size_px) * 4u, 0u);

    const float c = static_cast<float>(size_px) * 0.5f;
    const float rad = c - 0.75f;
    const float content_pad = bare_emblem ? (static_cast<float>(size_px) * 0.16f) : 0.0f;
    const float inner_span = std::max(1.0f, static_cast<float>(size_px) - content_pad * 2.0f);
    const float src_max = static_cast<float>(std::max(use.width, use.height));
    const float draw_w = inner_span * (static_cast<float>(use.width) / src_max);
    const float draw_h = inner_span * (static_cast<float>(use.height) / src_max);
    const float draw_x0 = (static_cast<float>(size_px) - draw_w) * 0.5f;
    const float draw_y0 = (static_cast<float>(size_px) - draw_h) * 0.5f;

    for (uint32_t y = 0u; y < size_px; ++y) {
        for (uint32_t x = 0u; x < size_px; ++x) {
            const float dx = static_cast<float>(x) + 0.5f - c;
            const float dy = static_cast<float>(y) + 0.5f - c;
            const float dist = std::sqrt(dx * dx + dy * dy);
            const float cov = std::clamp(0.5f - (dist - rad) / 1.25f, 0.0f, 1.0f);
            if (cov <= 0.001f)
                continue;

            float bg_r = 27.0f, bg_g = 30.0f, bg_b = 38.0f;
            float fg_r = bg_r, fg_g = bg_g, fg_b = bg_b, fg_a = 0.0f;

            const float fx_box = (static_cast<float>(x) + 0.5f - draw_x0) / std::max(1.0f, draw_w);
            const float fy_box = (static_cast<float>(y) + 0.5f - draw_y0) / std::max(1.0f, draw_h);
            if (fx_box >= 0.0f && fx_box <= 1.0f && fy_box >= 0.0f && fy_box <= 1.0f) {
                const float sx_f = fx_box * static_cast<float>(use.width) - 0.5f;
                const float sy_f = fy_box * static_cast<float>(use.height) - 0.5f;
                const int sx0 = std::clamp(static_cast<int>(std::floor(sx_f)), 0, static_cast<int>(use.width) - 1);
                const int sy0 = std::clamp(static_cast<int>(std::floor(sy_f)), 0, static_cast<int>(use.height) - 1);
                const int sx1 = std::min(sx0 + 1, static_cast<int>(use.width) - 1);
                const int sy1 = std::min(sy0 + 1, static_cast<int>(use.height) - 1);
                const float u = std::clamp(sx_f - static_cast<float>(sx0), 0.0f, 1.0f);
                const float v = std::clamp(sy_f - static_cast<float>(sy0), 0.0f, 1.0f);

                auto samp = [&](size_t ch) noexcept -> float {
                    const size_t i00 = (static_cast<size_t>(sy0) * use.width + static_cast<size_t>(sx0)) * 4u + ch;
                    const size_t i10 = (static_cast<size_t>(sy0) * use.width + static_cast<size_t>(sx1)) * 4u + ch;
                    const size_t i01 = (static_cast<size_t>(sy1) * use.width + static_cast<size_t>(sx0)) * 4u + ch;
                    const size_t i11 = (static_cast<size_t>(sy1) * use.width + static_cast<size_t>(sx1)) * 4u + ch;
                    const float top = static_cast<float>(use.rgba[i00]) * (1.0f - u) + static_cast<float>(use.rgba[i10]) * u;
                    const float bot = static_cast<float>(use.rgba[i01]) * (1.0f - u) + static_cast<float>(use.rgba[i11]) * u;
                    return top * (1.0f - v) + bot * v;
                };
                fg_r = samp(0u);
                fg_g = samp(1u);
                fg_b = samp(2u);
                fg_a = std::clamp(samp(3u) / 255.0f, 0.0f, 1.0f);
            }

            float out_r = fg_r * fg_a + bg_r * (1.0f - fg_a);
            float out_g = fg_g * fg_a + bg_g * (1.0f - fg_a);
            float out_b = fg_b * fg_a + bg_b * (1.0f - fg_a);
            const size_t dst = (static_cast<size_t>(y) * size_px + static_cast<size_t>(x)) * 4u;
            out.rgba[dst + 0u] = static_cast<uint8_t>(std::clamp(std::lround(out_r), 0L, 255L));
            out.rgba[dst + 1u] = static_cast<uint8_t>(std::clamp(std::lround(out_g), 0L, 255L));
            out.rgba[dst + 2u] = static_cast<uint8_t>(std::clamp(std::lround(out_b), 0L, 255L));
            out.rgba[dst + 3u] = static_cast<uint8_t>(std::clamp(std::lround(cov * 255.0f), 0L, 255L));
        }
    }
    return out;
}

} // namespace

std::string LogoAtlas::normalize_key(std::string_view key)
{
    std::string s(key);
    for (char& ch : s) {
        ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    }
    return s;
}

bool LogoAtlas::supports_canvas(const vise_draw_api_v1& draw) noexcept
{
    const size_t min_size = offsetof(vise_draw_api_v1, destroy_canvas) + sizeof(draw.destroy_canvas);
    return draw.size >= min_size &&
           draw.create_canvas != nullptr &&
           draw.update_canvas != nullptr &&
           draw.draw_canvas != nullptr &&
           draw.destroy_canvas != nullptr;
}

std::vector<LogoMosaicRect> LogoAtlas::build_mosaic(const RgbaImage& img)
{
    if (!img.valid())
        return {};

    // Aspect-ratio-aware downsample: 36x25 for wide marks like HOODWINK (128x90) so diagonal
    // W-Arrow strokes stay razor sharp, and 24x24 for square 96x96 company badges.
    uint32_t grid_w = 24u;
    uint32_t grid_h = 24u;
    if (img.width > img.height && static_cast<double>(img.width) > static_cast<double>(img.height) * 1.15) {
        grid_w = 36u;
        grid_h = std::clamp<uint32_t>(
            static_cast<uint32_t>(std::lround(36.0 * static_cast<double>(img.height) / static_cast<double>(img.width))),
            16u, 36u);
    } else if (img.height > img.width && static_cast<double>(img.height) > static_cast<double>(img.width) * 1.15) {
        grid_h = 36u;
        grid_w = std::clamp<uint32_t>(
            static_cast<uint32_t>(std::lround(36.0 * static_cast<double>(img.width) / static_cast<double>(img.height))),
            16u, 36u);
    }

    return build_mosaic(img, grid_w, grid_h, 20);
}

std::vector<LogoMosaicRect> LogoAtlas::build_mosaic(const RgbaImage& img, uint32_t grid_w,
                                                    uint32_t grid_h, int alpha_tolerance)
{
    std::vector<LogoMosaicRect> rects;
    std::vector<std::array<uint8_t, 4>> grid(static_cast<size_t>(grid_w) * grid_h);

    for (uint32_t gy = 0; gy < grid_h; ++gy) {
        const uint32_t y0 = (gy * img.height) / grid_h;
        const uint32_t y1 = std::max(y0 + 1u, ((gy + 1u) * img.height) / grid_h);
        for (uint32_t gx = 0; gx < grid_w; ++gx) {
            const uint32_t x0 = (gx * img.width) / grid_w;
            const uint32_t x1 = std::max(x0 + 1u, ((gx + 1u) * img.width) / grid_w);

            double sum_r = 0.0;
            double sum_g = 0.0;
            double sum_b = 0.0;
            double sum_a = 0.0;
            double count = 0.0;
            for (uint32_t sy = y0; sy < y1 && sy < img.height; ++sy) {
                for (uint32_t sx = x0; sx < x1 && sx < img.width; ++sx) {
                    const size_t idx = (static_cast<size_t>(sy) * img.width + sx) * 4u;
                    const double a = static_cast<double>(img.rgba[idx + 3u]) / 255.0;
                    sum_r += static_cast<double>(img.rgba[idx + 0u]) * a;
                    sum_g += static_cast<double>(img.rgba[idx + 1u]) * a;
                    sum_b += static_cast<double>(img.rgba[idx + 2u]) * a;
                    sum_a += a;
                    count += 1.0;
                }
            }
            const size_t gi = static_cast<size_t>(gy) * grid_w + gx;
            const double avg_a = count > 0.0 ? (sum_a / count) : 0.0;
            if (sum_a > 1e-4 && avg_a >= 0.09) {
                grid[gi][0] = static_cast<uint8_t>(std::clamp(std::round(sum_r / sum_a), 0.0, 255.0));
                grid[gi][1] = static_cast<uint8_t>(std::clamp(std::round(sum_g / sum_a), 0.0, 255.0));
                grid[gi][2] = static_cast<uint8_t>(std::clamp(std::round(sum_b / sum_a), 0.0, 255.0));
                grid[gi][3] = static_cast<uint8_t>(std::clamp(std::round(avg_a * 255.0), 0.0, 255.0));
            } else {
                grid[gi] = {0u, 0u, 0u, 0u};
            }
        }
    }

    // Greedy 2D rectangle merging with ±20 channel tolerance + averaged region color.
    constexpr int kTol = 20;
    auto close_px = [alpha_tolerance](const std::array<uint8_t, 4>& a, const std::array<uint8_t, 4>& b) noexcept {
        return std::abs(static_cast<int>(a[0]) - static_cast<int>(b[0])) <= kTol &&
               std::abs(static_cast<int>(a[1]) - static_cast<int>(b[1])) <= kTol &&
               std::abs(static_cast<int>(a[2]) - static_cast<int>(b[2])) <= kTol &&
               std::abs(static_cast<int>(a[3]) - static_cast<int>(b[3])) <= alpha_tolerance;
    };

    std::vector<uint8_t> used(static_cast<size_t>(grid_w) * grid_h, 0u);
    rects.reserve(180);
    const float inv_w = 1.0f / static_cast<float>(grid_w);
    const float inv_h = 1.0f / static_cast<float>(grid_h);

    for (uint32_t y = 0; y < grid_h; ++y) {
        for (uint32_t x = 0; x < grid_w; ++x) {
            const size_t i0 = static_cast<size_t>(y) * grid_w + x;
            if (used[i0] || grid[i0][3] < 24u)
                continue;

            const auto base = grid[i0];
            uint32_t x2 = x + 1u;
            while (x2 < grid_w) {
                const size_t ii = static_cast<size_t>(y) * grid_w + x2;
                if (used[ii] || grid[ii][3] < 24u || !close_px(grid[ii], base))
                    break;
                ++x2;
            }

            uint32_t y2 = y + 1u;
            while (y2 < grid_h) {
                bool row_ok = true;
                for (uint32_t xx = x; xx < x2; ++xx) {
                    const size_t ii = static_cast<size_t>(y2) * grid_w + xx;
                    if (used[ii] || grid[ii][3] < 24u || !close_px(grid[ii], base)) {
                        row_ok = false;
                        break;
                    }
                }
                if (!row_ok)
                    break;
                ++y2;
            }

            uint32_t sr = 0u, sg = 0u, sb = 0u, sa = 0u, n = 0u;
            for (uint32_t yy = y; yy < y2; ++yy) {
                for (uint32_t xx = x; xx < x2; ++xx) {
                    const size_t ii = static_cast<size_t>(yy) * grid_w + xx;
                    used[ii] = 1u;
                    sr += grid[ii][0];
                    sg += grid[ii][1];
                    sb += grid[ii][2];
                    sa += grid[ii][3];
                    ++n;
                }
            }
            if (n == 0u)
                continue;

            const float denom = static_cast<float>(n) * 255.0f;
            rects.push_back(LogoMosaicRect{
                static_cast<float>(x) * inv_w,
                static_cast<float>(y) * inv_h,
                static_cast<float>(x2) * inv_w,
                static_cast<float>(y2) * inv_h,
                static_cast<float>(sr) / denom,
                static_cast<float>(sg) / denom,
                static_cast<float>(sb) / denom,
                static_cast<float>(sa) / denom,
            });
        }
    }

    return rects;
}

bool LogoAtlas::draw_mosaic(const vise_draw_api_v1& draw,
                            const std::vector<LogoMosaicRect>& mosaic,
                            float x, float y, float w, float h,
                            float alpha) noexcept
{
    if (!draw.draw_rect || mosaic.empty() || w <= 0.5f || h <= 0.5f || alpha <= 0.001f)
        return false;
    // Slight 0.35px overlap eliminates hairline seams between merged texel spans at fractional scales.
    for (const auto& rc : mosaic) {
        const float rx = x + rc.u0 * w;
        const float ry = y + rc.v0 * h;
        const float rw = (rc.u1 - rc.u0) * w + 0.35f;
        const float rh = (rc.v1 - rc.v0) * h + 0.35f;
        draw.draw_rect(draw.ctx, rx, ry, rw, rh, rc.r, rc.g, rc.b, rc.a * alpha, 0.0f);
    }
    return true;
}

void LogoAtlas::evict_lru_if_needed(const vise_draw_api_v1& draw)
{
    size_t active_count = 0;
    CtxCanvasSlot* oldest = nullptr;
    for (auto& [k, entry] : images_) {
        auto it = entry.ctx_slots.find(draw.ctx);
        if (it != entry.ctx_slots.end() && it->second.canvas_id != 0) {
            ++active_count;
            if (!oldest || it->second.last_used_seq < oldest->last_used_seq) {
                oldest = &it->second;
            }
        }
    }
    if (active_count >= kMaxActiveCanvases && oldest != nullptr && supports_canvas(draw)) {
        draw.destroy_canvas(draw.ctx, oldest->canvas_id);
        oldest->canvas_id = 0;
    }
}

bool LogoAtlas::load_png_file(std::string_view key,
                              const std::filesystem::path& path,
                              uint32_t max_dim)
{
    RgbaImage img;
    if (!decode_png_wic(path, img, max_dim) || !img.valid()) {
        return false;
    }
    Entry entry;
    entry.mosaic = build_mosaic(img);
    entry.image = std::move(img);
    images_[normalize_key(key)] = std::move(entry);
    return true;
}

size_t LogoAtlas::load_directory(const std::filesystem::path& dir)
{
    std::error_code ec;
    if (!std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec)) {
        return 0;
    }
    size_t loaded = 0;
#ifdef _WIN32
    WicSession session;
#endif
    for (const auto& item : std::filesystem::directory_iterator(dir, ec)) {
        if (!item.is_regular_file(ec)) {
            continue;
        }
        auto ext = item.path().extension().string();
        for (char& c : ext) {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        if (ext != ".png") {
            continue;
        }
        const std::string stem = item.path().stem().string();
#ifdef _WIN32
        RgbaImage img;
        if (decode_png_wic_with_factory(session.factory.ptr, item.path(), img, 0u) && img.valid()) {
            const std::string key = normalize_key(stem);
            if (key == "XRO") {
                RgbaImage wm_xro = trim_alpha_bounds(img);
                if (wm_xro.valid()) {
                    Entry wm_e;
                    wm_e.mosaic = build_mosaic(wm_xro);
                    wm_e.image = wm_xro;
                    images_["WM_XRO"] = std::move(wm_e);
                    RgbaImage wm_xro_dark = make_dark_ink_variant(wm_xro);
                    if (wm_xro_dark.valid()) {
                        Entry wmd;
                        wmd.mosaic = build_mosaic(wm_xro_dark);
                        wmd.image = std::move(wm_xro_dark);
                        images_["WM_XRO_DARK"] = std::move(wmd);
                    }
                }
            }
            Entry entry;
            entry.mosaic = build_mosaic(img);
            entry.image = std::move(img);
            images_[key] = std::move(entry);
            ++loaded;
        }
#else
        if (load_png_file(stem, item.path(), 0u)) {
            ++loaded;
        }
#endif
    }
    return loaded;
}

size_t LogoAtlas::load_brand_extras(const std::filesystem::path& assets_dir)
{
    const std::filesystem::path brands = assets_dir / "brands";
    std::error_code ec;
    if (!std::filesystem::exists(brands, ec) || !std::filesystem::is_directory(brands, ec)) {
        return 0;
    }

    struct ExtraDef {
        const char* key;
        const char* rel_path;
        uint32_t max_dim;
    };
    static constexpr ExtraDef kExtras[] = {
        {"STAMP_BANKRUPT", "apps/bankrupt_stamp.png",          512u},
        {"STAMP_LOWCASH",  "apps/low_cash_stamp.png",          512u},
        {"FIB_BADGE",      "apps/fib_did_it_badge.png",        128u},
        {"FIB_CCTV",       "apps/blip_heat_cctv_active.png",    64u},
        {"WANTED_STAR",    "apps/blip_wanted_star_fill.png",   128u},
        {"BUCKME_ICON",      "apps/app_payment.png",           256u},
        {"BUCKME_ICON_PREM", "apps/app_payment_premium.png",   256u},
        {"BUCKME_CARD_STD",  "apps/buckme_card_standard.png",  256u},
        {"BUCKME_CARD_GOLD", "apps/buckme_card_gold.png",      256u},
        {"BUCKME_CARD_BLK",  "apps/buckme_card_black.png",     256u},
        {"VERIFIED_BADGE", "apps/verified_badge.png",           64u},
        {"WZL_BREAKING",   "wordmarks/WZL_breaking_banner.png",320u},
        {"WEAZEL_BADGE",   "world/weazel_news_badge.png",      128u},
        {"WM_XRO",  "world/xero_gas.png",                      512u},
        {"WM_RON",  "wordmarks/RON_wordmark.png",              512u},
        {"WM_FLC",  "wordmarks/FLC_wordmark.png",              512u},
        {"WM_GP",   "wordmarks/GP_wordmark.png",               512u},
        {"WM_GRP",  "wordmarks/GRP_wordmark.png",              512u},
        {"WM_FLY",  "wordmarks/FLY_wordmark.png",              512u},
        {"WM_VAP",  "wordmarks/VAP_wordmark.png",              512u},
        {"WM_YHT",  "wordmarks/YHT_wordmark.png",              512u},
        {"WM_WZL",  "wordmarks/WZL_wordmark.png",              512u},
        {"WM_BLG",  "wordmarks/BLG_wordmark.png",              512u},
        {"WM_TFS",  "wordmarks/TFS_wordmark.png",              512u},
        {"WM_SCO",  "wordmarks/SCO_wordmark.png",              512u},
        {"WM_BKM",  "wordmarks/BKM_wordmark.png",              512u},
        {"WM_BVS",  "wordmarks/BVS_wordmark.png",              512u},
        {"WM_RME",  "wordmarks/RME_wordmark.png",              512u},
        {"WM_LMB",  "wordmarks/MZB_lombank_wordmark.png",      512u},
        {"WM_ESP",  "wordmarks/ESP_augury_wordmark.png",       512u},
        {"WM_PEG",  "wordmarks/PEG_residences_wordmark.png",   512u},
        {"WM_BOX",  "wordmarks/BOX_genoa_wordmark.png",        512u},
        {"WM_VIC",  "wordmarks/VIC_dacitycoin_wordmark.png",   512u},
    };

    size_t loaded = 0;
#ifdef _WIN32
    WicSession session;
#endif
    for (const auto& def : kExtras) {
        const std::filesystem::path full = brands / def.rel_path;
        if (std::filesystem::exists(full, ec) && std::filesystem::is_regular_file(full, ec)) {
#ifdef _WIN32
            RgbaImage img;
            if (decode_png_wic_with_factory(session.factory.ptr, full, img, def.max_dim) && img.valid()) {
                const std::string norm_k = normalize_key(def.key);
                if (norm_k.starts_with("WM_")) {
                    RgbaImage dark_img = make_dark_ink_variant(img);
                    if (dark_img.valid()) {
                        Entry dark_entry;
                        dark_entry.mosaic = build_mosaic(dark_img);
                        dark_entry.image = std::move(dark_img);
                        images_[norm_k + "_DARK"] = std::move(dark_entry);
                    }
                }
                Entry entry;
                entry.mosaic = build_mosaic(img);
                entry.image = std::move(img);
                images_[norm_k] = std::move(entry);
                ++loaded;
            }
#else
            if (load_png_file(def.key, full, def.max_dim)) {
                ++loaded;
            }
#endif
        }
    }

    // Upgrade 96x96 assets/logos/*.png thumbnails with higher-resolution 256x256 artwork
    // from assets/brands/tickers/*.png whenever available so logos & circle badges stay razor sharp!
    const std::filesystem::path tickers_dir = brands / "tickers";
    if (std::filesystem::exists(tickers_dir, ec) && std::filesystem::is_directory(tickers_dir, ec)) {
        for (const auto& item : std::filesystem::directory_iterator(tickers_dir, ec)) {
            if (!item.is_regular_file(ec))
                continue;
            auto ext = item.path().extension().string();
            for (char& c : ext)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (ext != ".png")
                continue;
            const std::string key = normalize_key(item.path().stem().string());
#ifdef _WIN32
            RgbaImage hi;
            if (decode_png_wic_with_factory(session.factory.ptr, item.path(), hi, 256u) && hi.valid()) {
                auto it = images_.find(key);
                if (it == images_.end() || hi.width > it->second.image.width || hi.height > it->second.image.height) {
                    Entry entry;
                    entry.mosaic = build_mosaic(hi);
                    entry.image = std::move(hi);
                    images_[key] = std::move(entry);
                }
            }
#endif
        }
    }
    return loaded;
}

namespace {

// Center-crops a decoded image to target_w x target_h (aspect-preserving "fill"),
// then bakes anti-aliased rounded corners (radius_px) and a subtle 1px-logical (#FFFFFF1A)
// glass rim straight into RGBA8 so News Brief cards need zero per-frame rounded clipping!
RgbaImage format_event_thumbnail(const RgbaImage& src, uint32_t target_w, uint32_t target_h, float radius_px)
{
    RgbaImage out;
    if (!src.valid() || target_w == 0u || target_h == 0u)
        return out;

    // Aspect-preserving center crop in source space
    const double src_aspect = static_cast<double>(src.width) / static_cast<double>(src.height);
    const double dst_aspect = static_cast<double>(target_w) / static_cast<double>(target_h);
    double crop_x0 = 0.0, crop_y0 = 0.0;
    double crop_w = static_cast<double>(src.width);
    double crop_h = static_cast<double>(src.height);
    if (src_aspect > dst_aspect) {
        crop_w = crop_h * dst_aspect;
        crop_x0 = (static_cast<double>(src.width) - crop_w) * 0.5;
    } else if (src_aspect < dst_aspect) {
        crop_h = crop_w / dst_aspect;
        crop_y0 = (static_cast<double>(src.height) - crop_h) * 0.5;
    }

    out.width = target_w;
    out.height = target_h;
    out.rgba.resize(static_cast<size_t>(target_w) * static_cast<size_t>(target_h) * 4u, 0u);

    const float hw = static_cast<float>(target_w) * 0.5f;
    const float hh = static_cast<float>(target_h) * 0.5f;
    const float rad = std::min(radius_px, std::min(hw, hh));

    for (uint32_t y = 0u; y < target_h; ++y) {
        const double sy_f = crop_y0 + ((static_cast<double>(y) + 0.5) / static_cast<double>(target_h)) * crop_h - 0.5;
        const int sy0 = std::clamp(static_cast<int>(std::floor(sy_f)), 0, static_cast<int>(src.height) - 1);
        const int sy1 = std::min(sy0 + 1, static_cast<int>(src.height) - 1);
        const float fy = static_cast<float>(std::clamp(sy_f - static_cast<double>(sy0), 0.0, 1.0));

        for (uint32_t x = 0u; x < target_w; ++x) {
            // Rounded rectangle signed distance field (negative inside, positive outside)
            const float px = std::abs(static_cast<float>(x) + 0.5f - hw) - (hw - rad);
            const float py = std::abs(static_cast<float>(y) + 0.5f - hh) - (hh - rad);
            const float qx = std::max(px, 0.0f);
            const float qy = std::max(py, 0.0f);
            const float sdf = std::sqrt(qx * qx + qy * qy) + std::min(std::max(px, py), 0.0f) - rad;

            // Smooth 1.25px anti-aliased edge
            const float cov = std::clamp(0.5f - sdf / 1.25f, 0.0f, 1.0f);
            if (cov <= 0.001f)
                continue;

            const double sx_f = crop_x0 + ((static_cast<double>(x) + 0.5) / static_cast<double>(target_w)) * crop_w - 0.5;
            const int sx0 = std::clamp(static_cast<int>(std::floor(sx_f)), 0, static_cast<int>(src.width) - 1);
            const int sx1 = std::min(sx0 + 1, static_cast<int>(src.width) - 1);
            const float fx = static_cast<float>(std::clamp(sx_f - static_cast<double>(sx0), 0.0, 1.0));

            auto sample_ch = [&](size_t ch) noexcept -> float {
                const size_t i00 = (static_cast<size_t>(sy0) * src.width + static_cast<size_t>(sx0)) * 4u + ch;
                const size_t i10 = (static_cast<size_t>(sy0) * src.width + static_cast<size_t>(sx1)) * 4u + ch;
                const size_t i01 = (static_cast<size_t>(sy1) * src.width + static_cast<size_t>(sx0)) * 4u + ch;
                const size_t i11 = (static_cast<size_t>(sy1) * src.width + static_cast<size_t>(sx1)) * 4u + ch;
                const float top = static_cast<float>(src.rgba[i00]) * (1.0f - fx) + static_cast<float>(src.rgba[i10]) * fx;
                const float bot = static_cast<float>(src.rgba[i01]) * (1.0f - fx) + static_cast<float>(src.rgba[i11]) * fx;
                return top * (1.0f - fy) + bot * fy;
            };

            float r = sample_ch(0u);
            float g = sample_ch(1u);
            float b = sample_ch(2u);

            // Subtle inner glass rim (2px at 2x retina = 1px logical, ~11% white)
            if (sdf > -2.2f && sdf <= 0.25f) {
                const float rim = 0.11f;
                r = r * (1.0f - rim) + 255.0f * rim;
                g = g * (1.0f - rim) + 255.0f * rim;
                b = b * (1.0f - rim) + 255.0f * rim;
            }

            const size_t dst = (static_cast<size_t>(y) * target_w + static_cast<size_t>(x)) * 4u;
            out.rgba[dst + 0u] = static_cast<uint8_t>(std::clamp(std::lround(r), 0L, 255L));
            out.rgba[dst + 1u] = static_cast<uint8_t>(std::clamp(std::lround(g), 0L, 255L));
            out.rgba[dst + 2u] = static_cast<uint8_t>(std::clamp(std::lround(b), 0L, 255L));
            out.rgba[dst + 3u] = static_cast<uint8_t>(std::clamp(std::lround(cov * 255.0f), 0L, 255L));
        }
    }
    return out;
}

} // namespace

size_t LogoAtlas::load_event_thumbnails(const std::filesystem::path& assets_dir)
{
    const std::filesystem::path events_dir = assets_dir / "events";
    std::error_code ec;
    if (!std::filesystem::exists(events_dir, ec) || !std::filesystem::is_directory(events_dir, ec)) {
        return 0;
    }

    size_t loaded = 0;
#ifdef _WIN32
    WicSession session;
#endif
    for (const auto& item : std::filesystem::directory_iterator(events_dir, ec)) {
        if (!item.is_regular_file(ec))
            continue;
        auto ext = item.path().extension().string();
        for (char& c : ext)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (ext != ".jpg" && ext != ".jpeg" && ext != ".png")
            continue;

        const std::string key = "EVT_" + normalize_key(item.path().stem().string());
        RgbaImage decoded;
#ifdef _WIN32
        const bool ok = decode_png_wic_with_factory(session.factory.ptr, item.path(), decoded, 256u) && decoded.valid();
#else
        const bool ok = false;
#endif
        if (!ok)
            continue;

        RgbaImage formatted = format_event_thumbnail(decoded, 192u, 176u, 20.0f);
        if (!formatted.valid())
            continue;

        Entry entry;
        entry.mosaic = build_mosaic(formatted);
        entry.image = std::move(formatted);
        images_[key] = std::move(entry);
        ++loaded;
    }
    return loaded;
}

bool LogoAtlas::has_image(std::string_view key) const noexcept
{
    return images_.find(normalize_key(key)) != images_.end();
}

const RgbaImage* LogoAtlas::find_image(std::string_view key) const noexcept
{
    auto it = images_.find(normalize_key(key));
    return (it != images_.end()) ? &it->second.image : nullptr;
}

std::string LogoAtlas::ensure_circle_logo(std::string_view symbol)
{
    if (symbol.empty())
        return {};
    const std::string norm_sym = normalize_key(symbol);
    const std::string cir_key = "CIR_" + norm_sym;
    if (images_.find(cir_key) != images_.end())
        return cir_key;

    auto it = images_.find(norm_sym);
    if (it == images_.end() || !it->second.image.valid())
        return {};

    RgbaImage cir = make_circular_badge(it->second.image, 128u);
    if (!cir.valid())
        return {};

    Entry entry;
    entry.mosaic = build_mosaic(cir);
    entry.image = std::move(cir);
    images_[cir_key] = std::move(entry);
    return cir_key;
}

std::string LogoAtlas::ensure_gta_sms_bubble(uint32_t width_px, uint32_t height_px)
{
    width_px = std::clamp(width_px, 64u, 1024u);
    height_px = std::clamp(height_px, 64u, 1024u);
    const std::string key = "GTA_SMS_BUBBLE_" + std::to_string(width_px) + "X" + std::to_string(height_px);
    if (images_.find(key) != images_.end())
        return key;

    // 2x-scale pixel geometry: left tail extends `tail_w` px left of the main bubble body.
    // Every pixel is evaluated in ONE unified signed-distance field so the bubble + bottom-left
    // curved speech tail share a single seamless frosted-gray alpha with ZERO overlap seams or artifacts.
    const float tail_w = std::max(8.0f, static_cast<float>(width_px) * 0.020f);
    const float bx0 = tail_w;
    const float bx1 = static_cast<float>(width_px) - 2.0f;
    const float by0 = 2.0f;
    const float by1 = static_cast<float>(height_px) - 2.0f;
    const float bw = std::max(16.0f, bx1 - bx0);
    const float bh = std::max(16.0f, by1 - by0);
    const float rad = std::clamp(static_cast<float>(height_px) * 0.072f, 8.0f, 16.0f);
    const float tail_h = rad * 1.55f;

    RgbaImage img;
    img.width = width_px;
    img.height = height_px;
    img.rgba.resize(static_cast<size_t>(width_px) * static_cast<size_t>(height_px) * 4u, 0u);

    // Exact GTA VI native incoming-SMS frosted gray tint & translucency (Screenshot 388 match:
    // muted cool-gray #D2D5D9 at ~80% opacity, subtle top sheen, no blinding white glow).
    const float cx = bx0 + bw * 0.5f;
    const float cy = by0 + bh * 0.5f;
    const float hw = bw * 0.5f;
    const float hh = bh * 0.5f;

    // Evaluate analytical SDF of (rounded rect) UNION (smooth concave bottom-left GTA VI tail)
    auto eval_sdf = [&](float px, float py) noexcept -> float {
        // 1) Main rounded rect (with crisp `rad` corners; bottom-left smoothly transitions into tail)
        const bool bl_quad = (px < bx0 + rad && py > by1 - rad);
        const float r_eff = bl_quad ? (rad * 0.55f) : rad;
        const float qx = std::abs(px - cx) - (hw - r_eff);
        const float qy = std::abs(py - cy) - (hh - r_eff);
        const float rx = std::max(qx, 0.0f);
        const float ry = std::max(qy, 0.0f);
        const float rect_sdf = std::sqrt(rx * rx + ry * ry) + std::min(std::max(qx, qy), 0.0f) - r_eff;

        // 2) Smooth concave bottom-left flicking tail (exact iMessage / GTA VI corner silhouette):
        //    For y in [by1 - tail_h, by1], left boundary curves smoothly from x = bx0 down to x = bx0 - tail_w.
        if (py >= by1 - tail_h - 2.0f && py <= by1 + 2.0f && px >= bx0 - tail_w - 2.0f && px <= bx0 + rad + 2.0f) {
            const float ty = std::clamp((py - (by1 - tail_h)) / tail_h, 0.0f, 1.0f); // 0 at top of tail, 1 at bottom tip
            // Concave power curve: stays flush with left edge, then flicks out smoothly at the very bottom
            const float left_x = bx0 - tail_w * (ty * ty * ty);
            const float d_left = left_x - px;
            const float d_bot = py - by1;
            const float d_top = (by1 - tail_h) - py;
            const float d_right = px - (bx0 + rad);
            const float tail_sdf = std::max({d_left, d_bot, d_top, d_right});
            return std::min(rect_sdf, tail_sdf);
        }
        return rect_sdf;
    };

    for (uint32_t y = 0u; y < height_px; ++y) {
        const float fy = static_cast<float>(y) / static_cast<float>(height_px);
        // Subtle natural vertical frosted tone gradient (#D6D9DD top -> #CCCFD4 bottom)
        const float base_r = 214.0f - fy * 10.0f;
        const float base_g = 217.0f - fy * 10.0f;
        const float base_b = 221.0f - fy * 9.0f;

        for (uint32_t x = 0u; x < width_px; ++x) {
            const float sdf = eval_sdf(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f);
            const float cov = std::clamp(0.5f - sdf / 1.35f, 0.0f, 1.0f);
            if (cov <= 0.001f)
                continue;

            // Whisper-soft outer edge feather, 80% native GTA VI frosted translucency
            const float alpha = cov * 0.80f;
            const size_t dst = (static_cast<size_t>(y) * width_px + static_cast<size_t>(x)) * 4u;
            img.rgba[dst + 0u] = static_cast<uint8_t>(std::clamp(std::lround(base_r), 0L, 255L));
            img.rgba[dst + 1u] = static_cast<uint8_t>(std::clamp(std::lround(base_g), 0L, 255L));
            img.rgba[dst + 2u] = static_cast<uint8_t>(std::clamp(std::lround(base_b), 0L, 255L));
            img.rgba[dst + 3u] = static_cast<uint8_t>(std::clamp(std::lround(alpha * 255.0f), 0L, 255L));
        }
    }

    Entry entry;
    entry.image = std::move(img); // The external overlay builds its mosaic at the displayed size.
    images_[key] = std::move(entry);
    return key;
}

bool LogoAtlas::draw_logo(const vise_draw_api_v1& draw,
                          std::string_view key,
                          float x, float y, float w, float h,
                          float alpha, bool pixel_fit)
{
    ++draw_seq_;

    auto it = images_.find(normalize_key(key));
    if (it == images_.end() || !it->second.image.valid()) {
        return false;
    }
    const float clamped_alpha = std::clamp(alpha, 0.0f, 1.0f);
    if (clamped_alpha <= 0.001f) {
        return true;
    }
    Entry& entry = it->second;
    CtxCanvasSlot& slot = entry.ctx_slots[draw.ctx];
    slot.last_used_seq = draw_seq_;

    // Tier 1: Native VISE ABI 1.10 GPU / D2D canvas (tracked per draw.ctx so switching between
    // 3D Phone D2D rasterizer and VISE DX12 F7/HUD overlay NEVER leaks or thrashes bitmaps!).
    if (supports_canvas(draw)) {
        if (slot.canvas_id == 0 && draw_seq_ >= slot.retry_after_seq) {
            evict_lru_if_needed(draw);
            const uint32_t cid = draw.create_canvas(draw.ctx, entry.image.width, entry.image.height);
            if (cid != 0) {
                const uint32_t stride = entry.image.width * 4u;
                const int32_t ok = draw.update_canvas(
                    draw.ctx, cid, entry.image.rgba.data(), entry.image.rgba.size(), stride);
                if (ok != 0) {
                    slot.canvas_id = cid;
                    mosaic_fallback_active_ = false;
                } else {
                    draw.destroy_canvas(draw.ctx, cid);
                    slot.retry_after_seq = draw_seq_ + 180u;
                }
            } else {
                // External D3D11 overlay fallback returns 0 from create_canvas; retry lazily later.
                slot.retry_after_seq = draw_seq_ + 240u;
            }
        }
        if (slot.canvas_id != 0) {
            if (draw.draw_canvas(draw.ctx, slot.canvas_id, x, y, w, h, 1.0f, 1.0f, 1.0f, clamped_alpha) != 0) {
                return true;
            }
            // Canvas was evicted/invalidated externally; clear stale ID so next frame re-uploads cleanly.
            slot.canvas_id = 0;
            slot.retry_after_seq = draw_seq_ + 1u;
        }
    }

    // Desk SMS uses a single cached grid per asset. Snap shared edges to the same
    // pixel so translucent spans never double-blend along the speech tail.
    if (pixel_fit && draw.draw_rect && w >= 1.0f && h >= 1.0f && w <= 512.0f && h <= 256.0f) {
        const auto gw = static_cast<uint32_t>(std::lround(w));
        const auto gh = static_cast<uint32_t>(std::lround(h));
        if (entry.fitted_w != gw || entry.fitted_h != gh) {
            entry.fitted_mosaic = build_mosaic(entry.image, gw, gh, 3);
            entry.fitted_w = gw;
            entry.fitted_h = gh;
        }
        if (!entry.fitted_mosaic.empty()) {
            mosaic_fallback_active_ = true;
            const float ox = std::round(x), oy = std::round(y);
            for (const auto& rc : entry.fitted_mosaic) {
                const float left = std::round(rc.u0 * gw), top = std::round(rc.v0 * gh);
                draw.draw_rect(draw.ctx, ox + left, oy + top, std::round(rc.u1 * gw) - left,
                               std::round(rc.v1 * gh) - top, rc.r, rc.g, rc.b, rc.a * clamped_alpha, 0.0f);
            }
            return true;
        }
    }

    // Other surfaces use the compact precomputed mosaic.
    if (!entry.mosaic.empty()) {
        mosaic_fallback_active_ = true;
        return draw_mosaic(draw, entry.mosaic, x, y, w, h, clamped_alpha);
    }
    return false;
}

void LogoAtlas::release_gpu(const vise_draw_api_v1* draw)
{
    const bool can_destroy = draw != nullptr && supports_canvas(*draw);
    for (auto& [k, entry] : images_) {
        if (can_destroy) {
            auto it = entry.ctx_slots.find(draw->ctx);
            if (it != entry.ctx_slots.end()) {
                if (it->second.canvas_id != 0)
                    draw->destroy_canvas(draw->ctx, it->second.canvas_id);
                entry.ctx_slots.erase(it);
            }
        } else {
            entry.ctx_slots.clear();
        }
    }
    if (!draw) {
        mosaic_fallback_active_ = false;
    }
}

} // namespace hoodwink
