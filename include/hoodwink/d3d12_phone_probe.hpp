#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace hoodwink {

// Ground-up DirectX 12 In-Hand 3D Phone Glass Compositor & Diagnostic Probe.
//
// Hooks ID3D12GraphicsCommandList7::Barrier (Enhanced Barriers) and optionally
// ID3D12GraphicsCommandList::ResourceBarrier via thread-safe inline prologue detours
// on D3D12Core.dll WITHOUT touching IDXGISwapChain::Present or ExecuteCommandLists
// (100% compatible with DLSS-G / FSR3 / XeSS-FG Frame Generation & RenoDX HDR).
//
// Verified GTA VI 1.0.2.1 held-phone Render Target fingerprint:
//   512 x 1024, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB (29), ALLOW_RENDER_TARGET, mips=1, ms=1,
//   transitioning RENDER_TARGET -> GENERIC_READ once per frame via Enhanced Barriers.
//
// When `inject_active` is true and a 512x1024 RGBA8 frame has been submitted, the
// compositor inserts RT -> COPY_DEST, CopyTextureRegion (from a 4-deep upload ring),
// and COPY_DEST -> GTA's original post-barrier layout right onto the live command list,
// rendering Hoodwink natively onto Lucia/Jason's tilted 3D phone glass behind their fingers.
class D3D12PhoneProbe {
public:
    using LogCallback = std::function<void(bool is_error, const std::string& msg)>;

    static constexpr uint32_t kPhoneWidth = 512u;
    static constexpr uint32_t kPhoneHeight = 1024u;

    D3D12PhoneProbe() = default;
    ~D3D12PhoneProbe();

    D3D12PhoneProbe(const D3D12PhoneProbe&) = delete;
    D3D12PhoneProbe& operator=(const D3D12PhoneProbe&) = delete;

    // Installs the D3D12 Enhanced-Barrier compositor (and optional read-only RT probe logger).
    // Call only AFTER boot (>= 3.5s after first script tick) to avoid NVIDIA shader-compile stalls.
    bool install(const std::filesystem::path& report_path,
                 bool enable_probe_logging = false,
                 LogCallback logger = nullptr);

    // Restores original D3D12Core.dll prologues, waits for in-flight calls, and releases upload buffers.
    void shutdown() noexcept;

    // Enables/disables periodic RT fingerprint file logging at runtime.
    void set_probe_logging_enabled(bool enabled) noexcept;

    // Updates whether GTA VI's native smartphone is currently raised (for probe diagnostics).
    void set_phone_open(bool open) noexcept;

    // Enables or disables live CopyTextureRegion compositing onto the 512x1024 phone glass RT.
    void set_inject_active(bool active) noexcept;

    // Submits a fresh 512x1024 opaque sRGB RGBA8 frame from the background D2D rasterizer.
    // Wait-free triple-buffered handoff; safe to call from any thread at 30-60+ FPS.
    void submit_rgba_frame(const uint8_t* rgba, uint32_t width, uint32_t height) noexcept;

    // Periodically logs status / optional probe fingerprint report (call on script tick thread).
    void tick_report(double real_seconds);

    [[nodiscard]] bool installed() const noexcept;
    [[nodiscard]] bool is_phone_rt_live() const noexcept;
    [[nodiscard]] uint64_t injected_frame_count() const noexcept;
    [[nodiscard]] uint64_t total_legacy_barrier_calls() const noexcept;
    [[nodiscard]] uint64_t total_enhanced_barrier_calls() const noexcept;

private:
    std::filesystem::path report_path_;
    LogCallback logger_;
    bool installed_ = false;
    bool probe_logging_ = false;
    bool last_phone_open_ = false;
    bool logged_first_injection_ = false;
    double last_report_sec_ = -999.0;
    uint32_t report_seq_ = 0;

    void write_report_file(const char* trigger_reason);
};

} // namespace hoodwink
