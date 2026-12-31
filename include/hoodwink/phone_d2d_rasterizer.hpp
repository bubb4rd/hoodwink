#pragma once

#include <vise.h>

#include <cstdint>
#include <functional>
#include <vector>

namespace hoodwink {

// Hardware-independent Direct2D + DirectWrite offscreen rasterizer implementing
// `vise_draw_api_v1` (including full-resolution PNG logo canvases via ID2D1Bitmap)
// into a 512x1024 sRGB RGBA8 pixel buffer matching GTA VI's 3D phone screen RT.
class PhoneD2DRasterizer {
public:
    static constexpr uint32_t kWidth = 512u;
    static constexpr uint32_t kHeight = 1024u;

    PhoneD2DRasterizer();
    ~PhoneD2DRasterizer();

    PhoneD2DRasterizer(const PhoneD2DRasterizer&) = delete;
    PhoneD2DRasterizer& operator=(const PhoneD2DRasterizer&) = delete;

    // Initializes WIC, Direct2D, DirectWrite, and the 512x1024 offscreen render target.
    // Must be called from the same thread that calls render_frame() (or serialized externally).
    bool initialize();

    // Releases all Direct2D/DirectWrite/WIC resources.
    void shutdown() noexcept;

    [[nodiscard]] bool initialized() const noexcept;

    // Renders one frame via `draw_fn(vise_draw_api_v1)` into `out_rgba8` (512 * 1024 * 4 bytes,
    // opaque R8G8B8A8 sRGB ready for direct CopyTextureRegion onto GTA VI's phone RT).
    bool render_frame(const std::function<void(const vise_draw_api_v1&)>& draw_fn,
                      std::vector<uint8_t>& out_rgba8);

private:
    struct Impl;
    Impl* impl_ = nullptr;
};

} // namespace hoodwink
