#include "hoodwink/engine.hpp"
#include "hoodwink/ui_overlay.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

using namespace Gdiplus;

BYTE to_byte(float v) noexcept
{
    return static_cast<BYTE>(std::clamp(static_cast<int>(std::lround(v * 255.0f)), 0, 255));
}

std::wstring utf8_to_wide(std::string_view s)
{
    if (s.empty())
        return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0)
        return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

void build_rounded_rect(GraphicsPath& path, float x, float y, float w, float h, float r)
{
    r = std::clamp(r, 0.0f, std::min(w, h) * 0.5f);
    if (r < 0.5f) {
        path.AddRectangle(RectF(x, y, w, h));
        return;
    }
    const float d = r * 2.0f;
    path.AddArc(x, y, d, d, 180.0f, 90.0f);
    path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

struct GdiDrawBackend {
    Graphics* g = nullptr;
    float vw = 1920.0f;
    float vh = 1080.0f;
    std::vector<GraphicsState> clip_stack;
    struct CanvasTex {
        uint32_t w = 0;
        uint32_t h = 0;
        std::vector<uint8_t> bgra;
        std::unique_ptr<Bitmap> bmp;
    };
    std::unordered_map<uint32_t, CanvasTex> canvases;
    uint32_t next_id = 1;

    static FontStyle weight_to_style(int32_t w) noexcept
    {
        return (w == VISE_TEXT_WEIGHT_BOLD || w == VISE_TEXT_WEIGHT_SEMIBOLD) ? FontStyleBold : FontStyleRegular;
    }

    static bool looks_numeric(std::string_view s) noexcept
    {
        if (s.empty())
            return false;
        int digits = 0;
        for (char c : s) {
            if (c >= '0' && c <= '9')
                ++digits;
            else if (c != '$' && c != '+' && c != '-' && c != '.' && c != ',' && c != '%' && c != ' ' && c != ':')
                return false;
        }
        return digits > 0;
    }

    static std::unique_ptr<Font> make_font(std::string_view text, float size_px, int32_t weight)
    {
        const bool mono = looks_numeric(text) && size_px <= 16.5f;
        const wchar_t* fam = mono ? L"Cascadia Mono" : L"Segoe UI";
        FontFamily ff(fam);
        if (!ff.IsAvailable()) {
            FontFamily fallback(L"Segoe UI");
            return std::make_unique<Font>(&fallback, size_px, weight_to_style(weight), UnitPixel);
        }
        return std::make_unique<Font>(&ff, size_px, weight_to_style(weight), UnitPixel);
    }
};

void VISE_CALL gd_draw_rect(void* ctx, float x, float y, float w, float h,
                            float r, float g, float b, float a, float rounding)
{
    auto* bk = static_cast<GdiDrawBackend*>(ctx);
    SolidBrush brush(Color(to_byte(a), to_byte(r), to_byte(g), to_byte(b)));
    if (rounding > 0.5f) {
        GraphicsPath path;
        build_rounded_rect(path, x, y, w, h, rounding);
        bk->g->FillPath(&brush, &path);
    } else {
        bk->g->FillRectangle(&brush, x, y, w, h);
    }
}

void VISE_CALL gd_draw_outline(void* ctx, float x, float y, float w, float h,
                               float r, float g, float b, float a, float rounding, float thickness)
{
    auto* bk = static_cast<GdiDrawBackend*>(ctx);
    Pen pen(Color(to_byte(a), to_byte(r), to_byte(g), to_byte(b)), thickness);
    if (rounding > 0.5f) {
        GraphicsPath path;
        build_rounded_rect(path, x, y, w, h, rounding);
        bk->g->DrawPath(&pen, &path);
    } else {
        bk->g->DrawRectangle(&pen, x, y, w, h);
    }
}

void VISE_CALL gd_draw_line(void* ctx, float x1, float y1, float x2, float y2,
                            float r, float g, float b, float a, float thickness)
{
    auto* bk = static_cast<GdiDrawBackend*>(ctx);
    Pen pen(Color(to_byte(a), to_byte(r), to_byte(g), to_byte(b)), thickness);
    pen.SetStartCap(LineCapRound);
    pen.SetEndCap(LineCapRound);
    bk->g->DrawLine(&pen, x1, y1, x2, y2);
}

void VISE_CALL gd_draw_text_px(void* ctx, float x, float y, vise_str_view_t text,
                               float size_px, int32_t weight,
                               float r, float g, float b, float a, int32_t align)
{
    auto* bk = static_cast<GdiDrawBackend*>(ctx);
    const std::string_view sv(text.data ? text.data : "", text.len);
    const std::wstring ws = utf8_to_wide(sv);
    if (ws.empty())
        return;

    auto font = GdiDrawBackend::make_font(sv, size_px, weight);
    SolidBrush brush(Color(to_byte(a), to_byte(r), to_byte(g), to_byte(b)));
    StringFormat fmt(StringFormat::GenericTypographic());
    fmt.SetFormatFlags(fmt.GetFormatFlags() | StringFormatFlagsMeasureTrailingSpaces);
    if (align == VISE_TEXT_ALIGN_CENTER)
        fmt.SetAlignment(StringAlignmentCenter);
    else if (align == VISE_TEXT_ALIGN_RIGHT)
        fmt.SetAlignment(StringAlignmentFar);
    else
        fmt.SetAlignment(StringAlignmentNear);

    bk->g->DrawString(ws.c_str(), static_cast<INT>(ws.size()), font.get(), PointF(x, y), &fmt, &brush);
}

void VISE_CALL gd_measure_text_px(void* ctx, vise_str_view_t text, float size_px, int32_t weight,
                                  float* out_w, float* out_h)
{
    auto* bk = static_cast<GdiDrawBackend*>(ctx);
    const std::string_view sv(text.data ? text.data : "", text.len);
    const std::wstring ws = utf8_to_wide(sv);
    auto font = GdiDrawBackend::make_font(sv, size_px, weight);
    StringFormat fmt(StringFormat::GenericTypographic());
    fmt.SetFormatFlags(fmt.GetFormatFlags() | StringFormatFlagsMeasureTrailingSpaces);
    RectF bounds;
    bk->g->MeasureString(ws.c_str(), static_cast<INT>(ws.size()), font.get(), PointF(0.0f, 0.0f), &fmt, &bounds);
    if (out_w) *out_w = bounds.Width;
    if (out_h) *out_h = bounds.Height > 1.0f ? bounds.Height : size_px * 1.25f;
}

void VISE_CALL gd_draw_text(void* ctx, float x, float y, vise_str_view_t text, float scale,
                            float r, float g, float b, float a, int32_t align)
{
    gd_draw_text_px(ctx, x, y, text, 16.0f * scale, VISE_TEXT_WEIGHT_REGULAR, r, g, b, a, align);
}

void VISE_CALL gd_measure_text(void* ctx, vise_str_view_t text, float scale, float* out_w, float* out_h)
{
    gd_measure_text_px(ctx, text, 16.0f * scale, VISE_TEXT_WEIGHT_REGULAR, out_w, out_h);
}

void VISE_CALL gd_draw_grad(void* ctx, float x, float y, float w, float h,
                            float r0, float g0, float b0, float a0,
                            float r1, float g1, float b1, float a1, int32_t dir)
{
    auto* bk = static_cast<GdiDrawBackend*>(ctx);
    PointF p0(x, y);
    PointF p1 = (dir == VISE_GRADIENT_HORIZONTAL) ? PointF(x + w, y) : PointF(x, y + h);
    LinearGradientBrush br(p0, p1,
                           Color(to_byte(a0), to_byte(r0), to_byte(g0), to_byte(b0)),
                           Color(to_byte(a1), to_byte(r1), to_byte(g1), to_byte(b1)));
    bk->g->FillRectangle(&br, x, y, w, h);
}

void VISE_CALL gd_push_clip(void* ctx, float x, float y, float w, float h)
{
    auto* bk = static_cast<GdiDrawBackend*>(ctx);
    bk->clip_stack.push_back(bk->g->Save());
    bk->g->SetClip(RectF(x, y, w, h), CombineModeIntersect);
}

void VISE_CALL gd_pop_clip(void* ctx)
{
    auto* bk = static_cast<GdiDrawBackend*>(ctx);
    if (!bk->clip_stack.empty()) {
        bk->g->Restore(bk->clip_stack.back());
        bk->clip_stack.pop_back();
    }
}

uint32_t VISE_CALL gd_create_canvas(void* ctx, uint32_t w, uint32_t h)
{
    auto* bk = static_cast<GdiDrawBackend*>(ctx);
    const uint32_t id = bk->next_id++;
    GdiDrawBackend::CanvasTex tex;
    tex.w = w;
    tex.h = h;
    bk->canvases[id] = std::move(tex);
    return id;
}

int32_t VISE_CALL gd_update_canvas(void* ctx, uint32_t id, const uint8_t* rgba, size_t len, uint32_t stride)
{
    auto* bk = static_cast<GdiDrawBackend*>(ctx);
    auto it = bk->canvases.find(id);
    if (it == bk->canvases.end() || !rgba || len < static_cast<size_t>(stride) * it->second.h)
        return 0;
    auto& tex = it->second;
    tex.bgra.resize(static_cast<size_t>(tex.w) * static_cast<size_t>(tex.h) * 4u);
    for (uint32_t y = 0; y < tex.h; ++y) {
        const uint8_t* src = rgba + static_cast<size_t>(y) * stride;
        uint8_t* dst = tex.bgra.data() + static_cast<size_t>(y) * tex.w * 4u;
        for (uint32_t x = 0; x < tex.w; ++x) {
            dst[x * 4 + 0] = src[x * 4 + 2]; // B
            dst[x * 4 + 1] = src[x * 4 + 1]; // G
            dst[x * 4 + 2] = src[x * 4 + 0]; // R
            dst[x * 4 + 3] = src[x * 4 + 3]; // A
        }
    }
    tex.bmp = std::make_unique<Bitmap>(static_cast<INT>(tex.w), static_cast<INT>(tex.h),
                                       static_cast<INT>(tex.w * 4u), PixelFormat32bppARGB,
                                       tex.bgra.data());
    return 1;
}

int32_t VISE_CALL gd_draw_canvas(void* ctx, uint32_t id, float x, float y, float w, float h,
                                 float r, float g, float b, float a)
{
    auto* bk = static_cast<GdiDrawBackend*>(ctx);
    auto it = bk->canvases.find(id);
    if (it == bk->canvases.end() || !it->second.bmp || a <= 0.001f)
        return 0;
    ColorMatrix cm{};
    cm.m[0][0] = std::clamp(r, 0.0f, 1.0f);
    cm.m[1][1] = std::clamp(g, 0.0f, 1.0f);
    cm.m[2][2] = std::clamp(b, 0.0f, 1.0f);
    cm.m[3][3] = std::clamp(a, 0.0f, 1.0f);
    cm.m[4][4] = 1.0f;
    ImageAttributes attrs;
    attrs.SetColorMatrix(&cm, ColorMatrixFlagsDefault, ColorAdjustTypeBitmap);
    bk->g->DrawImage(it->second.bmp.get(),
                     RectF(x, y, w, h),
                     0.0f, 0.0f,
                     static_cast<float>(it->second.w),
                     static_cast<float>(it->second.h),
                     UnitPixel, &attrs);
    return 1;
}

void VISE_CALL gd_destroy_canvas(void* ctx, uint32_t id)
{
    static_cast<GdiDrawBackend*>(ctx)->canvases.erase(id);
}

bool get_png_encoder(CLSID& out_clsid)
{
    UINT num = 0, size = 0;
    GetImageEncodersSize(&num, &size);
    if (size == 0)
        return false;
    std::vector<uint8_t> buf(size);
    auto* info = reinterpret_cast<ImageCodecInfo*>(buf.data());
    GetImageEncoders(num, size, info);
    for (UINT i = 0; i < num; ++i) {
        if (wcscmp(info[i].MimeType, L"image/png") == 0) {
            out_clsid = info[i].Clsid;
            return true;
        }
    }
    return false;
}

void write_resized_png(Bitmap& src, const std::filesystem::path& out_path, int max_w)
{
    CLSID png_clsid{};
    if (!get_png_encoder(png_clsid))
        return;

    const int sw = static_cast<int>(src.GetWidth());
    const int sh = static_cast<int>(src.GetHeight());
    int dw = sw;
    int dh = sh;
    if (sw > max_w) {
        dw = max_w;
        dh = std::max(1, static_cast<int>(std::lround(static_cast<double>(sh) * max_w / sw)));
    }

    Bitmap dst(dw, dh, PixelFormat32bppARGB);
    Graphics dg(&dst);
    dg.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    dg.SetSmoothingMode(SmoothingModeHighQuality);
    dg.DrawImage(&src, Rect(0, 0, dw, dh), 0, 0, sw, sh, UnitPixel);
    dst.Save(out_path.wstring().c_str(), &png_clsid, nullptr);
}

uint32_t VISE_CALL gd_create_canvas_fail(void*, uint32_t, uint32_t)
{
    return 0u; // Simulates Tequila External D3D11 overlay (frame_gen_compat = safe)
}

vise_draw_api_v1 make_gdi_draw_api(GdiDrawBackend& bk, float vw, float vh, bool simulate_external_d3d11 = false)
{
    bk.vw = vw;
    bk.vh = vh;
    // D3D11 samples at pixel centers. Align GDI+ so adjacent whole-pixel
    // rectangles do not get antialiased against each other.
    if (simulate_external_d3d11)
        bk.g->SetPixelOffsetMode(PixelOffsetModeHalf);
    vise_draw_api_v1 d{};
    d.size = sizeof(d);
    d.ctx = &bk;
    d.viewport_width = vw;
    d.viewport_height = vh;
    d.draw_rect = &gd_draw_rect;
    d.draw_rect_outline = &gd_draw_outline;
    d.draw_line = &gd_draw_line;
    d.draw_text = &gd_draw_text;
    d.measure_text = &gd_measure_text;
    d.draw_text_px = &gd_draw_text_px;
    d.measure_text_px = &gd_measure_text_px;
    d.draw_rect_gradient = &gd_draw_grad;
    d.push_clip_rect = &gd_push_clip;
    d.pop_clip_rect = &gd_pop_clip;
    d.create_canvas = simulate_external_d3d11 ? &gd_create_canvas_fail : &gd_create_canvas;
    d.update_canvas = &gd_update_canvas;
    d.draw_canvas = &gd_draw_canvas;
    d.destroy_canvas = &gd_destroy_canvas;
    return d;
}

std::unique_ptr<Bitmap> render_single_phone(hoodwink::HoodwinkOverlay& ov,
                                            hoodwink::HoodwinkEngine& eng,
                                            hoodwink::PhoneScreen screen,
                                            const std::string& sym,
                                            float scrub_ratio = -1.0f,
                                            bool simulate_external_d3d11 = false,
                                            bool gamepad_focus = false)
{
    // Render cleanly in a 1080x960 frame so Phone scale = 1.0, then crop cleanly around Phone
    auto bmp = std::make_unique<Bitmap>(448, 868, PixelFormat32bppARGB);
    Graphics g(bmp.get());
    g.SetSmoothingMode(SmoothingModeHighQuality);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
    g.Clear(Color(255, 13, 15, 19));

    GdiDrawBackend bk;
    bk.g = &g;
    // Viewport width 940 / height 956 -> scale = min(920*0.88/810, 904*0.44/392) = 1.00 exactly!
    // Use 448x956 portrait-ish viewport? No: with portrait vw < vh, max_w_ratio=0.90 ->
    // min(832*0.88/810=0.904, 412*0.90/392=0.946) -> fits cleanly centered inside 448x868!
    const vise_draw_api_v1 api = make_gdi_draw_api(bk, 448.0f, 868.0f, simulate_external_d3d11);

    ov.set_mode(hoodwink::OverlayMode::Phone);
    ov.select_symbol(sym);
    ov.set_phone_screen(screen);
    ov.set_force_scrub_ratio(scrub_ratio);
    ov.set_gamepad_mode_for_preview(gamepad_focus, gamepad_focus ? 2 : 0);
    hoodwink::OverlayInputState in{};
    ov.render(api, eng, &in);
    ov.set_force_scrub_ratio(-1.0f);
    ov.set_gamepad_mode_for_preview(false, 0);
    ov.shutdown(&api);
    return bmp;
}

} // namespace

int main(int argc, char** argv)
{
    const std::filesystem::path out_dir =
        (argc >= 2) ? std::filesystem::path(argv[1])
                    : (std::filesystem::path(HOODWINK_SOURCE_DIR) / "build" / "ui_previews");
    std::filesystem::create_directories(out_dir);
    // Optional filenames after the output directory limit which previews are overwritten.
    const auto save_resized_png = [&](Bitmap& src, const std::filesystem::path& path, int max_w) {
        if (argc > 2 && std::none_of(argv + 2, argv + argc, [&](const char* name) {
                return path.filename() == name;
            }))
            return;
        write_resized_png(src, path, max_w);
    };

    GdiplusStartupInput gsi;
    ULONG_PTR gdi_token = 0;
    GdiplusStartup(&gdi_token, &gsi, nullptr);

    {
        using namespace hoodwink;
        const std::filesystem::path root = HOODWINK_SOURCE_DIR;
        const std::filesystem::path save_path = std::filesystem::temp_directory_path() / "hoodwink_preview_save.json";
        std::error_code ec;
        std::filesystem::remove(save_path, ec);

        OfflineBankAdapter bank(27500.0);
        HoodwinkEngine eng;
        eng.initialize(root / "config", save_path, &bank);

        // Seed realistic trading narrative matching the FigCraft After — Tells pass!
        (void)eng.execute_command(CmdBuyShares{"LTD", 40});
        for (int i = 0; i < 16; ++i)
            (void)eng.tick(3.0);

        (void)eng.execute_command(CmdBuyOption{"RON", OptionKind::Put, 46.0, 24.0, 3});
        for (int i = 0; i < 6; ++i)
            (void)eng.tick(2.0);

        HoodwinkOverlay ov;
        const size_t logos = ov.initialize(root / "assets" / "logos");
        std::printf("Loaded %zu real brand logos for preview render\n", logos);

        // 1) Pre-blast Home (with Chart Inspection scrub) + Markets (simulated External D3D11 mosaic + Gamepad!)
        auto p_home = render_single_phone(ov, eng, PhoneScreen::Home, "RON", 0.56f, true, false);
        auto p_markets = render_single_phone(ov, eng, PhoneScreen::Markets, "RON", -1.0f, true, true);

        // Trigger RON Vice Dale depot hit -> crash RON, pump rival LTD, spike IV & FIB heat!
        (void)eng.execute_command(CmdTriggerDebugSabotage{"RON", 0.15, "RON depot hit in Vice Dale"});
        for (int i = 0; i < 4; ++i)
            (void)eng.tick(0.5);

        auto p_ron_crash = render_single_phone(ov, eng, PhoneScreen::TickerDetail, "RON", -1.0f, true, false);

        // Board 1: Phone Core (rendered through exact External D3D11 Mosaic Logo fallback + Scroll Controls + Gamepad Focus!)
        {
            Bitmap board(448 * 3 + 32, 868 + 20, PixelFormat32bppARGB);
            Graphics bg(&board);
            bg.Clear(Color(255, 13, 15, 19));
            bg.DrawImage(p_home.get(), 8, 10);
            bg.DrawImage(p_markets.get(), 448 + 16, 10);
            bg.DrawImage(p_ron_crash.get(), 896 + 24, 10);
            save_resized_png(board, out_dir / "preview_phone_core.png", 900);
        }

        // 2) Options Chain + Review Put + Feed + Live Activity HUD stack
        ov.set_option_strategy(OptionStrategy::BuyPut);
        ov.set_order_contracts(3);
        auto p_options = render_single_phone(ov, eng, PhoneScreen::OptionsChain, "RON");
        auto p_review = render_single_phone(ov, eng, PhoneScreen::ReviewOption, "RON");
        auto p_feed = render_single_phone(ov, eng, PhoneScreen::Feed, "RON");

        // Opt-in Live Activity HUD stack (OFF by default; enabled here for preview verification)
        auto p_hud = std::make_unique<Bitmap>(460, 540, PixelFormat32bppARGB);
        {
            Graphics hg(p_hud.get());
            hg.SetSmoothingMode(SmoothingModeHighQuality);
            hg.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
            hg.Clear(Color(255, 13, 15, 19));
            GdiDrawBackend bk;
            bk.g = &hg;
            const vise_draw_api_v1 api = make_gdi_draw_api(bk, 460.0f, 920.0f, true);
            ov.set_live_hud_enabled(true);
            ov.set_mode(OverlayMode::Hidden);
            OverlayInputState in{};
            ov.render(api, eng, &in);
            ov.set_live_hud_enabled(false);
            ov.shutdown(&api);
        }

        // Board 2: Trade & Feed & Live Activity HUD
        {
            Bitmap board(448 * 3 + 32, 858 + 20, PixelFormat32bppARGB);
            Graphics bg(&board);
            bg.Clear(Color(255, 13, 15, 19));
            bg.DrawImage(p_options.get(), 8, 10);
            bg.DrawImage(p_review.get(), 448 + 16, 10);
            bg.DrawImage(p_feed.get(), 896 + 24, 10);
            save_resized_png(board, out_dir / "preview_phone_trade_feed.png", 900);
        }

        // Save crisp Live Activity HUD cards PNG (400x480)
        save_resized_png(*p_hud, out_dir / "preview_live_hud.png", 440);

        // 3) Expanded Larger F7 Terminal: Chart & Intel (simulated External D3D11 mosaic + Gamepad bar!)
        {
            Bitmap bmp(1360, 860, PixelFormat32bppARGB);
            Graphics g(&bmp);
            g.SetSmoothingMode(SmoothingModeHighQuality);
            g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
            g.Clear(Color(255, 13, 15, 19));
            GdiDrawBackend bk;
            bk.g = &g;
            const vise_draw_api_v1 api = make_gdi_draw_api(bk, 1360.0f, 860.0f, true);
            ov.set_mode(OverlayMode::ExpandedF7);
            ov.set_f7_tab(F7CenterTab::ChartIntel);
            ov.select_symbol("RON");
            ov.set_company_preview_symbol("");
            ov.set_gamepad_mode_for_preview(true, 0);
            OverlayInputState in{};
            ov.render(api, eng, &in);
            ov.set_gamepad_mode_for_preview(false, 0);
            ov.shutdown(&api);
            save_resized_png(bmp, out_dir / "preview_f7_chart.png", 900);
        }

        // 4) Expanded Larger F7 Terminal: Options Chain (1240x796 -> 900px wide)
        {
            Bitmap bmp(1240, 796, PixelFormat32bppARGB);
            Graphics g(&bmp);
            g.SetSmoothingMode(SmoothingModeHighQuality);
            g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
            g.Clear(Color(255, 13, 15, 19));
            GdiDrawBackend bk;
            bk.g = &g;
            const vise_draw_api_v1 api = make_gdi_draw_api(bk, 1240.0f, 796.0f);
            ov.set_mode(OverlayMode::ExpandedF7);
            ov.set_f7_tab(F7CenterTab::OptionsChain);
            ov.select_symbol("RON");
            ov.set_company_preview_symbol("");
            OverlayInputState in{};
            ov.render(api, eng, &in);
            ov.shutdown(&api);
            save_resized_png(bmp, out_dir / "preview_f7_options.png", 900);
        }

        // 5) Expanded F7 + Floating Company Preview Popover (1240x796 -> 900px wide)
        {
            Bitmap bmp(1240, 796, PixelFormat32bppARGB);
            Graphics g(&bmp);
            g.SetSmoothingMode(SmoothingModeHighQuality);
            g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
            g.Clear(Color(255, 13, 15, 19));
            GdiDrawBackend bk;
            bk.g = &g;
            const vise_draw_api_v1 api = make_gdi_draw_api(bk, 1240.0f, 796.0f);
            ov.set_mode(OverlayMode::ExpandedF7);
            ov.set_f7_tab(F7CenterTab::ChartIntel);
            ov.select_symbol("RON");
            ov.set_company_preview_symbol("RON");
            OverlayInputState in{};
            ov.render(api, eng, &in);
            ov.shutdown(&api);
            save_resized_png(bmp, out_dir / "preview_f7_preview_modal.png", 900);
        }

        // 6) Track 1-3 V2 Feature Showcase Previews (Full GPU Canvas + Brand Art)
        ov.set_company_preview_symbol("");
        {
            auto p_home_v2 = render_single_phone(ov, eng, PhoneScreen::Home, "RON", -1.0f, false, false);
            save_resized_png(*p_home_v2, out_dir / "phone_home_v2.png", 448);

            auto p_ron_news = render_single_phone(ov, eng, PhoneScreen::TickerDetail, "RON", -1.0f, false, false);
            save_resized_png(*p_ron_news, out_dir / "phone_news_brief_v2.png", 448);

            auto p_pos_det = render_single_phone(ov, eng, PhoneScreen::PositionDetail, "RON", -1.0f, false, false);
            save_resized_png(*p_pos_det, out_dir / "phone_position_detail.png", 448);

            // 3-panel Interactive Onboarding showcases (Row 1 + Row 2 states matching FigCraft!)
            auto save_ob_board = [&](const std::filesystem::path& path,
                                     Bitmap* a, Bitmap* b, Bitmap* c) {
                Bitmap board(448 * 3 + 32, 868 + 20, PixelFormat32bppARGB);
                Graphics bg(&board);
                bg.Clear(Color(255, 13, 15, 19));
                bg.DrawImage(a, 8, 10);
                bg.DrawImage(b, 448 + 16, 10);
                bg.DrawImage(c, 896 + 24, 10);
                save_resized_png(board, path, 900);
            };

            ov.set_onboarding_state_for_preview(0, 0, 1, 0, false, -1);
            auto ob0 = render_single_phone(ov, eng, PhoneScreen::Onboarding, "RON", -1.0f, false, false);
            ov.set_onboarding_state_for_preview(1, 0, 1, 0, false, -1);
            auto ob1 = render_single_phone(ov, eng, PhoneScreen::Onboarding, "RON", -1.0f, false, false);
            ov.set_onboarding_state_for_preview(2, 0, 1, 0, false, -1);
            auto ob2 = render_single_phone(ov, eng, PhoneScreen::Onboarding, "RON", -1.0f, false, false);
            save_ob_board(out_dir / "phone_onboarding.png", ob0.get(), ob1.get(), ob2.get());

            ov.set_onboarding_state_for_preview(3, 0, 1, 0, false, -1);
            auto ob3 = render_single_phone(ov, eng, PhoneScreen::Onboarding, "RON", -1.0f, false, false);
            ov.set_onboarding_state_for_preview(4, 0, 1, 0, false, -1);
            auto ob4_front = render_single_phone(ov, eng, PhoneScreen::Onboarding, "RON", -1.0f, false, false);
            ov.set_onboarding_state_for_preview(4, 0, 1, 0, true, -1);
            auto ob4_flip = render_single_phone(ov, eng, PhoneScreen::Onboarding, "RON", -1.0f, false, false);
            save_ob_board(out_dir / "phone_onboarding_finale.png", ob3.get(), ob4_front.get(), ob4_flip.get());

            ov.set_onboarding_state_for_preview(1, 1, 1, 0, false, -1);
            auto ob1_hit = render_single_phone(ov, eng, PhoneScreen::Onboarding, "RON", -1.0f, false, false);
            ov.set_onboarding_state_for_preview(1, 2, 1, 0, false, -1);
            auto ob1_reb = render_single_phone(ov, eng, PhoneScreen::Onboarding, "RON", -1.0f, false, false);
            ov.set_onboarding_state_for_preview(3, 0, 2, 2, false, 1);
            auto ob3_hot = render_single_phone(ov, eng, PhoneScreen::Onboarding, "RON", -1.0f, false, false);
            save_ob_board(out_dir / "phone_onboarding_states.png", ob1_hit.get(), ob1_reb.get(), ob3_hot.get());
        }

        // Live HUD Insider Payday shot (Fresh RON sabotage while holding profitable RON Puts)
        {
            (void)eng.execute_command(CmdTriggerDebugSabotage{"RON", 0.16, "RON refinery hit at Port Vice"});
            for (int i = 0; i < 3; ++i)
                (void)eng.tick(0.5);

            Bitmap bmp(460, 560, PixelFormat32bppARGB);
            Graphics hg(&bmp);
            hg.SetSmoothingMode(SmoothingModeHighQuality);
            hg.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
            hg.Clear(Color(255, 13, 15, 19));
            GdiDrawBackend bk;
            bk.g = &hg;
            const vise_draw_api_v1 api = make_gdi_draw_api(bk, 460.0f, 920.0f, false);
            ov.set_live_hud_enabled(true);
            ov.set_mode(OverlayMode::Hidden);
            OverlayInputState in{};
            ov.render(api, eng, &in);
            ov.set_live_hud_enabled(false);
            ov.shutdown(&api);
            save_resized_png(bmp, out_dir / "live_hud_payday.png", 460);
        }

        // F7 Terminal V2 shot (Equity+P&L top bar, Multi-Position Card, Watchlist+GPS+Catalyst)
        {
            Bitmap bmp(1360, 860, PixelFormat32bppARGB);
            Graphics g(&bmp);
            g.SetSmoothingMode(SmoothingModeHighQuality);
            g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
            g.Clear(Color(255, 13, 15, 19));
            GdiDrawBackend bk;
            bk.g = &g;
            const vise_draw_api_v1 api = make_gdi_draw_api(bk, 1360.0f, 860.0f, false);
            ov.set_mode(OverlayMode::ExpandedF7);
            ov.set_f7_tab(F7CenterTab::ChartIntel);
            ov.select_symbol("RON");
            ov.set_company_preview_symbol("");
            OverlayInputState in{};
            ov.render(api, eng, &in);
            ov.shutdown(&api);
            save_resized_png(bmp, out_dir / "f7_terminal_v2.png", 900);
        }

        // High FIB Scrutiny Atmosphere shot (escalate FIB heat >= 80% with repeated insider hits)
        {
            (void)eng.execute_command(CmdBuyOption{"FLC", OptionKind::Put, 120.0, 24.0, 5});
            (void)eng.execute_command(CmdTriggerDebugSabotage{"FLC", 0.16, "Fleeca vault breach in Vice Beach"});
            for (int i = 0; i < 4; ++i) (void)eng.tick(0.5);
            (void)eng.execute_command(CmdBuyOption{"LTD", OptionKind::Put, 60.0, 24.0, 5});
            (void)eng.execute_command(CmdTriggerDebugSabotage{"LTD", 0.16, "LTD tanker convoy ambushed"});
            for (int i = 0; i < 4; ++i) (void)eng.tick(0.5);
            (void)eng.execute_command(CmdBuyOption{"MZB", OptionKind::Put, 160.0, 24.0, 8});
            (void)eng.execute_command(CmdTriggerDebugSabotage{"MZB", 0.16, "Maze Bank downtown breach"});
            for (int i = 0; i < 4; ++i) (void)eng.tick(0.5);
            (void)eng.execute_command(CmdBuyOption{"RON", OptionKind::Put, 44.0, 24.0, 6});
            (void)eng.execute_command(CmdTriggerDebugSabotage{"RON", 0.16, "RON Balsero pipeline blast"});
            for (int i = 0; i < 4; ++i) (void)eng.tick(0.5);

            HoodwinkOverlay fib_ov;
            fib_ov.initialize(root / "assets" / "logos");
            auto p_fib = render_single_phone(fib_ov, eng, PhoneScreen::Home, "FLC", -1.0f, false, false);
            save_resized_png(*p_fib, out_dir / "phone_fib_scrutiny.png", 448);

            // Focused App Takeover 16:9 viewport preview (showing centered Phone + dark scrim + drop shadow + hint bar)
            Bitmap fbmp(1600, 900, PixelFormat32bppARGB);
            Graphics fg(&fbmp);
            fg.SetSmoothingMode(SmoothingModeHighQuality);
            fg.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
            // Simulate a blurred Leonida street backdrop behind the scrim
            LinearGradientBrush street(Point(0, 0), Point(1600, 900), Color(255, 42, 34, 48), Color(255, 22, 36, 44));
            fg.FillRectangle(&street, 0, 0, 1600, 900);
            GdiDrawBackend fbk;
            fbk.g = &fg;
            const vise_draw_api_v1 fapi = make_gdi_draw_api(fbk, 1600.0f, 900.0f, false);
            fib_ov.open_from_native_phone(PhoneDockRect{true, 1240.0f, 400.0f, 280.0f, 436.0f});
            fib_ov.set_phone_screen(PhoneScreen::Home);
            fib_ov.set_gamepad_mode_for_preview(true, 0);
            OverlayInputState fin{};
            fib_ov.render(fapi, eng, &fin);
            fib_ov.shutdown(&fapi);
            save_resized_png(fbmp, out_dir / "preview_focused_takeover.png", 900);
        }

        // Hoodwink Desk GTA VI Incoming Text Bubbles (all 4 variants rendered by actual C++ HUD)
        {
            const auto render_sms_tile = [&](const DeskSmsMessage& msg, bool external) -> std::unique_ptr<Bitmap> {
                auto tile = std::make_unique<Bitmap>(360, 220, PixelFormat32bppARGB);
                Graphics tg(tile.get());
                tg.SetSmoothingMode(SmoothingModeHighQuality);
                tg.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
                LinearGradientBrush bg(Point(0, 0), Point(360, 220), Color(255, 58, 54, 49), Color(255, 29, 28, 26));
                tg.FillRectangle(&bg, 0, 0, 360, 220);

                HoodwinkOverlay sms_ov;
                sms_ov.initialize(root / "assets" / "logos");
                sms_ov.set_live_hud_enabled(false);
                sms_ov.set_mode(OverlayMode::Hidden);
                sms_ov.push_desk_sms(msg);

                GdiDrawBackend sbk;
                sbk.g = &tg;
                // Viewport sized so bottom-right anchor (right=24, bottom=132) centers the 248px bubble cleanly
                const vise_draw_api_v1 sapi = make_gdi_draw_api(sbk, 316.0f, 326.0f, external);
                OverlayInputState sin{};
                sms_ov.render(sapi, eng, &sin);
                sms_ov.shutdown(&sapi);
                return tile;
            };

            DeskSmsMessage m_dig{};
            m_dig.kind = DeskSmsKind::PortfolioDigest;
            m_dig.equity_usd = 2725775.0;
            m_dig.pnl_usd = 328000.0;
            m_dig.open_count = 1;
            m_dig.lead_symbol = "XRO";
            m_dig.lead_pnl_usd = 328000.0;
            m_dig.top1_symbol = "YHT";
            m_dig.top1_pct = 21.5;
            m_dig.fib_heat_pct = 76;

            DeskSmsMessage m_mkt{};
            m_mkt.kind = DeskSmsKind::MarketCheck;
            m_mkt.top1_symbol = "RON";
            m_mkt.top1_pct = -15.0;
            m_mkt.top2_symbol = "LTD";
            m_mkt.top2_pct = 10.7;
            m_mkt.cash_usd = 1948774.0;

            DeskSmsMessage m_fill{};
            m_fill.kind = DeskSmsKind::TradeFill;
            m_fill.fill_action = "Bought 5x";
            m_fill.fill_symbol = "RON";
            m_fill.fill_detail = "$45P (2D)";
            m_fill.fill_unit_price = 2.84;
            m_fill.fill_total_usd = 1420.0;

            DeskSmsMessage m_fib{};
            m_fib.kind = DeskSmsKind::FibCompliance;
            m_fib.compliance_symbol = "FLC";
            m_fib.alt_symbol = "FLY";
            m_fib.fib_heat_pct = 76;

            for (bool external : {false, true}) {
                Bitmap grid(756, 476, PixelFormat32bppARGB);
                Graphics gg(&grid);
                gg.Clear(Color(255, 11, 13, 17));
                gg.DrawImage(render_sms_tile(m_dig, external).get(), 12, 12);
                gg.DrawImage(render_sms_tile(m_mkt, external).get(), 384, 12);
                gg.DrawImage(render_sms_tile(m_fill, external).get(), 12, 244);
                gg.DrawImage(render_sms_tile(m_fib, external).get(), 384, 244);
                save_resized_png(grid, out_dir / (external ? "desk_sms_external.png" : "desk_sms_bubbles.png"), 756);
            }

            // Also render Fleeca TickerDetail to verify fixed un-squished Fleeca wordmark!
            HoodwinkOverlay flc_ov;
            flc_ov.initialize(root / "assets" / "logos");
            auto p_flc = render_single_phone(flc_ov, eng, PhoneScreen::TickerDetail, "FLC", -1.0f, false, false);
            save_resized_png(*p_flc, out_dir / "phone_flc_ticker.png", 448);

            // Render Phone Places + Phone $VOOD Targets Sheet side-by-side (actual C++ renderer!)
            {
                auto render_phone_custom = [&](auto&& setup_fn) {
                    auto bmp = std::make_unique<Bitmap>(448, 858, PixelFormat32bppARGB);
                    Graphics g(bmp.get());
                    g.SetSmoothingMode(SmoothingModeHighQuality);
                    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
                    g.Clear(Color(255, 13, 15, 19));
                    GdiDrawBackend bk;
                    bk.g = &g;
                    const vise_draw_api_v1 api = make_gdi_draw_api(bk, 448.0f, 858.0f, false);
                    HoodwinkOverlay pov;
                    pov.initialize(root / "assets" / "logos");
                    pov.set_mode(OverlayMode::Phone);
                    setup_fn(pov);
                    OverlayInputState in{};
                    pov.render(api, eng, &in);
                    pov.shutdown(&api);
                    return bmp;
                };

                auto p_places = render_phone_custom([](HoodwinkOverlay& pov) {
                    pov.set_phone_screen(PhoneScreen::Markets);
                    pov.set_phone_markets_places_mode(true);
                    pov.set_gamepad_mode_for_preview(true, 1);
                });
                auto p_sheet = render_phone_custom([](HoodwinkOverlay& pov) {
                    pov.select_symbol("VOOD");
                    pov.set_phone_screen(PhoneScreen::TickerDetail);
                    pov.set_phone_targets_sheet_open(true);
                    pov.set_gamepad_mode_for_preview(true, 0);
                });
                Bitmap board(448 * 2 + 24, 858 + 20, PixelFormat32bppARGB);
                Graphics bg(&board);
                bg.Clear(Color(255, 13, 15, 19));
                bg.DrawImage(p_places.get(), 8, 10);
                bg.DrawImage(p_sheet.get(), 448 + 16, 10);
                save_resized_png(board, out_dir / "preview_phone_targets.png", 900);
            }

            // Render F7 Targets Tab (Places mode + Companies mode with gamepad bar!)
            for (bool comp_mode : {false, true}) {
                Bitmap bmp(1240, 796, PixelFormat32bppARGB);
                Graphics g(&bmp);
                g.SetSmoothingMode(SmoothingModeHighQuality);
                g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
                g.Clear(Color(255, 13, 15, 19));
                GdiDrawBackend bk;
                bk.g = &g;
                const vise_draw_api_v1 api = make_gdi_draw_api(bk, 1240.0f, 796.0f, false);
                HoodwinkOverlay fov;
                fov.initialize(root / "assets" / "logos");
                fov.set_mode(OverlayMode::ExpandedF7);
                fov.set_f7_tab(F7CenterTab::Targets);
                fov.set_f7_targets_company_mode(comp_mode);
                fov.select_symbol(comp_mode ? "CTZN" : "VOOD");
                fov.set_gamepad_mode_for_preview(true, 0);
                OverlayInputState in{};
                fov.render(api, eng, &in);
                fov.shutdown(&api);
                save_resized_png(bmp, out_dir / (comp_mode ? "preview_f7_targets_companies.png" : "preview_f7_targets_places.png"), 900);
            }

            // Also render F8 Hoodwink Test Lab alongside bottom-right Market Check SMS bubble on 16:9 viewport!
            {
                Bitmap lbmp(1280, 720, PixelFormat32bppARGB);
                Graphics lg(&lbmp);
                lg.SetSmoothingMode(SmoothingModeHighQuality);
                lg.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);
                LinearGradientBrush lbg(Point(0, 0), Point(1280, 720), Color(255, 52, 49, 44), Color(255, 22, 23, 27));
                lg.FillRectangle(&lbg, 0, 0, 1280, 720);
                GdiDrawBackend lbk;
                lbk.g = &lg;
                const vise_draw_api_v1 lapi = make_gdi_draw_api(lbk, 1280.0f, 720.0f, true);
                HoodwinkOverlay lab_ov;
                lab_ov.initialize(root / "assets" / "logos");
                lab_ov.set_debug_hotkeys_enabled(true);
                lab_ov.set_live_hud_enabled(false);
                lab_ov.set_mode(OverlayMode::Hidden);
                lab_ov.set_test_lab_open(true);
                lab_ov.trigger_test_action(1, eng); // Market Check with purple BuckMe icon
                OverlayInputState lin{};
                lab_ov.render(lapi, eng, &lin);
                lab_ov.shutdown(&lapi);
                save_resized_png(lbmp, out_dir / "test_lab_hud.png", 900);
            }
        }

        eng.shutdown();
        std::filesystem::remove(save_path, ec);
    }

    GdiplusShutdown(gdi_token);
    std::printf("Saved rendered UI previews to %s\n", out_dir.string().c_str());
    return EXIT_SUCCESS;
}
