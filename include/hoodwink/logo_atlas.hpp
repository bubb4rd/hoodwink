#pragma once

#include <vise.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace hoodwink {

struct RgbaImage {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> rgba;

    [[nodiscard]] bool valid() const noexcept {
        return width > 0 && height > 0 &&
               rgba.size() == static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
    }
};

// Precomputed 2D-merged normalized span for crisp real-logo rendering when the
// active overlay backend (e.g., VISE External D3D11 overlay under frame_gen_compat=safe)
// does not implement create_canvas/draw_canvas.
struct LogoMosaicRect {
    float u0 = 0.0f;
    float v0 = 0.0f;
    float u1 = 0.0f;
    float v1 = 0.0f;
    float r = 1.0f;
    float g = 1.0f;
    float b = 1.0f;
    float a = 1.0f;
};

// Decodes PNG brand logos from disk into CPU RGBA8 buffers once via Win32 WIC,
// precomputes a compact 2D-merged mosaic for External D3D11 HUD fallback, and
// uploads full-resolution GPU canvases whenever VISE ABI 1.10 canvases are active.
class LogoAtlas {
public:
    LogoAtlas() = default;
    ~LogoAtlas() = default;

    // Loads every *.png file in `dir` keyed by uppercased filename stem (e.g., "RON", "HOODWINK").
    // Safe to call from startup/init thread; does not touch GPU or VISE draw API.
    size_t load_directory(const std::filesystem::path& dir);

    // Loads curated dramatic UI assets (stamps, FIB badges, BuckMe tier cards, breaking banners,
    // wordmarks) from `<assets_dir>/brands/` downscaled cleanly to stay light on GPU memory.
    size_t load_brand_extras(const std::filesystem::path& assets_dir);

    // Loads GTA VI game-cam event thumbnails from `<assets_dir>/events/` (*.jpg / *.png),
    // crops/scales to 192x176 (2x retina for 96x88 News Brief card), and bakes anti-aliased
    // rounded corners + subtle 1px glass edge. Keyed as "EVT_<UPPER_STEM>".
    size_t load_event_thumbnails(const std::filesystem::path& assets_dir);

    // Loads a single PNG file under `key` (uppercased), optionally downscaling to max_dim.
    bool load_png_file(std::string_view key,
                       const std::filesystem::path& path,
                       uint32_t max_dim = 0);

    [[nodiscard]] bool has_image(std::string_view key) const noexcept;
    [[nodiscard]] const RgbaImage* find_image(std::string_view key) const noexcept;
    [[nodiscard]] size_t image_count() const noexcept { return images_.size(); }
    [[nodiscard]] bool using_mosaic_fallback() const noexcept { return mosaic_fallback_active_; }

    // Ensures a clean anti-aliased circular-cropped badge ("CIR_<SYM>") exists for `symbol`
    // (returns the normalized cache key, or empty if the base logo is unavailable).
    std::string ensure_circle_logo(std::string_view symbol);

    // Ensures a seamless anti-aliased GTA VI incoming-SMS speech bubble RGBA8 texture
    // (frosted translucent gray with smooth integrated bottom-left tail, zero overlap seams).
    std::string ensure_gta_sms_bubble(uint32_t width_px, uint32_t height_px);

    // Draws the logo into [x, y, w, h].
    // Uses VISE ABI 1.10 GPU canvas when available; automatically falls back to
    // the precomputed real-PNG 2D mosaic via draw_rect when create_canvas is
    // unavailable (such as External D3D11 overlay under frame_gen_compat=safe).
    // For small HUD details, pixel_fit samples at the displayed size and avoids overlapping spans.
    bool draw_logo(const vise_draw_api_v1& draw,
                   std::string_view key,
                   float x, float y, float w, float h,
                   float alpha = 1.0f, bool pixel_fit = false);

    // Releases GPU canvas handles (call on HUD shutdown if a draw API is available, or simply clears IDs).
    void release_gpu(const vise_draw_api_v1* draw = nullptr);

private:
    struct CtxCanvasSlot {
        uint32_t canvas_id = 0;
        uint64_t last_used_seq = 0;
        uint64_t retry_after_seq = 0;
    };

    struct Entry {
        RgbaImage image;
        std::vector<LogoMosaicRect> mosaic;
        std::vector<LogoMosaicRect> fitted_mosaic;
        uint32_t fitted_w = 0, fitted_h = 0;
        std::unordered_map<void*, CtxCanvasSlot> ctx_slots;
    };

    static std::string normalize_key(std::string_view key);
    static bool supports_canvas(const vise_draw_api_v1& draw) noexcept;
    static std::vector<LogoMosaicRect> build_mosaic(const RgbaImage& img);
    static std::vector<LogoMosaicRect> build_mosaic(const RgbaImage& img, uint32_t grid_w,
                                                    uint32_t grid_h, int alpha_tolerance);
    static bool draw_mosaic(const vise_draw_api_v1& draw,
                            const std::vector<LogoMosaicRect>& mosaic,
                            float x, float y, float w, float h,
                            float alpha) noexcept;
    void evict_lru_if_needed(const vise_draw_api_v1& draw);

    static constexpr size_t kMaxActiveCanvases = 80;

    std::unordered_map<std::string, Entry> images_;
    uint64_t draw_seq_ = 0;
    bool mosaic_fallback_active_ = false;
};

} // namespace hoodwink
