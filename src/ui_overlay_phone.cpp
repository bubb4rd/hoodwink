#include "ui_overlay_internal.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <type_traits>
#include <variant>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace hoodwink {

namespace {

double share_limit_price(double spot) noexcept
{
    return std::max(0.50, std::round(spot * 0.95 * 100.0) / 100.0);
}

uint64_t monotonic_ms() noexcept
{
#ifdef _WIN32
    return static_cast<uint64_t>(GetTickCount64());
#else
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
#endif
}

#ifdef _WIN32
bool is_foreground_current_process() noexcept
{
    HWND fg = GetForegroundWindow();
    if (!fg)
        return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId();
}
#endif

std::vector<double> extract_equity_series(const UiSnapshot& snap, int32_t tf_idx)
{
    std::vector<double> out;
    size_t limit = 48;
    if (tf_idx == 0)
        limit = 16;
    else if (tf_idx == 1)
        limit = 40;
    else if (tf_idx == 2)
        limit = 80;
    else if (tf_idx == 3)
        limit = 140;
    else
        limit = 220;

    if (!snap.equity_curve.empty()) {
        const size_t start = snap.equity_curve.size() > limit ? (snap.equity_curve.size() - limit) : 0;
        out.reserve(snap.equity_curve.size() - start + 1);
        for (size_t i = start; i < snap.equity_curve.size(); ++i)
            out.push_back(snap.equity_curve[i].total_equity);
    }
    if (out.empty()) {
        const double open_eq = std::max(1.0, snap.total_equity - snap.unrealized_pnl);
        out.push_back(open_eq);
        out.push_back(snap.total_equity);
    } else if (out.size() == 1) {
        out.push_back(snap.total_equity);
    } else if (std::abs(out.back() - snap.total_equity) > 1e-2) {
        out.push_back(snap.total_equity);
    }
    return out;
}

#ifdef _WIN32
// Dynamic read-only SDL3 + XInput gamepad reader (DualSense, DualShock, Xbox, Switch Pro).
// Uses Tequila's already-loaded SDL3.dll without opening or closing host device handles.
struct RawGamepadState {
    bool any_connected = false;
    bool up = false;
    bool down = false;
    bool left = false;
    bool right = false;
    bool accept = false;   // A / Cross
    bool back = false;     // B / Circle
    bool alt = false;      // X / Square
    bool extra = false;    // Y / Triangle
    bool lb = false;       // LB / L1
    bool rb = false;       // RB / R1
    bool page_up = false;  // LT / L2
    bool page_down = false;// RT / R2
};

RawGamepadState sample_native_gamepad() noexcept
{
    RawGamepadState out{};

    static bool s_sdl_probed = false;
    using FnGetGamepads = uint32_t* (*)(int*);
    using FnGetGamepadFromID = void* (*)(uint32_t);
    using FnGetGamepadButton = bool (*)(void*, int);
    using FnGetGamepadAxis = int16_t (*)(void*, int);
    using FnFree = void (*)(void*);
    using FnVoid = void (*)();

    static FnGetGamepads fn_get_gamepads = nullptr;
    static FnGetGamepadFromID fn_from_id = nullptr;
    static FnGetGamepadButton fn_btn = nullptr;
    static FnGetGamepadAxis fn_axis = nullptr;
    static FnFree fn_free = nullptr;
    static FnVoid fn_lock_joysticks = nullptr;
    static FnVoid fn_unlock_joysticks = nullptr;

    if (!s_sdl_probed) {
        s_sdl_probed = true;
        if (HMODULE sdl = GetModuleHandleW(L"SDL3.dll")) {
            fn_get_gamepads = reinterpret_cast<FnGetGamepads>(GetProcAddress(sdl, "SDL_GetGamepads"));
            fn_from_id = reinterpret_cast<FnGetGamepadFromID>(GetProcAddress(sdl, "SDL_GetGamepadFromID"));
            fn_btn = reinterpret_cast<FnGetGamepadButton>(GetProcAddress(sdl, "SDL_GetGamepadButton"));
            fn_axis = reinterpret_cast<FnGetGamepadAxis>(GetProcAddress(sdl, "SDL_GetGamepadAxis"));
            fn_free = reinterpret_cast<FnFree>(GetProcAddress(sdl, "SDL_free"));
            fn_lock_joysticks = reinterpret_cast<FnVoid>(GetProcAddress(sdl, "SDL_LockJoysticks"));
            fn_unlock_joysticks = reinterpret_cast<FnVoid>(GetProcAddress(sdl, "SDL_UnlockJoysticks"));
        }
    }

    if (fn_get_gamepads && fn_from_id && fn_btn && fn_axis && fn_free) {
        if (fn_lock_joysticks && fn_unlock_joysticks)
            fn_lock_joysticks();
        int count = 0;
        if (uint32_t* ids = fn_get_gamepads(&count)) {
            for (int i = 0; i < count; ++i) {
                void* gp = fn_from_id(ids[i]);
                if (!gp)
                    continue;
                out.any_connected = true;
                out.accept = out.accept || fn_btn(gp, 0);  // SOUTH (A / Cross)
                out.back   = out.back   || fn_btn(gp, 1);  // EAST  (B / Circle)
                out.alt    = out.alt    || fn_btn(gp, 2);  // WEST  (X / Square)
                out.extra  = out.extra  || fn_btn(gp, 3);  // NORTH (Y / Triangle)
                out.lb     = out.lb     || fn_btn(gp, 9);  // LEFT_SHOULDER
                out.rb     = out.rb     || fn_btn(gp, 10); // RIGHT_SHOULDER
                out.up     = out.up     || fn_btn(gp, 11); // DPAD_UP
                out.down   = out.down   || fn_btn(gp, 12); // DPAD_DOWN
                out.left   = out.left   || fn_btn(gp, 13); // DPAD_LEFT
                out.right  = out.right  || fn_btn(gp, 14); // DPAD_RIGHT

                const int16_t lx = fn_axis(gp, 0);
                const int16_t ly = fn_axis(gp, 1);
                const int16_t ry = fn_axis(gp, 3);
                const int16_t lt = fn_axis(gp, 4);
                const int16_t rt = fn_axis(gp, 5);
                if (ly < -18000 || ry < -18000) out.up = true;
                if (ly >  18000 || ry >  18000) out.down = true;
                if (lx < -18000) out.left = true;
                if (lx >  18000) out.right = true;
                if (lt >  12000) out.page_up = true;
                if (rt >  12000) out.page_down = true;
            }
            fn_free(ids);
        }
        if (fn_lock_joysticks && fn_unlock_joysticks)
            fn_unlock_joysticks();
    }

    // Always also sample XInput (OR'd with SDL3) so a virtual/secondary SDL3 pad
    // (such as vise-mnk's VISE Virtual Controller) can never shadow a physical Xbox pad!
    struct XInputGamepad {
        WORD wButtons;
        BYTE bLeftTrigger;
        BYTE bRightTrigger;
        SHORT sThumbLX;
        SHORT sThumbLY;
        SHORT sThumbRX;
        SHORT sThumbRY;
    };
    struct XInputState {
        DWORD dwPacketNumber;
        XInputGamepad Gamepad;
    };
    using FnXInputGetState = DWORD(WINAPI*)(DWORD, XInputState*);
    static bool s_xi_probed = false;
    static FnXInputGetState fn_xi_get = nullptr;
    if (!s_xi_probed) {
        s_xi_probed = true;
        HMODULE xi = GetModuleHandleW(L"xinput1_4.dll");
        if (!xi) xi = LoadLibraryW(L"xinput1_4.dll");
        if (!xi) xi = LoadLibraryW(L"xinput9_1_0.dll");
        if (xi) {
            fn_xi_get = reinterpret_cast<FnXInputGetState>(GetProcAddress(xi, "XInputGetState"));
        }
    }
    if (fn_xi_get) {
        for (DWORD slot = 0; slot < 4; ++slot) {
            XInputState xs{};
            if (fn_xi_get(slot, &xs) == ERROR_SUCCESS) {
                out.any_connected = true;
                const WORD b = xs.Gamepad.wButtons;
                out.up        = out.up        || ((b & 0x0001u) != 0) || xs.Gamepad.sThumbLY >  18000 || xs.Gamepad.sThumbRY >  18000;
                out.down      = out.down      || ((b & 0x0002u) != 0) || xs.Gamepad.sThumbLY < -18000 || xs.Gamepad.sThumbRY < -18000;
                out.left      = out.left      || ((b & 0x0004u) != 0) || xs.Gamepad.sThumbLX < -18000;
                out.right     = out.right     || ((b & 0x0008u) != 0) || xs.Gamepad.sThumbLX >  18000;
                out.lb        = out.lb        || ((b & 0x0100u) != 0);
                out.rb        = out.rb        || ((b & 0x0200u) != 0);
                out.accept    = out.accept    || ((b & 0x1000u) != 0);
                out.back      = out.back      || ((b & 0x2000u) != 0);
                out.alt       = out.alt       || ((b & 0x4000u) != 0);
                out.extra     = out.extra     || ((b & 0x8000u) != 0);
                out.page_up   = out.page_up   || (xs.Gamepad.bLeftTrigger  > 110u);
                out.page_down = out.page_down || (xs.Gamepad.bRightTrigger > 110u);
            }
        }
    }
    return out;
}
#endif

double infer_option_multiplier(const OptionQuote& q) noexcept
{
    if (q.ask_per_share > 1e-4 && q.contract_ask > 1e-4) {
        const double m = std::round(q.contract_ask / q.ask_per_share);
        if (m >= 1.0 && m <= 1000.0)
            return m;
    }
    if (q.bid_per_share > 1e-4 && q.contract_bid > 1e-4) {
        const double m = std::round(q.contract_bid / q.bid_per_share);
        if (m >= 1.0 && m <= 1000.0)
            return m;
    }
    return 100.0;
}

const char* buckme_tier_key(double cash_or_equity) noexcept
{
    if (cash_or_equity >= 100000.0) return "BUCKME_ICON_PREM";
    return "BUCKME_ICON";
}

constexpr int32_t kUiSmsDigestSteps[] = {0, 5, 15, 30, 60, 120, 240};

int32_t next_sms_digest_interval(int32_t current_min) noexcept
{
    for (int32_t v : kUiSmsDigestSteps) {
        if (v > current_min)
            return v;
    }
    return 0;
}

std::string fmt_sms_pill_label(int32_t minutes)
{
    if (minutes <= 0)
        return "SMS: Off";
    if (minutes % 60 == 0)
        return "SMS: " + std::to_string(minutes / 60) + "h";
    return "SMS: " + std::to_string(minutes) + "m";
}

std::string fmt_sms_toast_label(int32_t minutes)
{
    if (minutes <= 0)
        return "Text alerts: Off (silent)";
    if (minutes == 60)
        return "Text alerts: Every 1 hour";
    if (minutes % 60 == 0)
        return "Text alerts: Every " + std::to_string(minutes / 60) + " hours";
    return "Text alerts: Every " + std::to_string(minutes) + " min";
}

} // namespace

// ============================================================================
// Lifecycle, State Accessors & Input
// ============================================================================
size_t HoodwinkOverlay::initialize(const std::filesystem::path& logos_dir)
{
    const std::filesystem::path assets_dir = logos_dir.parent_path();
    const std::filesystem::path root_dir = assets_dir.parent_path();
    const size_t base = logos_.load_directory(logos_dir);
    const size_t extras = logos_.load_brand_extras(assets_dir);
    const size_t events = logos_.load_event_thumbnails(assets_dir);
    (void)event_thumbs_.load_from_file(root_dir / "config" / "event_thumbnails.json");
    return base + extras + events;
}

void HoodwinkOverlay::shutdown(const vise_draw_api_v1* draw)
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    gpu_release_requested_ = false;
    logos_.release_gpu(draw);
}

void HoodwinkOverlay::request_gpu_release() noexcept
{
    try {
        std::lock_guard<std::mutex> lock(state_mutex_);
        gpu_release_requested_ = true;
    } catch (...) {
        gpu_release_requested_ = true;
    }
}

void HoodwinkOverlay::set_mode(OverlayMode mode)
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    const bool opening = (mode_ == OverlayMode::Hidden && mode != OverlayMode::Hidden);
    mode_ = mode;
    if (opening) {
        overlay_open_t_ = 0.0f;
    }
    if (mode == OverlayMode::Hidden) {
        preview_symbol_.clear();
        opened_from_native_phone_ = false;
    } else if (mode == OverlayMode::ExpandedF7) {
        opened_from_native_phone_ = false;
        f7_focus_pane_ = 0;
    }
}

OverlayMode HoodwinkOverlay::mode() const
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    return mode_;
}

void HoodwinkOverlay::set_phone_screen(PhoneScreen screen)
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    phone_screen_ = screen;
    focus_idx_ = 0;
    if (screen == PhoneScreen::OptionsChain)
        options_focus_zone_ = 2;
    tab_ind_init_ = false;
    screen_trans_t_ = 1.0f;
}

PhoneScreen HoodwinkOverlay::phone_screen() const
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    return phone_screen_;
}

void HoodwinkOverlay::set_portfolio_subtab(int32_t subtab)
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    portfolio_subtab_ = std::clamp(subtab, 0, 1);
    portfolio_tab_pill_init_ = false;
    focus_idx_ = 0;
}

int32_t HoodwinkOverlay::portfolio_subtab() const
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    return portfolio_subtab_;
}

int32_t HoodwinkOverlay::focus_index() const
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    return focus_idx_;
}

void HoodwinkOverlay::set_f7_tab(F7CenterTab tab)
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    f7_tab_ = tab;
}

F7CenterTab HoodwinkOverlay::f7_tab() const
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    return f7_tab_;
}

void HoodwinkOverlay::set_phone_markets_places_mode(bool places_mode)
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    phone_markets_places_mode_ = places_mode;
    focus_idx_ = 0;
}

bool HoodwinkOverlay::phone_markets_places_mode() const
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    return phone_markets_places_mode_;
}

void HoodwinkOverlay::set_phone_targets_sheet_open(bool open)
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    phone_targets_sheet_open_ = open;
    targets_sheet_focus_idx_ = 0;
    targets_sheet_scroll_ = 0;
    targets_sheet_scroll_px_ = 0.0f;
}

bool HoodwinkOverlay::phone_targets_sheet_open() const
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    return phone_targets_sheet_open_;
}

void HoodwinkOverlay::set_f7_targets_company_mode(bool company_mode)
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    f7_targets_company_mode_ = company_mode;
    f7_targets_list_focus_idx_ = 0;
    f7_targets_list_scroll_ = 0;
    f7_targets_list_scroll_px_ = 0.0f;
}

bool HoodwinkOverlay::f7_targets_company_mode() const
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    return f7_targets_company_mode_;
}

void HoodwinkOverlay::select_symbol(std::string symbol)
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    if (!symbol.empty()) {
        selected_symbol_ = std::move(symbol);
        selected_strike_idx_ = -1;
        selected_strike_price_ = 0.0;
    }
}

std::string HoodwinkOverlay::selected_symbol() const
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    return selected_symbol_;
}

void HoodwinkOverlay::set_option_strategy(OptionStrategy strategy)
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    option_strategy_ = strategy;
    selected_strike_idx_ = -1;
    selected_strike_price_ = 0.0;
}

void HoodwinkOverlay::set_selected_strike_index(int32_t idx)
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    selected_strike_idx_ = idx;
    selected_strike_price_ = 0.0;
}

void HoodwinkOverlay::set_selected_strike_price(double strike)
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    selected_strike_price_ = std::max(0.0, strike);
    selected_strike_idx_ = -1;
}

void HoodwinkOverlay::set_order_contracts(int32_t count)
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    order_contracts_ = std::clamp(count, 1, 50000);
}

int32_t HoodwinkOverlay::order_contracts() const
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    return order_contracts_;
}

void HoodwinkOverlay::set_share_quantity(int32_t qty)
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    share_quantity_ = std::clamp(qty, 1, 1000000);
}

int32_t HoodwinkOverlay::share_quantity() const
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    return share_quantity_;
}

void HoodwinkOverlay::set_timeframe_index(int32_t idx)
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    timeframe_idx_ = std::clamp(idx, 0, 4);
}

void HoodwinkOverlay::set_company_preview_symbol(std::string symbol)
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    preview_symbol_ = std::move(symbol);
}

void HoodwinkOverlay::set_live_hud_enabled(bool enabled)
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    live_hud_enabled_ = enabled;
}

bool HoodwinkOverlay::live_hud_enabled() const
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    return live_hud_enabled_;
}

void HoodwinkOverlay::set_in_hand_3d_active(bool active) noexcept
{
    try {
        std::lock_guard<std::mutex> lock(state_mutex_);
        in_hand_3d_active_ = active;
    } catch (...) {
    }
}

bool HoodwinkOverlay::is_in_hand_3d_active() const noexcept
{
    try {
        std::lock_guard<std::mutex> lock(state_mutex_);
        return in_hand_3d_active_;
    } catch (...) {
        return false;
    }
}

void HoodwinkOverlay::set_force_scrub_ratio(float ratio_0_to_1)
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    force_scrub_ratio_ = ratio_0_to_1;
}

void HoodwinkOverlay::set_receipt_for_preview(const OrderReceipt& receipt)
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    last_receipt_ = receipt;
    order_submitting_ = false;
    receipt_anim_t_ = 1.0f;
    reject_shake_t_ = 0.0f;
}

void HoodwinkOverlay::set_gamepad_mode_for_preview(bool enabled, int32_t focus_idx)
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    gamepad_mode_ = enabled;
    keyboard_focus_visible_ = enabled;
    focus_idx_ = std::max(0, focus_idx);
}

void HoodwinkOverlay::set_onboarding_step_for_preview(int32_t step)
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    onboard_step_ = std::clamp(step, 0, 4);
    onboard_step_enter_t_ = 1.0f;
    onboard_prog_fill_ = static_cast<float>(onboard_step_);
    onboard_sim_t_ = 1.0f;
    onboard_burst_t_ = 1.0f;
    onboard_heat_stars_t_ = 1.0f;
    onboard_quiz_pop_t_ = 1.0f;
    onboard_hustle_pop_t_ = 1.0f;
    onboard_wl_pop_.fill(1.0f);
    onboard_opt_pill_x_ = static_cast<float>(onboard_opt_mode_);
    onboard_heat_pill_x_ = static_cast<float>(onboard_heat_preset_);
}

void HoodwinkOverlay::set_onboarding_state_for_preview(int32_t step,
                                                       int32_t sim_phase,
                                                       int32_t opt_mode,
                                                       int32_t heat_preset,
                                                       bool flipped,
                                                       int32_t quiz_ans)
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    onboard_step_ = std::clamp(step, 0, 4);
    onboard_step_enter_t_ = 1.0f;
    onboard_prog_fill_ = static_cast<float>(onboard_step_);
    onboard_sim_phase_ = std::clamp(sim_phase, 0, 2);
    onboard_sim_t_ = 1.0f;
    onboard_ron_disp_ = (onboard_sim_phase_ == 1) ? 40.48 : (onboard_sim_phase_ == 2 ? 46.95 : 48.20);
    onboard_ltd_disp_ = (onboard_sim_phase_ == 1) ? 68.38 : (onboard_sim_phase_ == 2 ? 65.10 : 62.50);
    onboard_opt_mode_ = std::clamp(opt_mode, 0, 2);
    onboard_opt_pill_x_ = static_cast<float>(onboard_opt_mode_);
    onboard_opt_pill_vel_ = 0.0f;
    onboard_slider_ = (onboard_opt_mode_ == 2) ? 0.4808f : 0.2885f;
    onboard_pnl_disp_ = (onboard_opt_mode_ == 2) ? 310.0 : 255.0;
    onboard_burst_t_ = 1.0f;
    onboard_heat_preset_ = std::clamp(heat_preset, 0, 2);
    onboard_heat_pill_x_ = static_cast<float>(onboard_heat_preset_);
    onboard_heat_pill_vel_ = 0.0f;
    onboard_heat_stars_t_ = 1.0f;
    onboard_hustle_pop_t_ = 1.0f;
    if (onboard_heat_preset_ == 2)
        onboard_hustle_ = "wheel";
    onboard_quiz_ans_ = quiz_ans;
    onboard_quiz_pop_t_ = 1.0f;
    onboard_card_flipped_ = flipped;
    onboard_card_flip_t_ = flipped ? 1.0f : 0.0f;
    onboard_reveal_t_ = flipped ? 1.0f : 0.0f;
    onboard_wl_pop_.fill(1.0f);
}

int32_t HoodwinkOverlay::markets_scroll() const
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    return markets_scroll_;
}

int32_t HoodwinkOverlay::f7_markets_scroll() const
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    return f7_markets_scroll_;
}

float HoodwinkOverlay::last_breaking_alpha() const
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    return last_breaking_alpha_;
}

float HoodwinkOverlay::last_render_scale() const
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    return last_render_scale_;
}

bool HoodwinkOverlay::last_receipt_is_error() const
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    return last_receipt_.is_error;
}

bool HoodwinkOverlay::has_active_toast() const
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    return !toast_text_.empty() && toast_remaining_sec_ > 0.0f;
}

void HoodwinkOverlay::on_mouse_wheel(float delta)
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    pending_wheel_delta_ = std::clamp(pending_wheel_delta_ + delta, -12.0f, 12.0f);
}

void HoodwinkOverlay::notify_luau_heartbeat()
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    luau_heartbeat_ms_ = monotonic_ms();
}

std::vector<UiFeedbackCue> HoodwinkOverlay::drain_feedback_cues()
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    std::vector<UiFeedbackCue> out;
    out.swap(feedback_cues_);
    return out;
}

bool HoodwinkOverlay::has_unread_feed(const UiSnapshot& snap) const
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    for (const auto& fp : snap.feed) {
        if (fp.id > last_seen_feed_id_) {
            if (fp.category == FeedCategory::Breaking ||
                fp.category == FeedCategory::FibWatch ||
                fp.category == FeedCategory::Recovery ||
                fp.category == FeedCategory::UnusualFlow) {
                return true;
            }
        }
    }
    return false;
}

void HoodwinkOverlay::open_onboarding()
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    mode_ = OverlayMode::Phone;
    phone_screen_ = PhoneScreen::Onboarding;
    onboard_step_ = 0;
    onboard_sim_phase_ = 0;
    onboard_sim_t_ = 0.0f;
    onboard_slider_ = 0.50f;
    onboard_quiz_ans_ = -1;
    onboard_heat_preset_ = 0;
    onboard_card_flipped_ = false;
    onboard_card_flip_t_ = 0.0f;
    overlay_open_t_ = 0.0f;
    screen_trans_t_ = 1.0f;
    focus_idx_ = 0;
}

void HoodwinkOverlay::show_toast(std::string text, bool is_error, float duration_sec)
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    toast_text_ = std::move(text);
    toast_is_error_ = is_error;
    toast_total_sec_ = std::max(0.4f, duration_sec);
    toast_remaining_sec_ = toast_total_sec_;
}

void HoodwinkOverlay::push_desk_sms(DeskSmsMessage msg)
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    if (msg.duration_sec < 1.5f)
        msg.duration_sec = 5.5f;
    if (desk_sms_queue_.size() >= 6u)
        desk_sms_queue_.pop_front();
    desk_sms_queue_.push_back(std::move(msg));
}

bool HoodwinkOverlay::has_active_desk_sms() const
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    return desk_sms_active_ || !desk_sms_queue_.empty();
}

void HoodwinkOverlay::set_test_lab_open(bool open)
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    test_lab_open_ = open;
    if (open) {
        test_lab_focus_idx_ = std::clamp(test_lab_focus_idx_, 0, 13);
    }
}

bool HoodwinkOverlay::test_lab_open() const
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    return test_lab_open_;
}

void HoodwinkOverlay::set_debug_hotkeys_enabled(bool enabled) noexcept
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    debug_hotkeys_enabled_ = enabled;
}

void HoodwinkOverlay::trigger_test_action(int32_t action_id, HoodwinkEngine& engine)
{
    const auto snap = engine.snapshot();
    std::lock_guard<std::mutex> lock(state_mutex_);
    execute_test_action_locked(action_id, snap.get(), engine);
}

void HoodwinkOverlay::open_from_native_phone(const PhoneDockRect& rect)
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    phone_dock_rect_ = rect;
    opened_from_native_phone_ = true;
    if (mode_ == OverlayMode::Hidden) {
        overlay_open_t_ = 0.0f;
    }
    mode_ = OverlayMode::Phone;
    preview_symbol_.clear();
    focus_idx_ = 0;
    open_settle_until_ms_ = monotonic_ms() + 260u;
}

void HoodwinkOverlay::update_native_phone_rect(const PhoneDockRect& rect)
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    phone_dock_rect_ = rect;
}

void HoodwinkOverlay::close_if_from_native_phone()
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    if (opened_from_native_phone_ && mode_ == OverlayMode::Phone) {
        mode_ = OverlayMode::Hidden;
        preview_symbol_.clear();
        opened_from_native_phone_ = false;
    }
}

void HoodwinkOverlay::push_feedback_cue_locked(UiFeedbackCueKind kind, float intensity)
{
    if (feedback_cues_.size() < 24) {
        feedback_cues_.push_back(UiFeedbackCue{kind, std::clamp(intensity, 0.0f, 1.0f)});
    }
}

void HoodwinkOverlay::transition_phone_screen_locked(PhoneScreen next, int dir)
{
    if (phone_screen_ != next) {
        phone_screen_ = next;
        screen_trans_t_ = 0.0f;
        screen_trans_dir_ = (dir < 0) ? -1 : 1;
        focus_idx_ = 0;
        active_slider_id_ = 0;
        hold_btn_id_ = 0;
        qty_repeat_dir_ = 0;
        qty_repeat_streak_ = 0;
        mouse_drag_active_ = false;
        mouse_drag_moved_ = false;
        active_drag_target_ = 0;
        phone_settings_open_ = false;
        last_ui_activity_ms_ = monotonic_ms();
        if (next == PhoneScreen::OptionsChain)
            options_focus_zone_ = 2;
    }
}

bool HoodwinkOverlay::needs_3d_phone_redraw(uint64_t snap_rev) const noexcept
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    if (snap_rev != last_3d_snap_rev_ || !pending_nav_actions_.empty())
        return true;
    const uint64_t now_ms = monotonic_ms();
    if (last_ui_activity_ms_ > 0 && now_ms >= last_ui_activity_ms_ && (now_ms - last_ui_activity_ms_) < 900u)
        return true;
    if (screen_trans_t_ < 0.99f || overlay_open_t_ < 0.99f || toast_remaining_sec_ > 0.01f ||
        order_submitting_ || !particles_.empty() || quote_updated_flash_ > 0.01f ||
        fib_spike_flash_ > 0.01f || phone_screen_ == PhoneScreen::Onboarding) {
        return true;
    }
    return false;
}

bool HoodwinkOverlay::has_unread_feed_locked(const UiSnapshot& snap) const noexcept
{
    for (const auto& fp : snap.feed) {
        if (fp.id > last_seen_feed_id_ &&
            (fp.category == FeedCategory::Breaking ||
             fp.category == FeedCategory::FibWatch ||
             fp.category == FeedCategory::Recovery ||
             fp.category == FeedCategory::UnusualFlow)) {
            return true;
        }
    }
    return false;
}

bool HoodwinkOverlay::is_ticker_scrutinized(const UiSnapshot& snap, std::string_view sym) const noexcept
{
    for (const auto& s : snap.scrutinized_symbols) {
        if (s == sym)
            return true;
    }
    return false;
}

const UiOptionChainView& HoodwinkOverlay::cached_option_chain_locked(HoodwinkEngine& engine,
                                                                     uint64_t snap_rev,
                                                                     const std::string& symbol,
                                                                     OptionKind kind,
                                                                     double expiry_hours,
                                                                     int32_t half_count)
{
    if (cached_chain_rev_ == snap_rev &&
        cached_chain_sym_ == symbol &&
        cached_chain_kind_ == kind &&
        std::abs(cached_chain_exp_ - expiry_hours) < 1e-4 &&
        cached_chain_half_ == half_count &&
        !cached_chain_.strikes.empty()) {
        return cached_chain_;
    }
    cached_chain_ = engine.option_chain(symbol, kind, expiry_hours, half_count);
    cached_chain_rev_ = snap_rev;
    cached_chain_sym_ = symbol;
    cached_chain_kind_ = kind;
    cached_chain_exp_ = expiry_hours;
    cached_chain_half_ = half_count;
    return cached_chain_;
}

void HoodwinkOverlay::draw_payoff_mini_chart(LayoutCtx& ui,
                                             double spot,
                                             double strike,
                                             double breakeven,
                                             double premium_per_ct,
                                             int32_t contracts,
                                             double multiplier,
                                             OptionStrategy strat,
                                             float x, float y, float w, float h) const
{
    ui.rect(x, y, w, h, ui::kNight, 10.0f);
    ui.rect_outline(x, y, w, h, ui::kLine, 10.0f, 1.0f);

    const double s0 = std::max(0.5, spot);
    const double lo_s = std::max(0.5, std::min(s0, strike) * 0.78);
    const double hi_s = std::max(s0, strike) * 1.22;
    const double span = std::max(1.0, hi_s - lo_s);
    const double mult = std::max(1.0, multiplier);
    const double cts = static_cast<double>(std::max(1, contracts));

    auto payoff_at = [&](double px) -> double {
        const double call_int = std::max(0.0, px - strike) * mult;
        const double put_int = std::max(0.0, strike - px) * mult;
        switch (strat) {
        case OptionStrategy::BuyCall:
            return (call_int - premium_per_ct) * cts;
        case OptionStrategy::BuyPut:
            return (put_int - premium_per_ct) * cts;
        case OptionStrategy::SellCoveredCall:
            return (premium_per_ct - call_int) * cts;
        case OptionStrategy::SellCashSecuredPut:
            return (premium_per_ct - put_int) * cts;
        }
        return 0.0;
    };

    constexpr int kPts = 28;
    double pvals[kPts]{};
    double max_abs = 50.0;
    for (int i = 0; i < kPts; ++i) {
        const double px = lo_s + span * (static_cast<double>(i) / static_cast<double>(kPts - 1));
        pvals[i] = payoff_at(px);
        max_abs = std::max(max_abs, std::abs(pvals[i]));
    }

    const float pad_x = 10.0f;
    const float pad_y = 14.0f;
    const float pw = std::max(10.0f, w - pad_x * 2.0f);
    const float ph = std::max(10.0f, h - pad_y * 2.0f);
    const float mid_y = y + pad_y + ph * 0.5f;

    // Zero P&L baseline
    ui.dashed_line(x + pad_x, mid_y, x + w - pad_x, mid_y, ui::kDim.with_alpha(0.55f), 4.0f, 3.0f, 1.0f);

    // Current spot vertical marker
    const float spot_t = static_cast<float>(std::clamp((s0 - lo_s) / span, 0.0, 1.0));
    const float spot_x = x + pad_x + pw * spot_t;
    ui.dashed_line(spot_x, y + 8.0f, spot_x, y + h - 8.0f, ui::kBlue.with_alpha(0.55f), 2.5f, 2.5f, 1.0f);

    // Payoff curve colored green above $0, coral below $0
    for (int i = 0; i < kPts - 1; ++i) {
        const float t0 = static_cast<float>(i) / static_cast<float>(kPts - 1);
        const float t1 = static_cast<float>(i + 1) / static_cast<float>(kPts - 1);
        const float x0 = x + pad_x + pw * t0;
        const float x1 = x + pad_x + pw * t1;
        const float y0 = mid_y - static_cast<float>(std::clamp(pvals[i] / max_abs, -1.0, 1.0)) * (ph * 0.44f);
        const float y1 = mid_y - static_cast<float>(std::clamp(pvals[i + 1] / max_abs, -1.0, 1.0)) * (ph * 0.44f);
        const ui::Color lc = ((pvals[i] + pvals[i + 1]) >= 0.0) ? ui::kMint : ui::kCoral;
        ui.line(x0, y0, x1, y1, lc, 2.0f);
    }

    // Breakeven dot on zero line
    const float be_t = static_cast<float>(std::clamp((breakeven - lo_s) / span, 0.0, 1.0));
    ui.circle(x + pad_x + pw * be_t, mid_y, 3.0f, ui::kAmber);

    ui.text_in_box(x + 8.0f, y + 2.0f, 110.0f, 13.0f, "Payoff at expiry", 10.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kMist, VISE_TEXT_ALIGN_LEFT);
    ui.text_in_box(x + w - 126.0f, y + 2.0f, 118.0f, 13.0f, "BE " + ui::fmt_money(breakeven, false), 10.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kAmber, VISE_TEXT_ALIGN_RIGHT);
}

void HoodwinkOverlay::draw_candlestick_chart(LayoutCtx& ui,
                                             const std::vector<Candle>& candles,
                                             float x, float y, float w, float h) const
{
    if (candles.empty()) {
        ui.rect(x, y, w, h, ui::kPlate.with_alpha(0.55f), 10.0f);
        ui.text_in_box(x, y, w, h, "Waiting for candle bars...", 12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kDim, VISE_TEXT_ALIGN_CENTER);
        return;
    }
    const size_t max_bars = std::min<size_t>(candles.size(), 36u);
    const size_t start = candles.size() - max_bars;

    double lo = candles[start].low;
    double hi = candles[start].high;
    double max_vol = 1.0;
    for (size_t i = start; i < candles.size(); ++i) {
        lo = std::min(lo, candles[i].low);
        hi = std::max(hi, candles[i].high);
        max_vol = std::max(max_vol, candles[i].volume);
    }
    const double raw_lo = lo;
    const double raw_hi = hi;
    const double pad = std::max(0.05, (hi - lo) * 0.14);
    lo -= pad;
    hi += pad;
    const double range = std::max(0.01, hi - lo);

    const float vol_h = h * 0.22f;
    const float price_h = h - vol_h - 6.0f;
    const float slot_w = w / static_cast<float>(max_bars);
    const float body_w = std::max(2.0f, slot_w * 0.62f);

    // Subtle high / mid / low horizontal guides + compact range labels
    ui.line(x, y + 4.0f, x + w, y + 4.0f, ui::kGrid.with_alpha(0.65f), 1.0f);
    ui.line(x, y + price_h * 0.5f, x + w, y + price_h * 0.5f, ui::kGrid.with_alpha(0.45f), 1.0f);
    ui.line(x, y + price_h, x + w, y + price_h, ui::kGrid.with_alpha(0.65f), 1.0f);
    ui.text_in_box(x + w - 72.0f, y + 1.0f, 70.0f, 13.0f, ui::fmt_money(raw_hi, false), 10.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kDim, VISE_TEXT_ALIGN_RIGHT);
    ui.text_in_box(x + w - 72.0f, y + price_h - 13.0f, 70.0f, 13.0f, ui::fmt_money(raw_lo, false), 10.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kDim, VISE_TEXT_ALIGN_RIGHT);

    int hovered_k = -1;
    if (ui.hovered(x, y, w, h)) {
        const float rel = std::clamp((ui.local_mx() - x) / std::max(1.0f, w), 0.0f, 0.9999f);
        hovered_k = std::clamp(static_cast<int>(rel * static_cast<float>(max_bars)), 0, static_cast<int>(max_bars) - 1);
    }

    for (size_t k = 0; k < max_bars; ++k) {
        const auto& c = candles[start + k];
        const bool up = (c.close >= c.open);
        const bool is_hov = (static_cast<int>(k) == hovered_k);
        const ui::Color col = up ? ui::kMint : ui::kCoral;
        const float cx = x + (static_cast<float>(k) + 0.5f) * slot_w;

        if (is_hov) {
            ui.line(cx, y, cx, y + h, ui::kWhite.with_alpha(0.28f), 1.0f);
        }

        const float y_hi = y + price_h * static_cast<float>(1.0 - (c.high - lo) / range);
        const float y_lo = y + price_h * static_cast<float>(1.0 - (c.low - lo) / range);
        const float y_op = y + price_h * static_cast<float>(1.0 - (c.open - lo) / range);
        const float y_cl = y + price_h * static_cast<float>(1.0 - (c.close - lo) / range);

        ui.line(cx, y_hi, cx, y_lo, col.with_alpha(is_hov ? 1.0f : 0.75f), is_hov ? 1.6f : 1.2f);
        const float by = std::min(y_op, y_cl);
        const float bh = std::max(1.8f, std::abs(y_cl - y_op));
        ui.rect(cx - body_w * 0.5f, by, body_w, bh, is_hov ? ui::kWhite : col, 1.0f);

        // Volume histogram bar along bottom
        const float vh = std::max(1.5f, vol_h * static_cast<float>(c.volume / max_vol));
        ui.rect(cx - body_w * 0.5f, y + h - vh, body_w, vh, col.with_alpha(is_hov ? 0.55f : 0.28f), 1.0f);
    }

    if (hovered_k >= 0) {
        const auto& hc = candles[start + static_cast<size_t>(hovered_k)];
        char ohlc[96]{};
        std::snprintf(ohlc, sizeof(ohlc), "O $%.2f  H $%.2f  L $%.2f  C $%.2f",
                      hc.open, hc.high, hc.low, hc.close);
        ui.rect(x + 2.0f, y + 2.0f, std::min(w - 76.0f, 252.0f), 18.0f, ui::kNight.with_alpha(0.88f), 5.0f);
        ui.rect_outline(x + 2.0f, y + 2.0f, std::min(w - 76.0f, 252.0f), 18.0f, ui::kLine, 5.0f, 1.0f);
        ui.text_in_box(x + 6.0f, y + 2.0f, std::min(w - 84.0f, 244.0f), 18.0f,
                       ohlc, 10.0f, VISE_TEXT_WEIGHT_SEMIBOLD,
                       hc.close >= hc.open ? ui::kMint : ui::kCoral, VISE_TEXT_ALIGN_LEFT);
    }
}

void HoodwinkOverlay::render_phone_settings_sheet(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine)
{
    ui.rect(0.0f, 0.0f, 392.0f, 810.0f, ui::kNight.with_alpha(0.86f), 0.0f);
    ui.rect(16.0f, 64.0f, 360.0f, 668.0f, ui::kPlate, 18.0f);
    ui.rect_outline(16.0f, 64.0f, 360.0f, 668.0f, ui::kLine, 18.0f, 1.2f);

    ui.text_in_box(32.0f, 78.0f, 186.0f, 26.0f, "Hoodwink Settings", 17.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
    const bool lab_hov = ui.hovered(222.0f, 76.0f, 102.0f, 28.0f);
    ui.rect(222.0f, 76.0f, 102.0f, 28.0f, lab_hov ? ui::kHover : ui::kPine, 8.0f);
    ui.rect_outline(222.0f, 76.0f, 102.0f, 28.0f, ui::kMint.with_alpha(0.45f), 8.0f, 1.0f);
    ui.text_in_box(222.0f, 76.0f, 102.0f, 28.0f, "Test Lab (F8)", 11.0f, VISE_TEXT_WEIGHT_BOLD, ui::kMint, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(222.0f, 74.0f, 102.0f, 32.0f)) {
        phone_settings_open_ = false;
        mode_ = OverlayMode::Hidden;
        test_lab_open_ = true;
        push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.35f);
        return;
    }
    ui.icon_close(338.0f, 78.0f, ui::kMist);
    if (ui.clicked(330.0f, 70.0f, 38.0f, 38.0f)) {
        phone_settings_open_ = false;
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
        return;
    }

    auto toggle_row = [&](int32_t row_idx, float ry, const char* title, const char* sub, bool val, const char* flag_key, bool is_fib_wanted = false) {
        const bool foc = show_focus_ring() && settings_focus_idx_ == row_idx;
        const bool hov = ui.hovered(28.0f, ry, 336.0f, 50.0f);
        ui.rect(28.0f, ry, 336.0f, 50.0f, (hov || foc) ? ui::kHover : ui::kRaised, 11.0f);
        if (foc) ui.focus_ring(27.0f, ry - 1.0f, 338.0f, 52.0f, 12.0f);
        ui.text_in_box(40.0f, ry + 6.0f, 244.0f, 18.0f, title, 13.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(40.0f, ry + 25.0f, 244.0f, 16.0f, sub, 11.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);

        ui.rect(306.0f, ry + 13.0f, 44.0f, 24.0f, val ? ui::kMint : ui::kBarOff, 12.0f);
        ui.circle(val ? 338.0f : 318.0f, ry + 25.0f, 9.0f, val ? ui::kNight : ui::kMist);
        if (ui.clicked(28.0f, ry, 336.0f, 50.0f)) {
            if (is_fib_wanted) {
                engine.enqueue_command(CmdSetFibWantedEnabled{!val});
            } else {
                engine.enqueue_command(CmdSetNotificationFlag{flag_key, !val});
                if (std::string_view(flag_key) == "live_hud_widget_enabled")
                    live_hud_enabled_ = !val;
            }
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
        }
    };

    toggle_row(0, 116.0f, "In-Hand 3D Phone Glass", "Render Hoodwink onto held smartphone", snap.in_hand_3d_phone_enabled, "in_hand_3d_phone_enabled");
    toggle_row(1, 172.0f, "Live Activity HUD", "Top-right breaking news & position card", snap.live_hud_widget_enabled, "live_hud_widget_enabled");
    toggle_row(2, 228.0f, "Phone Alert Toasts", "Native GTA phone popups on hits & fills", snap.native_phone_hud_enabled, "native_phone_hud_enabled");
    toggle_row(3, 284.0f, "FIB Texts & Calls", "Compliance warnings & interactive replies", snap.fib_sms_and_calls_enabled, "fib_sms_and_calls_enabled");
    toggle_row(4, 340.0f, "FIB Wanted Escalation", "Spawn SWAT & wanted stars at 92% heat", snap.fib_wanted_enabled, "", true);
    toggle_row(5, 396.0f, "Mirror to VISE Social", "Post breaking catalysts to in-game social", snap.mirror_to_vise_social, "mirror_to_vise_social");
    toggle_row(6, 452.0f, "Phone Sound Cues", "Play audio chimes on fills & alerts", snap.play_phone_sound, "play_phone_sound");

    // Row 7: Periodic SMS Digest Interval cycler
    {
        const float ry = 508.0f;
        const bool foc = show_focus_ring() && settings_focus_idx_ == 7;
        const bool hov = ui.hovered(28.0f, ry, 336.0f, 50.0f);
        ui.rect(28.0f, ry, 336.0f, 50.0f, (hov || foc) ? ui::kHover : ui::kRaised, 11.0f);
        if (foc) ui.focus_ring(27.0f, ry - 1.0f, 338.0f, 52.0f, 12.0f);
        ui.text_in_box(40.0f, ry + 6.0f, 200.0f, 18.0f, "SMS Digest Interval", 13.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(40.0f, ry + 25.0f, 200.0f, 16.0f, "Periodic portfolio text summary", 11.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
        const bool sms_on = (snap.sms_digest_interval_minutes > 0);
        ui.rect(260.0f, ry + 12.0f, 92.0f, 26.0f, sms_on ? ui::kPine : ui::kPlate, 8.0f);
        ui.text_in_box(260.0f, ry + 12.0f, 92.0f, 26.0f, fmt_sms_pill_label(snap.sms_digest_interval_minutes),
                       11.5f, VISE_TEXT_WEIGHT_BOLD, sms_on ? ui::kMint : ui::kMist, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(28.0f, ry, 336.0f, 50.0f)) {
            const int32_t next_min = next_sms_digest_interval(snap.sms_digest_interval_minutes);
            engine.enqueue_command(CmdSetSmsDigestInterval{next_min});
            toast_text_ = fmt_sms_toast_label(next_min);
            toast_is_error_ = false;
            toast_total_sec_ = 2.4f;
            toast_remaining_sec_ = 2.4f;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
        }
    }

    // Utility buttons: Replay Tutorial (8) | Reload Config (9)
    const float by = 574.0f;
    const bool rt_foc = show_focus_ring() && settings_focus_idx_ == 8;
    ui.rect(28.0f, by, 162.0f, 44.0f, (ui.hovered(28.0f, by, 162.0f, 44.0f) || rt_foc) ? ui::kHover : ui::kRaised, 11.0f);
    if (rt_foc) ui.focus_ring(27.0f, by - 1.0f, 164.0f, 46.0f, 12.0f);
    ui.text_in_box(28.0f, by, 162.0f, 44.0f, "Replay tutorial", 13.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(28.0f, by, 162.0f, 44.0f)) {
        phone_settings_open_ = false;
        onboard_step_ = 0;
        engine.enqueue_command(CmdResetOnboarding{});
        transition_phone_screen_locked(PhoneScreen::Onboarding, 1);
        return;
    }

    const bool rc_foc = show_focus_ring() && settings_focus_idx_ == 9;
    ui.rect(202.0f, by, 162.0f, 44.0f, (ui.hovered(202.0f, by, 162.0f, 44.0f) || rc_foc) ? ui::kHover : ui::kRaised, 11.0f);
    if (rc_foc) ui.focus_ring(201.0f, by - 1.0f, 164.0f, 46.0f, 12.0f);
    ui.text_in_box(202.0f, by, 162.0f, 44.0f, "Reload config", 13.0f, VISE_TEXT_WEIGHT_BOLD, ui::kMint, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(202.0f, by, 162.0f, 44.0f)) {
        engine.enqueue_command(CmdReloadConfig{});
        toast_text_ = "Reloaded Hoodwink config files";
        toast_is_error_ = false;
        toast_total_sec_ = 2.4f;
        toast_remaining_sec_ = 2.4f;
        push_feedback_cue_locked(UiFeedbackCueKind::FillSuccess, 0.4f);
    }

    const bool dn_foc = show_focus_ring() && settings_focus_idx_ == 10;
    ui.rect(28.0f, 634.0f, 336.0f, 46.0f, ui::kWhite, 12.0f);
    if (dn_foc) ui.focus_ring(26.0f, 632.0f, 340.0f, 50.0f, 13.0f);
    ui.text_in_box(28.0f, 634.0f, 336.0f, 46.0f, "Done", 14.5f, VISE_TEXT_WEIGHT_BOLD, ui::kNight, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(28.0f, 634.0f, 336.0f, 46.0f)) {
        phone_settings_open_ = false;
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
    }
    if (show_focus_ring()) {
        ui.text_in_box(28.0f, 692.0f, 336.0f, 20.0f, "D-Pad Navigate · A Toggle · B Close",
                       11.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kDim, VISE_TEXT_ALIGN_CENTER);
    }
}

void HoodwinkOverlay::render_phone_fib_sheet(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine)
{
    ui.rect(0.0f, 0.0f, 392.0f, 810.0f, ui::kNight.with_alpha(0.86f), 0.0f);
    ui.rect(16.0f, 118.0f, 360.0f, 548.0f, ui::kPlate, 18.0f);
    const bool hot = (snap.fib_tier >= FibHeatTier::Scrutiny);
    ui.rect_outline(16.0f, 118.0f, 360.0f, 548.0f, hot ? ui::kCoral.with_alpha(0.65f) : ui::kLine, 18.0f, 1.3f);

    if (snap.fib_tier >= FibHeatTier::HighAlert) {
        logos_.draw_logo(ui.draw, "WANTED_STAR", ui.sx(30.0f), ui.sy(134.0f), ui.sv(22.0f), ui.sv(22.0f), ui.eff_alpha(1.0f));
    } else {
        logos_.draw_logo(ui.draw, "FIB_CCTV", ui.sx(30.0f), ui.sy(135.0f), ui.sv(20.0f), ui.sv(20.0f), ui.eff_alpha(1.0f));
    }
    ui.text_in_box(58.0f, 132.0f, 240.0f, 26.0f, "FIB Compliance Desk", 16.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
    ui.icon_close(338.0f, 132.0f, ui::kMist);
    if (ui.clicked(330.0f, 124.0f, 38.0f, 38.0f)) {
        phone_fib_sheet_open_ = false;
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
        return;
    }

    const int pct = std::clamp(static_cast<int>(std::round(snap.fib_heat)), 0, 100);
    const ui::Color tier_fg = (snap.fib_tier == FibHeatTier::Clean) ? ui::kMint
                              : (snap.fib_tier == FibHeatTier::Watchlist ? ui::kAmber : ui::kCoral);
    const ui::Color tier_bg = (snap.fib_tier == FibHeatTier::Clean) ? ui::kPine
                              : (snap.fib_tier == FibHeatTier::Watchlist ? ui::kAmberBg : ui::kRust);

    ui.rect(28.0f, 170.0f, 336.0f, 92.0f, ui::kRaised, 12.0f);
    ui.text_in_box(40.0f, 180.0f, 170.0f, 20.0f, std::string(fib_heat_tier_str(snap.fib_tier)) + " tier",
                   14.0f, VISE_TEXT_WEIGHT_BOLD, tier_fg, VISE_TEXT_ALIGN_LEFT);
    ui.rect(264.0f, 178.0f, 88.0f, 24.0f, tier_bg, 7.0f);
    ui.text_in_box(264.0f, 178.0f, 88.0f, 24.0f, "Heat " + std::to_string(pct) + "%",
                   12.0f, VISE_TEXT_WEIGHT_BOLD, tier_fg, VISE_TEXT_ALIGN_CENTER);

    draw_fib_meter(ui, snap.fib_heat, 40.0f, 212.0f, 312.0f, 10.0f, 11.0f, 4.0f, 11.5f);

    std::string penalty_txt = (snap.active_extra_spread_pct > 0.001)
                                  ? ("Active penalty: +" + ui::fmt_pct_1dec(snap.active_extra_spread_pct * 100.0, false) + " spread surcharge")
                                  : "Normal broker spreads · No surcharges";
    if (snap.fib_cooling_remaining_min > 1.0) {
        penalty_txt = "Cooling-off active (" + std::to_string(static_cast<int>(std::ceil(snap.fib_cooling_remaining_min))) + "m left) · 2x decay";
    }
    ui.text_in_box(40.0f, 238.0f, 312.0f, 18.0f, penalty_txt, 11.5f, VISE_TEXT_WEIGHT_SEMIBOLD,
                   snap.fib_cooling_remaining_min > 1.0 ? ui::kMint : ui::kMist, VISE_TEXT_ALIGN_LEFT);

    // Audited tickers list
    ui.rect(28.0f, 272.0f, 336.0f, 94.0f, ui::kRaised, 12.0f);
    ui.text_in_box(40.0f, 282.0f, 312.0f, 18.0f, "Tickers under FIB Audit", 12.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
    if (snap.scrutinized_symbols.empty()) {
        ui.text_wrapped(40.0f, 304.0f, 312.0f, 17.0f, 3,
                        "No symbols flagged. Clean rebound trades and covered options cool heat faster.",
                        11.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist);
    } else {
        std::string syms;
        for (size_t i = 0; i < snap.scrutinized_symbols.size(); ++i) {
            if (i > 0) syms += "   ";
            syms += "$" + snap.scrutinized_symbols[i];
        }
        ui.text_in_box(40.0f, 306.0f, 312.0f, 20.0f, ui.ellipsize(syms, 310.0f, 13.0f, VISE_TEXT_WEIGHT_BOLD),
                       13.0f, VISE_TEXT_WEIGHT_BOLD, ui::kCoral, VISE_TEXT_ALIGN_LEFT);
        ui.text_wrapped(40.0f, 329.0f, 312.0f, 15.0f, 2,
                        "Repeat hits on audited tickers suffer dampened price impact until scrutiny fades.",
                        11.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist);
    }

    // Action 0: Voluntary 2H Cooling-Off (-12% heat + 2x decay)
    const bool cool_on = (snap.fib_cooling_remaining_min > 1.0);
    const bool c_foc = show_focus_ring() && fib_sheet_focus_idx_ == 0;
    const bool c_hov = ui.hovered(28.0f, 378.0f, 336.0f, 54.0f);
    ui.rect(28.0f, 378.0f, 336.0f, 54.0f, cool_on ? ui::kPlate : ((c_hov || c_foc) ? ui::kHover : ui::kPine), 11.0f);
    if (c_foc) ui.focus_ring(27.0f, 377.0f, 338.0f, 56.0f, 12.0f);
    ui.text_in_box(40.0f, 385.0f, 312.0f, 19.0f,
                   cool_on ? "Cooling-Off Promise Active (2x Decay)" : "Log 2H Cooling-Off (-12% Heat, 2x Decay)",
                   12.5f, VISE_TEXT_WEIGHT_BOLD, cool_on ? ui::kDim : ui::kMint, VISE_TEXT_ALIGN_LEFT);
    ui.text_in_box(40.0f, 406.0f, 312.0f, 17.0f,
                   "Avoid insider plays for 2 game hours to scrub heat fast.",
                   11.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
    if (!cool_on && ui.clicked(28.0f, 378.0f, 336.0f, 54.0f)) {
        engine.enqueue_command(CmdStartFibCoolingOff{});
        toast_text_ = "2H Cooling-Off logged (-12% Heat, 2x decay)";
        toast_is_error_ = false;
        toast_total_sec_ = 2.8f;
        toast_remaining_sec_ = 2.8f;
        push_feedback_cue_locked(UiFeedbackCueKind::FillSuccess, 0.45f);
    }

    // Action 1: Retain Compliance Counsel (5% cash, $1.5k-$15k -> -30% heat)
    const double fee = std::round(std::clamp(snap.cash_available * 0.05, 1500.0, 15000.0));
    const bool can_counsel = (snap.fib_heat >= 1.0 && snap.cash_available >= fee);
    const bool f_foc = show_focus_ring() && fib_sheet_focus_idx_ == 1;
    const bool f_hov = ui.hovered(28.0f, 442.0f, 336.0f, 54.0f);
    ui.rect(28.0f, 442.0f, 336.0f, 54.0f, !can_counsel ? ui::kPlate : ((f_hov || f_foc) ? ui::kHover : ui::kAmberBg), 11.0f);
    if (f_foc) ui.focus_ring(27.0f, 441.0f, 338.0f, 56.0f, 12.0f);
    ui.text_in_box(40.0f, 449.0f, 312.0f, 19.0f,
                   "Retain Compliance Counsel (-30% Heat · " + ui::fmt_money_whole(fee) + ")",
                   12.5f, VISE_TEXT_WEIGHT_BOLD, can_counsel ? ui::kAmber : ui::kDim, VISE_TEXT_ALIGN_LEFT);
    ui.text_in_box(40.0f, 470.0f, 312.0f, 17.0f,
                   snap.fib_heat < 1.0 ? "Your ledger is already clean." : "Settles immediately via BuckMe.",
                   11.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
    if (can_counsel && ui.clicked(28.0f, 442.0f, 336.0f, 54.0f)) {
        engine.enqueue_command(CmdRetainFibCounsel{});
        toast_text_ = "Compliance counsel retained (-30% FIB Heat)";
        toast_is_error_ = false;
        toast_total_sec_ = 2.8f;
        toast_remaining_sec_ = 2.8f;
        push_feedback_cue_locked(UiFeedbackCueKind::FillSuccess, 0.55f);
    }

    // Action 2: Open Full F7 Terminal | Action 3: Done
    const bool f7_foc = show_focus_ring() && fib_sheet_focus_idx_ == 2;
    ui.rect(28.0f, 512.0f, 336.0f, 42.0f, (ui.hovered(28.0f, 512.0f, 336.0f, 42.0f) || f7_foc) ? ui::kHover : ui::kRaised, 11.0f);
    if (f7_foc) ui.focus_ring(27.0f, 511.0f, 338.0f, 44.0f, 12.0f);
    ui.text_in_box(28.0f, 512.0f, 336.0f, 42.0f, "Open F7 Terminal", 13.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(28.0f, 512.0f, 336.0f, 42.0f)) {
        phone_fib_sheet_open_ = false;
        mode_ = OverlayMode::ExpandedF7;
        opened_from_native_phone_ = false;
        f7_focus_pane_ = 0;
        push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.45f);
        return;
    }

    const bool dn_foc = show_focus_ring() && fib_sheet_focus_idx_ == 3;
    ui.rect(28.0f, 566.0f, 336.0f, 44.0f, ui::kWhite, 12.0f);
    if (dn_foc) ui.focus_ring(26.0f, 564.0f, 340.0f, 48.0f, 13.0f);
    ui.text_in_box(28.0f, 566.0f, 336.0f, 44.0f, "Done", 14.0f, VISE_TEXT_WEIGHT_BOLD, ui::kNight, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(28.0f, 566.0f, 336.0f, 44.0f)) {
        phone_fib_sheet_open_ = false;
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
    }

    if (!snap.player_context.protagonist_name.empty()) {
        ui.text_in_box(28.0f, 622.0f, 336.0f, 18.0f,
                       "Account holder: " + snap.player_context.protagonist_name + " · Leonida Exchange",
                       11.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kDim, VISE_TEXT_ALIGN_CENTER);
    }
}

void HoodwinkOverlay::render_phone_targets_sheet(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine)
{
    const UiTickerView* t = find_ticker(snap, selected_symbol_);
    if (!t) {
        phone_targets_sheet_open_ = false;
        return;
    }

    ui.rect(0.0f, 0.0f, 392.0f, 810.0f, ui::kNight.with_alpha(0.86f), 0.0f);
    const float sx = 16.0f;
    const float sy = 112.0f;
    const float sw = 360.0f;
    const float sh = 576.0f;
    ui.rect(sx, sy, sw, sh, ui::kPlate, 18.0f);
    ui.rect_outline(sx, sy, sw, sh, ui::kLine, 18.0f, 1.3f);

    if (ui.input.mouse_pressed && !ui.hovered(sx, sy, sw, sh)) {
        phone_targets_sheet_open_ = false;
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.25f);
        return;
    }

    const auto sites = pois_for_symbol(snap, t->symbol);
    draw_logo_badge(ui, t->symbol, t->accent_hex, sx + 14.0f, sy + 14.0f, 34.0f, 10.0f);
    float nw = 0.0f, nh = 0.0f;
    const std::string tname = ui.ellipsize(t->name, 194.0f, 15.0f, VISE_TEXT_WEIGHT_BOLD);
    ui.measure_text(tname, 15.0f, VISE_TEXT_WEIGHT_BOLD, nw, nh);
    ui.text_in_box(sx + 56.0f, sy + 13.0f, nw + 4.0f, 21.0f, tname,
                   15.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
    ui.draw_ticker_pill(sx + 62.0f + nw, sy + 15.0f, t->symbol, t->accent_hex, 17.0f, 10.0f);
    const std::string sub = std::to_string(sites.size()) +
                            (sites.size() == 1 ? " location" : " locations");
    ui.text_in_box(sx + 56.0f, sy + 35.0f, 250.0f, 17.0f, sub, 11.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);

    ui.icon_close(sx + sw - 38.0f, sy + 16.0f, ui::kMist);
    if (ui.clicked(sx + sw - 46.0f, sy + 8.0f, 38.0f, 38.0f)) {
        phone_targets_sheet_open_ = false;
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
        return;
    }

    float cur_y = sy + 60.0f;
    // Show ETF constituent quick-jump chips (or parent ETF chips) so shell/ETF ownership is obvious.
    if (t->is_etf && !t->etf_constituents.empty()) {
        ui.rect(sx + 12.0f, cur_y, sw - 24.0f, 34.0f, ui::kRaised, 10.0f);
        ui.text_in_box(sx + 20.0f, cur_y, 58.0f, 34.0f, "Tracks:", 11.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kDim, VISE_TEXT_ALIGN_LEFT);
        float cx = sx + 74.0f;
        for (size_t i = 0; i < t->etf_constituents.size(); ++i) {
            const std::string& csym = t->etf_constituents[i];
            const float cw = 48.0f;
            if (cx + cw > sx + sw - 18.0f) break;
            const bool chov = ui.hovered(cx, cur_y + 5.0f, cw, 24.0f);
            ui.rect(cx, cur_y + 5.0f, cw, 24.0f, chov ? ui::kHover : ui::kPlate, 7.0f);
            ui.text_in_box(cx, cur_y + 5.0f, cw, 24.0f, "$" + csym, 10.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
            if (ui.clicked(cx, cur_y + 5.0f, cw, 24.0f)) {
                selected_symbol_ = csym;
                targets_sheet_focus_idx_ = 0;
                targets_sheet_scroll_ = 0;
                targets_sheet_scroll_px_ = 0.0f;
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
                return;
            }
            cx += cw + 5.0f;
        }
        cur_y += 42.0f;
    } else if (!t->parent_etfs.empty()) {
        std::string etf_line = "Tracked by ETF:";
        for (const auto& esym : t->parent_etfs) etf_line += "  $" + esym;
        ui.text_in_box(sx + 14.0f, cur_y, sw - 28.0f, 18.0f, etf_line, 11.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kBlue, VISE_TEXT_ALIGN_LEFT);
        cur_y += 24.0f;
    }

    const float list_top = cur_y;
    const float footer_h = gamepad_mode_ ? 80.0f : 62.0f;
    const float list_h = std::max(120.0f, (sy + sh - footer_h) - list_top);
    constexpr float kRowStep = 62.0f;
    const int32_t kVis = std::max<int32_t>(1, static_cast<int32_t>(list_h / kRowStep));
    const int32_t n_sites = static_cast<int32_t>(sites.size());
    const int32_t max_sc = std::max<int32_t>(0, n_sites - kVis);
    targets_sheet_scroll_ = std::clamp(targets_sheet_scroll_, 0, max_sc);
    if (n_sites > 0)
        targets_sheet_focus_idx_ = std::clamp(targets_sheet_focus_idx_, 0, n_sites - 1);

    if (n_sites == 0) {
        ui.rect(sx + 12.0f, list_top + 8.0f, sw - 24.0f, 76.0f, ui::kRaised, 12.0f);
        ui.text_wrapped(sx + 24.0f, list_top + 22.0f, sw - 48.0f, 18.0f, 3,
                        "No fixed facilities mapped for $" + t->symbol + " yet — catalyst is driven by mobile fleets or macro events.",
                        12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist);
    } else {
        update_list_drag(ui, 7, sx + 10.0f, list_top, sw - 22.0f, list_h, kRowStep, targets_sheet_scroll_, max_sc);
        draw_scrollbar_interactive(ui, sx + sw - 9.0f, list_top + 4.0f, list_h - 8.0f, kVis, n_sites, targets_sheet_scroll_, max_sc);

        const bool in_clip = (ui.local_my() >= list_top && ui.local_my() <= list_top + list_h);
        ui.push_clip(sx + 10.0f, list_top, sw - 22.0f, list_h);
        for (int32_t i = 0; i < n_sites; ++i) {
            const float ry = list_top + static_cast<float>(i) * kRowStep - targets_sheet_scroll_px_;
            if (ry + 56.0f < list_top || ry > list_top + list_h)
                continue;

            const UiPoiView* p = sites[static_cast<size_t>(i)];
            const bool foc = show_focus_ring() && targets_sheet_focus_idx_ == i;
            const bool hov = in_clip && ui.hovered(sx + 12.0f, ry, sw - 28.0f, 56.0f);
            const bool routed = (!active_routed_poi_id_.empty() && active_routed_poi_id_ == p->id);

            ui.rect(sx + 12.0f, ry, sw - 28.0f, 56.0f, (hov || foc) ? ui::kHover : ui::kRaised, 12.0f);
            if (foc) ui.focus_ring(sx + 12.0f, ry, sw - 28.0f, 56.0f, 12.0f);

            ui.text_in_box(sx + 22.0f, ry + 8.0f, 232.0f, 20.0f,
                           ui.ellipsize(p->label, 230.0f, 13.5f, VISE_TEXT_WEIGHT_SEMIBOLD),
                           13.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);

            // Single quiet subtitle: parent ticker (if ETF) or 1-word kind
            const std::string sub_lbl = t->is_etf
                ? ("$" + p->ticker)
                : std::string(ui::poi_kind_short_label(p->kind));
            ui.text_in_box(sx + 22.0f, ry + 30.0f, 200.0f, 17.0f, sub_lbl,
                           12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);

            // Clean right-aligned distance + subtle pin only on routed / hover / focus (zero noisy button boxes!)
            const ui::Color dist_col = routed ? ui::kMint : ui::kWhite;
            if (routed || hov || foc) {
                ui.icon_pin(sx + sw - 92.0f, ry + 18.0f, ui::kMint);
            }
            ui.text_in_box(sx + sw - 84.0f, ry + 8.0f, 62.0f, 20.0f,
                           ui::fmt_distance_m(p->distance_m),
                           13.5f, VISE_TEXT_WEIGHT_SEMIBOLD, dist_col, VISE_TEXT_ALIGN_RIGHT);
            if (routed) {
                ui.text_in_box(sx + sw - 84.0f, ry + 30.0f, 62.0f, 16.0f, "Routed",
                               11.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kMint, VISE_TEXT_ALIGN_RIGHT);
            } else if (i == 0) {
                ui.text_in_box(sx + sw - 84.0f, ry + 30.0f, 62.0f, 16.0f, "Nearest",
                               11.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_RIGHT);
            }

            if (in_clip && ui.list_clicked(sx + 12.0f, ry, sw - 28.0f, 56.0f)) {
                route_to_poi_locked(engine, *p);
                phone_targets_sheet_open_ = false;
                ui.pop_clip();
                return;
            }
        }
        ui.pop_clip();
    }

    if (gamepad_mode_) {
        const std::string g_hint = t->is_etf
            ? "U/D Pick Site · A Set GPS · X Open Stock · B Close"
            : "U/D Pick Site · A Set GPS · B Close";
        ui.text_in_box(sx + 12.0f, sy + sh - 74.0f, sw - 24.0f, 18.0f, g_hint,
                       11.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kMint, VISE_TEXT_ALIGN_CENTER);
    }

    ui.rect(sx + 12.0f, sy + sh - 52.0f, sw - 24.0f, 40.0f, ui::kRaised, 11.0f);
    ui.text_in_box(sx + 12.0f, sy + sh - 52.0f, sw - 24.0f, 40.0f, "Close",
                   13.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(sx + 12.0f, sy + sh - 52.0f, sw - 24.0f, 40.0f)) {
        phone_targets_sheet_open_ = false;
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
    }
}

namespace {
int32_t nice_qty_step(double raw) noexcept
{
    static constexpr int32_t kSteps[] = {1, 2, 5, 10, 25, 50, 100, 250, 500, 1000, 2500, 5000, 10000};
    for (int32_t s : kSteps) {
        if (static_cast<double>(s) >= raw)
            return s;
    }
    return 10000;
}
} // namespace

int32_t HoodwinkOverlay::compute_max_option_contracts(const UiSnapshot& snap,
                                                      const UiTickerView& ticker,
                                                      const OptionQuote& quote,
                                                      OptionStrategy strat) const
{
    const int32_t mult = std::max(1, static_cast<int32_t>(std::round(infer_option_multiplier(quote))));
    int64_t cap = 1;
    if (strat == OptionStrategy::SellCoveredCall) {
        int32_t unlocked = 0;
        for (const auto& sp : snap.share_positions) {
            if (sp.symbol == ticker.symbol) {
                unlocked = sp.unlocked_quantity;
                break;
            }
        }
        cap = std::max<int64_t>(1, unlocked / mult);
    } else if (strat == OptionStrategy::SellCashSecuredPut) {
        const double col_per_ct = std::max(1.0, quote.strike * static_cast<double>(mult));
        cap = std::max<int64_t>(1, static_cast<int64_t>(std::floor(std::max(0.0, snap.cash_available) / col_per_ct)));
    } else {
        const double cost_per_ct = std::max(0.01, quote.contract_ask);
        cap = std::max<int64_t>(1, static_cast<int64_t>(std::floor(std::max(0.0, snap.cash_available) / cost_per_ct)));
    }
    return static_cast<int32_t>(std::clamp<int64_t>(cap, 1, 50000));
}

int32_t HoodwinkOverlay::compute_max_shares(const UiSnapshot& snap,
                                            const UiTickerView& ticker,
                                            bool sell_mode) const
{
    if (sell_mode) {
        int32_t unlocked = 0;
        for (const auto& sp : snap.share_positions) {
            if (sp.symbol == ticker.symbol) {
                unlocked = sp.unlocked_quantity;
                break;
            }
        }
        return std::clamp<int32_t>(std::max(1, unlocked), 1, 1000000);
    }
    const bool limit_buy = mode_ == OverlayMode::Phone && shares_limit_mode_;
    const double px = limit_buy ? share_limit_price(ticker.price) : std::max(0.01, ticker.price);
    const int64_t affordable = static_cast<int64_t>(std::floor(std::max(0.0, snap.cash_available) / px));
    return static_cast<int32_t>(std::clamp<int64_t>(affordable, 1, 1000000));
}

int32_t HoodwinkOverlay::next_gamepad_qty_step(int32_t dir, int32_t max_val, uint64_t now_ms)
{
    if (dir != 0 && dir == qty_repeat_dir_ && qty_repeat_last_ms_ > 0 &&
        now_ms >= qty_repeat_last_ms_ && (now_ms - qty_repeat_last_ms_) <= 280u) {
        ++qty_repeat_streak_;
    } else {
        qty_repeat_dir_ = dir;
        qty_repeat_streak_ = 0;
    }
    qty_repeat_last_ms_ = now_ms;

    if (qty_repeat_streak_ < 4)
        return 1;
    if (qty_repeat_streak_ < 10)
        return std::max<int32_t>(2, nice_qty_step(static_cast<double>(max_val) * 0.015));
    if (qty_repeat_streak_ < 17)
        return std::max<int32_t>(5, nice_qty_step(static_cast<double>(max_val) * 0.045));
    return std::max<int32_t>(15, nice_qty_step(static_cast<double>(max_val) * 0.11));
}

int32_t HoodwinkOverlay::hold_stepper_delta(LayoutCtx& ui, int32_t btn_id,
                                            float x, float y, float w, float h,
                                            int32_t max_val)
{
    if (ui.clicked(x, y, w, h)) {
        hold_btn_id_ = btn_id;
        hold_btn_elapsed_ = 0.0f;
        hold_btn_next_tick_ = 0.28f;
        qty_slider_knob_scale_ = 1.14f;
        return 1;
    }
    if (hold_btn_id_ == btn_id) {
        if (!ui.input.mouse_down) {
            hold_btn_id_ = 0;
            hold_btn_elapsed_ = 0.0f;
            return 0;
        }
        if (ui.hovered(x - 14.0f, y - 14.0f, w + 28.0f, h + 28.0f)) {
            hold_btn_elapsed_ += last_dt_;
            if (hold_btn_elapsed_ >= hold_btn_next_tick_) {
                const float interval = (hold_btn_elapsed_ >= 2.0f) ? 0.050f
                                       : (hold_btn_elapsed_ >= 1.0f ? 0.070f : 0.095f);
                hold_btn_next_tick_ = hold_btn_elapsed_ + interval;
                qty_slider_knob_scale_ = 1.18f;
                if (hold_btn_elapsed_ >= 2.3f)
                    return std::max<int32_t>(15, nice_qty_step(static_cast<double>(max_val) * 0.09));
                if (hold_btn_elapsed_ >= 1.4f)
                    return std::max<int32_t>(5, nice_qty_step(static_cast<double>(max_val) * 0.035));
                if (hold_btn_elapsed_ >= 0.75f)
                    return std::max<int32_t>(2, nice_qty_step(static_cast<double>(max_val) * 0.012));
                return 1;
            }
        }
    }
    return 0;
}

bool HoodwinkOverlay::draw_qty_slider(LayoutCtx& ui, int32_t slider_id,
                                      float x, float y, float w,
                                      int32_t& val, int32_t min_val, int32_t max_val,
                                      uint32_t accent_hex, bool focused)
{
    max_val = std::max(min_val, max_val);
    const ui::Color accent = ui::rgb_hex(accent_hex);

    // Non-linear power curve gives silky fine control near small quantities while sweeping
    // smoothly all the way to multi-thousand contract/share whale sizes!
    const double span = static_cast<double>(std::max(1, max_val - min_val));
    const double expo = (max_val <= 25) ? 1.0 : (max_val <= 250 ? 1.5 : (max_val <= 4000 ? 2.0 : 2.35));

    auto val_to_norm = [&](int32_t v) -> float {
        if (max_val <= min_val) return 1.0f;
        const double lin = std::clamp(static_cast<double>(v - min_val) / span, 0.0, 1.0);
        return static_cast<float>(std::pow(lin, 1.0 / expo));
    };
    auto norm_to_val = [&](float r) -> int32_t {
        r = std::clamp(r, 0.0f, 1.0f);
        if (max_val <= min_val) return min_val;
        if (r >= 0.992f) return max_val;
        if (r <= 0.006f) return min_val;
        double raw = static_cast<double>(min_val) + std::pow(static_cast<double>(r), expo) * span;
        if (raw > 2500.0)      raw = std::round(raw / 50.0) * 50.0;
        else if (raw > 500.0)  raw = std::round(raw / 10.0) * 10.0;
        else if (raw > 100.0)  raw = std::round(raw / 5.0) * 5.0;
        else                   raw = std::round(raw);
        return std::clamp(static_cast<int32_t>(raw), min_val, max_val);
    };

    const bool hov = ui.hovered(x - 10.0f, y - 14.0f, w + 20.0f, 34.0f);
    bool changed = false;
    if (ui.input.mouse_pressed && hov) {
        active_slider_id_ = slider_id;
    }
    if (active_slider_id_ == slider_id) {
        if (ui.input.mouse_down) {
            const float r = std::clamp((ui.local_mx() - x) / std::max(1.0f, w), 0.0f, 1.0f);
            const int32_t next_v = norm_to_val(r);
            if (next_v != val) {
                val = next_v;
                changed = true;
            }
            qty_slider_knob_scale_ = 1.24f;
        } else {
            active_slider_id_ = 0;
        }
    }

    const float norm = val_to_norm(val);
    const float kx = x + norm * w;

    // Onboarding OB 03 tactile pill track + glowing mint/coral fill + popped white-ring knob
    ui.rect(x, y, w, 6.5f, ui::rgb_hex(0x282B31), 3.25f);
    ui.rect(x, y, std::max(4.0f, kx - x), 6.5f, accent, 3.25f);

    const bool active = (active_slider_id_ == slider_id) || hov || focused;
    const float tr = 9.0f * (active ? std::max(1.08f, qty_slider_knob_scale_) : qty_slider_knob_scale_);
    if (active)
        ui.circle(kx, y + 3.25f, tr + 4.0f, accent.with_alpha(focused ? 0.34f : 0.24f));
    ui.circle(kx, y + 3.25f, tr, ui::kWhite);
    ui.circle(kx, y + 3.25f, tr * 0.56f, accent);
    return changed;
}

int32_t HoodwinkOverlay::resolve_strike_index(const UiOptionChainView& chain) const
{
    const int32_t n_strikes = static_cast<int32_t>(chain.strikes.size());
    if (n_strikes <= 0)
        return 0;
    const int32_t count = std::min<int32_t>(6, n_strikes);
    const int32_t start_i = (n_strikes > 6) ? (n_strikes - 6) / 2 : 0;

    if (selected_strike_price_ > 0.01) {
        int32_t best_idx = -1;
        double best_diff = 1e9;
        for (int32_t i = start_i; i < start_i + count; ++i) {
            const double d = std::abs(chain.strikes[static_cast<size_t>(i)].strike - selected_strike_price_);
            if (d < best_diff) {
                best_diff = d;
                best_idx = i;
            }
        }
        if (best_idx >= start_i && best_diff <= std::max(5.0, chain.spot_price * 0.15)) {
            return best_idx;
        }
    }
    return ui::resolve_default_strike_index(chain, chain.kind, selected_strike_idx_, start_i, count);
}

OverlayInputState HoodwinkOverlay::poll_win32_input(const vise_draw_api_v1& draw)
{
    OverlayInputState st{};
#ifdef _WIN32
    if (!is_foreground_current_process()) {
        prev_mouse_down_ = false;
        return st;
    }
    HWND fg = GetForegroundWindow();
    POINT pt{};
    if (fg && GetCursorPos(&pt) && ScreenToClient(fg, &pt)) {
        RECT cr{};
        GetClientRect(fg, &cr);
        const float cw = static_cast<float>(std::max<LONG>(1, cr.right - cr.left));
        const float ch = static_cast<float>(std::max<LONG>(1, cr.bottom - cr.top));
        const float vw = draw.viewport_width > 1.0f ? draw.viewport_width : cw;
        const float vh = draw.viewport_height > 1.0f ? draw.viewport_height : ch;
        st.mouse_x = static_cast<float>(pt.x) * (vw / cw);
        st.mouse_y = static_cast<float>(pt.y) * (vh / ch);
    }
    const bool down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    st.mouse_down = down;
    st.mouse_pressed = down && !prev_mouse_down_;
    st.mouse_released = !down && prev_mouse_down_;
    prev_mouse_down_ = down;
#else
    (void)draw;
#endif
    return st;
}

void HoodwinkOverlay::poll_keyboard_hotkeys_locked(uint64_t now_ms)
{
#ifdef _WIN32
    if (!is_foreground_current_process()) {
        prev_polled_keys_.fill(false);
        polled_key_fired_.fill(false);
        return;
    }
    static constexpr uint32_t kKeys[23] = {
        VK_F6, VK_F7, VK_F8, VK_ESCAPE, VK_BACK, VK_TAB, VK_RETURN,
        VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT, VK_PRIOR, VK_NEXT,
        '1', '2', '3', '4', '5',
        'Q', 'E', VK_SPACE, 'X', 'Y'
    };
    const bool any_ui_open = (mode_ != OverlayMode::Hidden) || test_lab_open_;
    const int count = any_ui_open ? 23 : 3;
    const bool ctrl_or_shift =
        ((GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0) ||
        ((GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0);
    for (int i = 0; i < count; ++i) {
        if (kKeys[i] == VK_F8 && ctrl_or_shift) {
            prev_polled_keys_[static_cast<size_t>(i)] = false;
            continue;
        }
        const bool down = (GetAsyncKeyState(static_cast<int>(kKeys[i])) & 0x8000) != 0;
        const bool is_dir = (kKeys[i] == VK_UP || kKeys[i] == VK_DOWN ||
                             kKeys[i] == VK_LEFT || kKeys[i] == VK_RIGHT);
        if (down) {
            if (!prev_polled_keys_[static_cast<size_t>(i)]) {
                prev_polled_keys_[static_cast<size_t>(i)] = true;
                polled_key_fired_[static_cast<size_t>(i)] = true;
                key_next_repeat_ms_[static_cast<size_t>(i)] = now_ms + 320u;
                handle_key_locked(kKeys[i], now_ms);
            } else if (is_dir && now_ms >= key_next_repeat_ms_[static_cast<size_t>(i)]) {
                key_next_repeat_ms_[static_cast<size_t>(i)] = now_ms + 65u;
                handle_key_locked(kKeys[i], now_ms);
            }
        } else {
            prev_polled_keys_[static_cast<size_t>(i)] = false;
            polled_key_fired_[static_cast<size_t>(i)] = false;
            key_next_repeat_ms_[static_cast<size_t>(i)] = 0u;
        }
    }
    if (!any_ui_open) {
        for (size_t i = 3; i < prev_polled_keys_.size(); ++i) {
            prev_polled_keys_[i] = false;
            polled_key_fired_[i] = false;
            key_next_repeat_ms_[i] = 0u;
        }
    }
#else
    (void)now_ms;
#endif
}

void HoodwinkOverlay::poll_gamepad_locked(uint64_t now_ms)
{
#ifdef _WIN32
    if (!is_foreground_current_process()) {
        prev_pad_down_.fill(false);
        prev_pad_combo_ = false;
        return;
    }
    // Single-source controller guard: when hoodwink_phone.luau is actively polling GTA PAD::,
    // skip C++ SDL3/XInput polling to avoid double-steps.
    if (luau_heartbeat_ms_ > 0 && now_ms >= luau_heartbeat_ms_ && (now_ms - luau_heartbeat_ms_) < 1500u) {
        prev_pad_down_.fill(false);
        prev_pad_combo_ = false;
        return;
    }

    const RawGamepadState gp = sample_native_gamepad();
    if (!gp.any_connected)
        return;

    const bool combo = gp.lb && gp.rb && gp.up;
    if (combo && !prev_pad_combo_) {
        queue_nav_locked(UiNavAction::TogglePhone, true, now_ms);
    }
    prev_pad_combo_ = combo;
    if (combo)
        return;

    if (mode_ == OverlayMode::Hidden) {
        prev_pad_down_.fill(false);
        return;
    }

    const bool cur[12] = {
        gp.up, gp.down, gp.left, gp.right,
        gp.accept, gp.back, gp.alt, gp.extra,
        gp.lb, gp.rb, gp.page_up, gp.page_down
    };
    static constexpr UiNavAction kActs[12] = {
        UiNavAction::Up, UiNavAction::Down, UiNavAction::Left, UiNavAction::Right,
        UiNavAction::Accept, UiNavAction::Back, UiNavAction::Alt, UiNavAction::Extra,
        UiNavAction::TabLeft, UiNavAction::TabRight, UiNavAction::PageUp, UiNavAction::PageDown
    };
    static constexpr bool kRepeats[12] = {
        true, true, true, true,
        false, false, false, false,
        false, false, true, true
    };

    for (size_t i = 0; i < 12; ++i) {
        if (cur[i]) {
            if (!prev_pad_down_[i]) {
                prev_pad_down_[i] = true;
                pad_next_repeat_ms_[i] = now_ms + 340u;
                queue_nav_locked(kActs[i], true, now_ms);
            } else if (kRepeats[i] && now_ms >= pad_next_repeat_ms_[i]) {
                const uint64_t interval = (qty_repeat_streak_ >= 12) ? 55u
                                          : (qty_repeat_streak_ >= 5 ? 72u : 90u);
                pad_next_repeat_ms_[i] = now_ms + interval;
                queue_nav_locked(kActs[i], true, now_ms);
            }
        } else {
            prev_pad_down_[i] = false;
        }
    }
#else
    (void)now_ms;
#endif
}

void HoodwinkOverlay::handle_key_locked(uint32_t vk_code, uint64_t now_ms)
{
    if (vk_code == 0x75u) { // VK_F6
        if (now_ms > 0 && last_f6_ms_ > 0 && (now_ms - last_f6_ms_) < 180u)
            return;
        last_f6_ms_ = now_ms;
        if (mode_ != OverlayMode::Hidden) {
            mode_ = OverlayMode::Hidden;
            preview_symbol_.clear();
            opened_from_native_phone_ = false;
        } else {
            mode_ = OverlayMode::Phone;
            overlay_open_t_ = 0.0f;
            opened_from_native_phone_ = false;
            preview_symbol_.clear();
            focus_idx_ = 0;
        }
        push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.45f);
        return;
    }

    if (vk_code == 0x76u) { // VK_F7
        if (now_ms > 0 && last_f7_ms_ > 0 && (now_ms - last_f7_ms_) < 180u)
            return;
        last_f7_ms_ = now_ms;
        if (mode_ == OverlayMode::ExpandedF7) {
            mode_ = OverlayMode::Hidden;
            preview_symbol_.clear();
            opened_from_native_phone_ = false;
        } else {
            if (mode_ == OverlayMode::Hidden)
                overlay_open_t_ = 0.0f;
            mode_ = OverlayMode::ExpandedF7;
            opened_from_native_phone_ = false;
            preview_symbol_.clear();
            f7_focus_pane_ = 0;
            focus_idx_ = 0;
        }
        push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.45f);
        return;
    }

    if (vk_code == 0x77u) { // VK_F8: Toggle Hoodwink QA / Test Lab panel
        if (!debug_hotkeys_enabled_)
            return;
        if (now_ms > 0 && last_f8_ms_ > 0 && (now_ms - last_f8_ms_) < 180u)
            return;
        last_f8_ms_ = now_ms;
        test_lab_open_ = !test_lab_open_;
        if (test_lab_open_) {
            test_lab_focus_idx_ = std::clamp(test_lab_focus_idx_, 0, 13);
        }
        push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.35f);
        return;
    }

    if (mode_ == OverlayMode::Hidden) {
        if (!test_lab_open_)
            return;
        if (vk_code == 0x1Bu || vk_code == 0x08u) { // Escape / Backspace closes Test Lab
            if (now_ms > 0 && last_back_ms_ > 0 && (now_ms - last_back_ms_) < 140u)
                return;
            last_back_ms_ = now_ms;
            test_lab_open_ = false;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
        } else if (vk_code == 0x26u) { // Up
            test_lab_focus_idx_ = (test_lab_focus_idx_ + 13) % 14;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.2f);
        } else if (vk_code == 0x28u) { // Down
            test_lab_focus_idx_ = (test_lab_focus_idx_ + 1) % 14;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.2f);
        } else if (vk_code == 0x0Du || vk_code == 0x20u) { // Enter / Space triggers focused QA action
            queue_nav_locked(UiNavAction::Accept, false, now_ms);
        }
        return;
    }

    if (vk_code == 0x1Bu || vk_code == 0x08u) { // Escape / Backspace
        if (now_ms > 0 && last_back_ms_ > 0 && (now_ms - last_back_ms_) < 140u)
            return;
        last_back_ms_ = now_ms;
        queue_nav_locked(UiNavAction::Back, false, now_ms);
        return;
    }

    keyboard_focus_visible_ = true;
    gamepad_mode_ = false;

    if (vk_code == 0x09u || vk_code == 'E') {
        queue_nav_locked(UiNavAction::TabRight, false, now_ms);
    } else if (vk_code == 'Q') {
        queue_nav_locked(UiNavAction::TabLeft, false, now_ms);
    } else if (vk_code == 0x20u || vk_code == 'X') {
        queue_nav_locked(UiNavAction::Alt, false, now_ms);
    } else if (vk_code == 'Y') {
        queue_nav_locked(UiNavAction::Extra, false, now_ms);
    } else if (vk_code == 0x26u) {
        queue_nav_locked(UiNavAction::Up, false, now_ms);
    } else if (vk_code == 0x28u) {
        queue_nav_locked(UiNavAction::Down, false, now_ms);
    } else if (vk_code == 0x25u) {
        queue_nav_locked(UiNavAction::Left, false, now_ms);
    } else if (vk_code == 0x27u) {
        queue_nav_locked(UiNavAction::Right, false, now_ms);
    } else if (vk_code == 0x0Du) {
        queue_nav_locked(UiNavAction::Accept, false, now_ms);
    } else if (vk_code == 0x21u) {
        queue_nav_locked(UiNavAction::PageUp, false, now_ms);
    } else if (vk_code == 0x22u) {
        queue_nav_locked(UiNavAction::PageDown, false, now_ms);
    } else if (mode_ == OverlayMode::Phone) {
        if (vk_code == '1') {
            transition_phone_screen_locked(PhoneScreen::Home, -1);
            push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.35f);
        } else if (vk_code == '2') {
            transition_phone_screen_locked(PhoneScreen::Markets, 1);
            push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.35f);
        } else if (vk_code == '3') {
            transition_phone_screen_locked(PhoneScreen::Portfolio, 1);
            push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.35f);
        } else if (vk_code == '4') {
            transition_phone_screen_locked(PhoneScreen::Feed, 1);
            push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.35f);
        } else if (vk_code == '5') {
            options_back_screen_ = phone_screen_;
            transition_phone_screen_locked(PhoneScreen::OptionsChain, 1);
            push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.35f);
        }
    }
}

void HoodwinkOverlay::queue_nav_locked(UiNavAction action, bool from_gamepad, uint64_t now_ms)
{
    const size_t slot = static_cast<size_t>(action);
    if (slot == 0 || slot >= last_nav_ms_.size())
        return;

    // Launch settle guard: ignore stale Accept right after opening from native GTA phone.
    if (action == UiNavAction::Accept && now_ms > 0 && now_ms < open_settle_until_ms_)
        return;

    const uint64_t min_gap = (action == UiNavAction::Up || action == UiNavAction::Down ||
                              action == UiNavAction::Left || action == UiNavAction::Right)
                                 ? 42u
                                 : 140u;
    if (now_ms > 0 && last_nav_ms_[slot] > 0 && (now_ms - last_nav_ms_[slot]) < min_gap)
        return;
    last_nav_ms_[slot] = now_ms;
    last_ui_activity_ms_ = (now_ms > 0) ? now_ms : monotonic_ms();

    if (from_gamepad) {
        gamepad_mode_ = true;
        keyboard_focus_visible_ = true;
    }

    if (action == UiNavAction::TogglePhone) {
        if (mode_ != OverlayMode::Hidden) {
            mode_ = OverlayMode::Hidden;
            preview_symbol_.clear();
            opened_from_native_phone_ = false;
        } else {
            mode_ = OverlayMode::Phone;
            overlay_open_t_ = 0.0f;
            preview_symbol_.clear();
            focus_idx_ = 0;
        }
        push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.45f);
        return;
    }
    if (action == UiNavAction::ToggleF7) {
        if (mode_ == OverlayMode::ExpandedF7) {
            mode_ = OverlayMode::Hidden;
            preview_symbol_.clear();
            opened_from_native_phone_ = false;
        } else {
            if (mode_ == OverlayMode::Hidden)
                overlay_open_t_ = 0.0f;
            mode_ = OverlayMode::ExpandedF7;
            opened_from_native_phone_ = false;
            preview_symbol_.clear();
            f7_focus_pane_ = 0;
            focus_idx_ = 0;
        }
        push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.45f);
        return;
    }

    if (mode_ == OverlayMode::Hidden) {
        if (test_lab_open_ && action == UiNavAction::Accept && pending_nav_actions_.size() < 16)
            pending_nav_actions_.push_back(action);
        return;
    }

    if (action == UiNavAction::Back) {
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
        if (phone_settings_open_) {
            phone_settings_open_ = false;
        } else if (phone_fib_sheet_open_) {
            phone_fib_sheet_open_ = false;
        } else if (phone_targets_sheet_open_) {
            phone_targets_sheet_open_ = false;
        } else if (!preview_symbol_.empty()) {
            preview_symbol_.clear();
        } else if (mode_ == OverlayMode::ExpandedF7 &&
                   f7_tab_ == F7CenterTab::Targets &&
                   f7_focus_pane_ == 1) {
            f7_focus_pane_ = 0;
        } else if (mode_ == OverlayMode::Phone &&
                   phone_screen_ == PhoneScreen::Markets &&
                   phone_markets_places_mode_) {
            phone_markets_places_mode_ = false;
            focus_idx_ = 0;
        } else if (mode_ == OverlayMode::Phone && phone_screen_ == PhoneScreen::Onboarding) {
            if (onboard_step_ > 0) {
                --onboard_step_;
            } else {
                transition_phone_screen_locked(PhoneScreen::Home, -1);
            }
        } else if (mode_ == OverlayMode::Phone && phone_screen_ == PhoneScreen::PositionDetail) {
            const PhoneScreen dst = (phone_back_screen_ == PhoneScreen::Portfolio)
                                        ? PhoneScreen::Portfolio
                                        : PhoneScreen::Home;
            transition_phone_screen_locked(dst, -1);
        } else if (mode_ == OverlayMode::Phone &&
                   (phone_screen_ == PhoneScreen::ReviewOption ||
                    phone_screen_ == PhoneScreen::SharesTicket ||
                    phone_screen_ == PhoneScreen::OrderFilled)) {
            transition_phone_screen_locked(
                (phone_screen_ == PhoneScreen::ReviewOption)
                    ? PhoneScreen::OptionsChain
                    : PhoneScreen::TickerDetail,
                -1);
        } else if (mode_ == OverlayMode::Phone && phone_screen_ == PhoneScreen::OptionsChain) {
            const PhoneScreen dst = (options_back_screen_ == PhoneScreen::OptionsChain)
                                        ? PhoneScreen::TickerDetail
                                        : options_back_screen_;
            transition_phone_screen_locked(dst, -1);
        } else if (mode_ == OverlayMode::Phone && phone_screen_ == PhoneScreen::TickerDetail) {
            const PhoneScreen dst = (phone_back_screen_ == PhoneScreen::TickerDetail)
                                        ? PhoneScreen::Markets
                                        : phone_back_screen_;
            transition_phone_screen_locked(dst, -1);
        } else {
            mode_ = OverlayMode::Hidden;
            opened_from_native_phone_ = false;
        }
        return;
    }

    if (action == UiNavAction::Extra) {
        const OverlayMode next_mode =
            (mode_ == OverlayMode::ExpandedF7) ? OverlayMode::Phone : OverlayMode::ExpandedF7;
        mode_ = next_mode;
        if (next_mode == OverlayMode::ExpandedF7) {
            opened_from_native_phone_ = false;
            f7_focus_pane_ = 0;
        }
        preview_symbol_.clear();
        focus_idx_ = 0;
        push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.45f);
        return;
    }

    if (pending_nav_actions_.size() < 16)
        pending_nav_actions_.push_back(action);
}

void HoodwinkOverlay::on_key(uint32_t vk_code, bool down, uint32_t modifiers)
{
    (void)modifiers;
    static constexpr uint32_t kSyncKeys[23] = {
        0x75u, 0x76u, 0x77u, 0x1Bu, 0x08u, 0x09u, 0x0Du,
        0x26u, 0x28u, 0x25u, 0x27u, 0x21u, 0x22u,
        '1', '2', '3', '4', '5',
        'Q', 'E', 0x20u, 'X', 'Y'
    };
    if (!down) {
        std::lock_guard<std::mutex> lock(state_mutex_);
        for (size_t i = 0; i < 23; ++i) {
            if (kSyncKeys[i] == vk_code) {
                prev_polled_keys_[i] = false;
                polled_key_fired_[i] = false;
                key_next_repeat_ms_[i] = 0u;
                break;
            }
        }
        return;
    }
    std::lock_guard<std::mutex> lock(state_mutex_);
    const uint64_t now_ms = monotonic_ms();
    last_ui_activity_ms_ = now_ms;
    last_kb_nav_ms_ = now_ms;

    // Sync prev_polled_keys_ so poll_keyboard_hotkeys_locked() will not double-fire the same press,
    // and skip if polling already consumed this exact key-down before VISE's on_key callback arrived.
    for (size_t i = 0; i < 23; ++i) {
        if (kSyncKeys[i] == vk_code) {
            if (polled_key_fired_[i]) {
                polled_key_fired_[i] = false;
                return;
            }
            prev_polled_keys_[i] = true;
            key_next_repeat_ms_[i] = now_ms + 320u;
            break;
        }
    }

    if (vk_code == 0x75u)
        last_f6_ms_ = now_ms;
    else if (vk_code == 0x76u)
        last_f7_ms_ = now_ms;
    else if (vk_code == 0x77u)
        last_f8_ms_ = now_ms;
    else if (vk_code == 0x1Bu || vk_code == 0x08u)
        last_back_ms_ = now_ms;

    // Pass now_ms=0 so discrete VISE key-down events (and tests) are not dropped by polling debounce;
    // prev_polled_keys_ + last_*_ms_ above still prevent poll_keyboard_hotkeys_locked() double-fires.
    handle_key_locked(vk_code, 0u);
}

void HoodwinkOverlay::on_nav_action(UiNavAction action, bool from_gamepad)
{
    std::lock_guard<std::mutex> lock(state_mutex_);
    const uint64_t now_ms = monotonic_ms();
    // Deduplicate Luau PAD:: events that mirror keyboard keys already handled by on_key/poll_keyboard.
    if (from_gamepad && last_kb_nav_ms_ > 0 && now_ms >= last_kb_nav_ms_ && (now_ms - last_kb_nav_ms_) < 65u) {
        return;
    }
    last_ui_activity_ms_ = now_ms;
    queue_nav_locked(action, from_gamepad, from_gamepad ? now_ms : 0u);
}

// ============================================================================
// Snapshot-Aware Navigation Processing (Full Keyboard & Controller Flows)
// ============================================================================
std::vector<const UiTickerView*> HoodwinkOverlay::filtered_markets_ex(const UiSnapshot& snap,
                                                                      const std::string& sec_filter,
                                                                      int32_t sort_mode) const
{
    std::vector<const UiTickerView*> list;
    list.reserve(snap.tickers.size());
    for (const auto& t : snap.tickers) {
        if (sec_filter.empty()) {
            list.push_back(&t);
        } else if (sec_filter == "__WATCHLIST__") {
            if (t.watchlisted) list.push_back(&t);
        } else if (sec_filter == "__DISRUPTED__") {
            if (t.is_disrupted || t.rebound_opportunity || t.active_catalyst.phase != ShockPhase::None)
                list.push_back(&t);
        } else if (t.sector == sec_filter) {
            list.push_back(&t);
        }
    }
    if (sort_mode == 1) {
        std::stable_sort(list.begin(), list.end(), [](const UiTickerView* a, const UiTickerView* b) {
            return a->change_pct > b->change_pct;
        });
    } else if (sort_mode == 2) {
        std::stable_sort(list.begin(), list.end(), [](const UiTickerView* a, const UiTickerView* b) {
            return a->change_pct < b->change_pct;
        });
    } else if (sort_mode == 3) {
        std::stable_sort(list.begin(), list.end(), [](const UiTickerView* a, const UiTickerView* b) {
            return a->current_iv > b->current_iv;
        });
    } else if (sort_mode == 4) {
        std::stable_sort(list.begin(), list.end(), [](const UiTickerView* a, const UiTickerView* b) {
            return a->operational_health < b->operational_health;
        });
    }
    return list;
}

std::vector<const UiTickerView*> HoodwinkOverlay::filtered_markets(const UiSnapshot& snap) const
{
    return filtered_markets_ex(snap, sector_filter_, markets_sort_mode_);
}

bool HoodwinkOverlay::is_my_bet_symbol(const UiSnapshot& snap, std::string_view sym) const noexcept
{
    if (sym.empty())
        return false;
    auto has_direct = [&](std::string_view s) noexcept {
        for (const auto& sp : snap.share_positions) {
            if (sp.symbol == s && sp.quantity > 0)
                return true;
        }
        for (const auto& op : snap.option_positions) {
            if (op.symbol == s && op.contracts > 0)
                return true;
        }
        if (const UiTickerView* tv = find_ticker(snap, s); tv && tv->watchlisted)
            return true;
        return false;
    };
    if (has_direct(sym))
        return true;
    if (const UiTickerView* tv = find_ticker(snap, sym)) {
        for (const auto& esym : tv->parent_etfs) {
            if (has_direct(esym))
                return true;
        }
    }
    return false;
}

std::vector<const UiPoiView*> HoodwinkOverlay::pois_for_symbol(const UiSnapshot& snap, std::string_view sym) const
{
    std::vector<const UiPoiView*> out;
    if (sym.empty())
        return out;
    for (const auto& p : snap.pois) {
        if (p.ticker == sym)
            out.push_back(&p);
    }
    if (!out.empty())
        return out;

    const UiTickerView* t = find_ticker(snap, sym);
    if (t && t->is_etf && !t->etf_constituents.empty()) {
        for (const auto& p : snap.pois) {
            for (const auto& csym : t->etf_constituents) {
                if (p.ticker == csym) {
                    out.push_back(&p);
                    break;
                }
            }
        }
    }
    return out;
}

std::vector<const UiPoiView*> HoodwinkOverlay::filtered_places(const UiSnapshot& snap, int32_t filter_idx) const
{
    std::vector<const UiPoiView*> out;
    out.reserve(snap.pois.size());
    const int32_t f = std::clamp(filter_idx, 0, ui::kTargetFilterCount - 1);
    for (const auto& p : snap.pois) {
        if (f == 1) {
            if (!is_my_bet_symbol(snap, p.ticker))
                continue;
        } else if (f == 2) {
            const UiTickerView* tv = find_ticker(snap, p.ticker);
            if (!tv || !tv->is_multi_brand)
                continue;
        } else if (f >= 3) {
            if (!ui::poi_kind_matches_filter(p.kind, f))
                continue;
        }
        out.push_back(&p);
    }
    return out;
}

std::vector<const UiTickerView*> HoodwinkOverlay::filtered_target_companies(const UiSnapshot& snap, int32_t filter_idx) const
{
    const int32_t f = std::clamp(filter_idx, 0, ui::kTargetFilterCount - 1);
    struct Entry {
        const UiTickerView* ticker = nullptr;
        float nearest_m = 1e9f;
    };
    std::vector<Entry> rows;
    rows.reserve(snap.tickers.size());
    for (const auto& t : snap.tickers) {
        const auto sites = pois_for_symbol(snap, t.symbol);
        if (sites.empty())
            continue;
        if (f == 1 && !is_my_bet_symbol(snap, t.symbol))
            continue;
        if (f == 2 && !t.is_multi_brand && !t.is_etf)
            continue;
        if (f >= 3) {
            bool any_kind = false;
            for (const auto* p : sites) {
                if (ui::poi_kind_matches_filter(p->kind, f)) {
                    any_kind = true;
                    break;
                }
            }
            if (!any_kind)
                continue;
        }
        rows.push_back(Entry{&t, sites.front()->distance_m});
    }
    std::stable_sort(rows.begin(), rows.end(), [](const Entry& a, const Entry& b) {
        if (a.ticker->is_etf != b.ticker->is_etf)
            return !a.ticker->is_etf; // individual holdings first, ETFs grouped after unless filtered
        if (std::abs(a.nearest_m - b.nearest_m) > 1.0f)
            return a.nearest_m < b.nearest_m;
        return a.ticker->symbol < b.ticker->symbol;
    });
    std::vector<const UiTickerView*> out;
    out.reserve(rows.size());
    for (const auto& r : rows)
        out.push_back(r.ticker);
    return out;
}

void HoodwinkOverlay::route_to_poi_locked(HoodwinkEngine& engine, const UiPoiView& poi)
{
    engine.enqueue_command(CmdSetTargetWaypoint{poi.ticker, poi.id});
    active_routed_poi_id_ = poi.id;
    toast_text_ = "GPS: " + poi.label + " ($" + poi.ticker + ")";
    toast_is_error_ = false;
    toast_total_sec_ = 2.8f;
    toast_remaining_sec_ = 2.8f;
    push_feedback_cue_locked(UiFeedbackCueKind::FillSuccess, 0.5f);
}

void HoodwinkOverlay::open_f7_targets_for_symbol_locked(std::string_view sym)
{
    if (!sym.empty()) {
        selected_symbol_ = std::string(sym);
        selected_strike_idx_ = -1;
        selected_strike_price_ = 0.0;
    }
    f7_tab_ = F7CenterTab::Targets;
    f7_focus_pane_ = 1;
    f7_targets_site_focus_idx_ = 0;
    f7_targets_site_scroll_ = 0;
    f7_targets_site_scroll_px_ = 0.0f;
    push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.4f);
}

std::vector<const FeedPost*> HoodwinkOverlay::filtered_feed(const UiSnapshot& snap, int32_t cat_filter) const
{
    const auto raw_ordered = ui::order_feed_for_display(snap.feed);
    std::vector<const FeedPost*> ordered;
    ordered.reserve(raw_ordered.size());
    for (const auto* fp : raw_ordered) {
        if (cat_filter == 0 ||
            (cat_filter == 1 && (fp->category == FeedCategory::Breaking || fp->category == FeedCategory::RivalMove || fp->category == FeedCategory::SupplyChain)) ||
            (cat_filter == 2 && fp->category == FeedCategory::FibWatch) ||
            (cat_filter == 3 && fp->category == FeedCategory::UnusualFlow) ||
            (cat_filter == 4 && fp->category == FeedCategory::Recovery)) {
            ordered.push_back(fp);
        }
    }
    return ordered;
}

void HoodwinkOverlay::process_nav_actions_locked(const UiSnapshot& snap, HoodwinkEngine& engine)
{
    if (pending_nav_actions_.empty())
        return;
    std::vector<UiNavAction> actions = std::move(pending_nav_actions_);
    pending_nav_actions_.clear();

    for (UiNavAction act : actions) {
        if (mode_ == OverlayMode::Phone)
            apply_nav_phone_locked(act, snap, engine);
        else if (mode_ == OverlayMode::ExpandedF7)
            apply_nav_f7_locked(act, snap, engine);
        else if (test_lab_open_ && act == UiNavAction::Accept)
            execute_test_action_locked(test_lab_focus_idx_, &snap, engine);
    }
}

int32_t HoodwinkOverlay::compute_home_visible_watchlist_count(const UiSnapshot& snap) const
{
    float cur_y = 344.0f;
    const bool has_banner = (snap.nearby_poi.valid && !snap.nearby_poi.symbol.empty()) || !snap.onboarding_completed;
    if (has_banner)
        cur_y += 42.0f;
    cur_y += 68.0f; // Buying power card
    cur_y += 26.0f; // Positions section header

    int shown_pos = 0;
    for (size_t i = 0; i < snap.option_positions.size(); ++i) {
        if (shown_pos >= 2 || cur_y + 52.0f > 740.0f) break;
        cur_y += 53.0f;
        ++shown_pos;
    }
    for (size_t i = 0; i < snap.share_positions.size(); ++i) {
        if (shown_pos >= 2 || cur_y + 52.0f > 740.0f) break;
        cur_y += 53.0f;
        ++shown_pos;
    }
    if (shown_pos == 0)
        cur_y += 50.0f;

    cur_y += 8.0f + 30.0f; // Divider + Watchlist header

    int32_t wl_total = 0;
    for (const auto& t : snap.tickers) {
        if (t.watchlisted) ++wl_total;
    }
    if (wl_total == 0)
        wl_total = static_cast<int32_t>(std::min<size_t>(4, snap.tickers.size()));

    int32_t vis = 0;
    for (int32_t i = 0; i < wl_total; ++i) {
        if (cur_y + 50.0f > 744.0f) break;
        cur_y += 52.0f;
        ++vis;
    }
    return vis;
}

void HoodwinkOverlay::apply_nav_phone_locked(UiNavAction act, const UiSnapshot& snap, HoodwinkEngine& engine)
{
    // Intercept navigation when Hoodwink Settings sheet or FIB Compliance sheet is open!
    if (phone_settings_open_) {
        constexpr int32_t kSettingsItems = 11; // 0..6 toggles, 7 SMS, 8 Replay, 9 Reload, 10 Done
        settings_focus_idx_ = std::clamp(settings_focus_idx_, 0, kSettingsItems - 1);
        if (act == UiNavAction::Up) {
            settings_focus_idx_ = (settings_focus_idx_ + kSettingsItems - 1) % kSettingsItems;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.25f);
        } else if (act == UiNavAction::Down) {
            settings_focus_idx_ = (settings_focus_idx_ + 1) % kSettingsItems;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.25f);
        } else if ((act == UiNavAction::Left || act == UiNavAction::Right) &&
                   (settings_focus_idx_ == 8 || settings_focus_idx_ == 9)) {
            settings_focus_idx_ = (settings_focus_idx_ == 8) ? 9 : 8;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.25f);
        } else if (act == UiNavAction::Accept || act == UiNavAction::Left || act == UiNavAction::Right) {
            switch (settings_focus_idx_) {
            case 0: engine.enqueue_command(CmdSetNotificationFlag{"in_hand_3d_phone_enabled", !snap.in_hand_3d_phone_enabled}); break;
            case 1:
                live_hud_enabled_ = !snap.live_hud_widget_enabled;
                engine.enqueue_command(CmdSetNotificationFlag{"live_hud_widget_enabled", !snap.live_hud_widget_enabled});
                break;
            case 2: engine.enqueue_command(CmdSetNotificationFlag{"native_phone_hud_enabled", !snap.native_phone_hud_enabled}); break;
            case 3: engine.enqueue_command(CmdSetNotificationFlag{"fib_sms_and_calls_enabled", !snap.fib_sms_and_calls_enabled}); break;
            case 4: engine.enqueue_command(CmdSetFibWantedEnabled{!snap.fib_wanted_enabled}); break;
            case 5: engine.enqueue_command(CmdSetNotificationFlag{"mirror_to_vise_social", !snap.mirror_to_vise_social}); break;
            case 6: engine.enqueue_command(CmdSetNotificationFlag{"play_phone_sound", !snap.play_phone_sound}); break;
            case 7: {
                const int32_t next_min = next_sms_digest_interval(snap.sms_digest_interval_minutes);
                engine.enqueue_command(CmdSetSmsDigestInterval{next_min});
                toast_text_ = fmt_sms_toast_label(next_min);
                toast_is_error_ = false;
                toast_total_sec_ = 2.4f;
                toast_remaining_sec_ = 2.4f;
                break;
            }
            case 8:
                if (act == UiNavAction::Accept) {
                    phone_settings_open_ = false;
                    onboard_step_ = 0;
                    engine.enqueue_command(CmdResetOnboarding{});
                    transition_phone_screen_locked(PhoneScreen::Onboarding, 1);
                }
                break;
            case 9:
                if (act == UiNavAction::Accept) {
                    engine.enqueue_command(CmdReloadConfig{});
                    toast_text_ = "Reloaded Hoodwink config files";
                    toast_is_error_ = false;
                    toast_total_sec_ = 2.4f;
                    toast_remaining_sec_ = 2.4f;
                }
                break;
            case 10:
                if (act == UiNavAction::Accept) phone_settings_open_ = false;
                break;
            default: break;
            }
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
        }
        return;
    }

    if (phone_fib_sheet_open_) {
        constexpr int32_t kFibItems = 4; // 0=Cool, 1=Counsel, 2=F7, 3=Done
        fib_sheet_focus_idx_ = std::clamp(fib_sheet_focus_idx_, 0, kFibItems - 1);
        if (act == UiNavAction::Up) {
            fib_sheet_focus_idx_ = (fib_sheet_focus_idx_ + kFibItems - 1) % kFibItems;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.25f);
        } else if (act == UiNavAction::Down) {
            fib_sheet_focus_idx_ = (fib_sheet_focus_idx_ + 1) % kFibItems;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.25f);
        } else if (act == UiNavAction::Accept) {
            if (fib_sheet_focus_idx_ == 0 && snap.fib_cooling_remaining_min <= 1.0) {
                engine.enqueue_command(CmdStartFibCoolingOff{});
                toast_text_ = "2H Cooling-Off logged (-12% Heat, 2x decay)";
                toast_is_error_ = false;
                toast_total_sec_ = 2.8f;
                toast_remaining_sec_ = 2.8f;
                push_feedback_cue_locked(UiFeedbackCueKind::FillSuccess, 0.45f);
            } else if (fib_sheet_focus_idx_ == 1) {
                const double fee = std::round(std::clamp(snap.cash_available * 0.05, 1500.0, 15000.0));
                if (snap.fib_heat >= 1.0 && snap.cash_available >= fee) {
                    engine.enqueue_command(CmdRetainFibCounsel{});
                    toast_text_ = "Compliance counsel retained (-30% FIB Heat)";
                    toast_is_error_ = false;
                    toast_total_sec_ = 2.8f;
                    toast_remaining_sec_ = 2.8f;
                    push_feedback_cue_locked(UiFeedbackCueKind::FillSuccess, 0.55f);
                } else {
                    push_feedback_cue_locked(UiFeedbackCueKind::OrderRejected, 0.4f);
                }
            } else if (fib_sheet_focus_idx_ == 2) {
                phone_fib_sheet_open_ = false;
                mode_ = OverlayMode::ExpandedF7;
                opened_from_native_phone_ = false;
                f7_focus_pane_ = 0;
                push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.45f);
            } else if (fib_sheet_focus_idx_ == 3) {
                phone_fib_sheet_open_ = false;
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
            }
        }
        return;
    }

    if (phone_targets_sheet_open_) {
        const auto sites = pois_for_symbol(snap, selected_symbol_);
        const int32_t n = static_cast<int32_t>(sites.size());
        constexpr int32_t kVis = 6;
        const int32_t max_sc = std::max<int32_t>(0, n - kVis);
        if (n <= 0) {
            if (act == UiNavAction::Accept) {
                phone_targets_sheet_open_ = false;
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
            }
            return;
        }
        targets_sheet_focus_idx_ = std::clamp(targets_sheet_focus_idx_, 0, n - 1);
        if (act == UiNavAction::Up) {
            targets_sheet_focus_idx_ = std::max(0, targets_sheet_focus_idx_ - 1);
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.22f);
        } else if (act == UiNavAction::Down) {
            targets_sheet_focus_idx_ = std::min(n - 1, targets_sheet_focus_idx_ + 1);
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.22f);
        } else if (act == UiNavAction::PageUp) {
            targets_sheet_focus_idx_ = std::max(0, targets_sheet_focus_idx_ - 4);
        } else if (act == UiNavAction::PageDown) {
            targets_sheet_focus_idx_ = std::min(n - 1, targets_sheet_focus_idx_ + 4);
        } else if (act == UiNavAction::Accept) {
            route_to_poi_locked(engine, *sites[static_cast<size_t>(targets_sheet_focus_idx_)]);
            phone_targets_sheet_open_ = false;
            return;
        } else if (act == UiNavAction::Alt) {
            const UiPoiView* p = sites[static_cast<size_t>(targets_sheet_focus_idx_)];
            if (p->ticker != selected_symbol_) {
                selected_symbol_ = p->ticker;
                selected_strike_idx_ = -1;
                selected_strike_price_ = 0.0;
                phone_targets_sheet_open_ = false;
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
                return;
            }
        }
        if (targets_sheet_focus_idx_ < targets_sheet_scroll_)
            targets_sheet_scroll_ = targets_sheet_focus_idx_;
        else if (targets_sheet_focus_idx_ >= targets_sheet_scroll_ + kVis)
            targets_sheet_scroll_ = targets_sheet_focus_idx_ - kVis + 1;
        targets_sheet_scroll_ = std::clamp(targets_sheet_scroll_, 0, max_sc);
        return;
    }

    static constexpr PhoneScreen kMainTabs[4] = {
        PhoneScreen::Home, PhoneScreen::Markets, PhoneScreen::Portfolio, PhoneScreen::Feed
    };
    auto tab_index = [&]() -> int {
        if (phone_screen_ == PhoneScreen::Home) return 0;
        if (phone_screen_ == PhoneScreen::Markets || phone_screen_ == PhoneScreen::TickerDetail ||
            phone_screen_ == PhoneScreen::SharesTicket || phone_screen_ == PhoneScreen::OptionsChain ||
            phone_screen_ == PhoneScreen::ReviewOption || phone_screen_ == PhoneScreen::OrderFilled) return 1;
        if (phone_screen_ == PhoneScreen::Portfolio || phone_screen_ == PhoneScreen::PositionDetail) return 2;
        return 3;
    };

    // LB / RB switches top-level bottom tabs cleanly from every screen except Onboarding (zero traps!).
    if (phone_screen_ != PhoneScreen::Onboarding &&
        (act == UiNavAction::TabLeft || act == UiNavAction::TabRight)) {
        const int cur = tab_index();
        const int dir = (act == UiNavAction::TabRight) ? 1 : -1;
        const int next = (cur + (dir > 0 ? 1 : 3)) % 4;
        transition_phone_screen_locked(kMainTabs[next], dir);
        push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.35f);
        return;
    }

    switch (phone_screen_) {
    case PhoneScreen::Home: {
        enum class HomeKind : uint8_t { BannerNearby, BannerTour, BuyingPower, OptionPos, SharePos, Watchlist };
        struct HomeItem {
            HomeKind kind = HomeKind::BuyingPower;
            uint64_t opt_id = 0;
            std::string sym;
        };
        std::vector<HomeItem> items;
        const bool has_nearby_facility =
            snap.nearby_poi.valid && !snap.nearby_poi.is_district_fallback && !snap.nearby_poi.symbol.empty();
        const bool has_district_banner =
            snap.nearby_poi.valid && snap.nearby_poi.is_district_fallback && !snap.nearby_poi.symbol.empty();
        if (has_nearby_facility) {
            items.push_back(HomeItem{HomeKind::BannerNearby, 0, snap.nearby_poi.symbol});
        } else if (!snap.onboarding_completed) {
            items.push_back(HomeItem{HomeKind::BannerTour, 0, {}});
        } else if (has_district_banner) {
            items.push_back(HomeItem{HomeKind::BannerNearby, 0, snap.nearby_poi.symbol});
        }
        items.push_back(HomeItem{HomeKind::BuyingPower, 0, {}});

        int shown = 0;
        for (const auto& op : snap.option_positions) {
            if (shown++ < 2) items.push_back(HomeItem{HomeKind::OptionPos, op.id, op.symbol});
        }
        for (const auto& sp : snap.share_positions) {
            if (shown++ < 2) items.push_back(HomeItem{HomeKind::SharePos, 0, sp.symbol});
        }
        std::vector<const UiTickerView*> wl;
        for (const auto& t : snap.tickers)
            if (t.watchlisted) wl.push_back(&t);
        if (wl.empty()) {
            for (size_t i = 0; i < std::min<size_t>(4, snap.tickers.size()); ++i)
                wl.push_back(&snap.tickers[i]);
        }
        const int32_t vis_wl = compute_home_visible_watchlist_count(snap);
        for (int32_t i = 0; i < std::min<int32_t>(vis_wl, static_cast<int32_t>(wl.size())); ++i)
            items.push_back(HomeItem{HomeKind::Watchlist, 0, wl[static_cast<size_t>(i)]->symbol});

        const int32_t total = static_cast<int32_t>(items.size());
        if (total <= 0) break;
        focus_idx_ = std::clamp(focus_idx_, 0, total - 1);
        if (act == UiNavAction::Up)
            focus_idx_ = (focus_idx_ - 1 + total) % total;
        else if (act == UiNavAction::Down)
            focus_idx_ = (focus_idx_ + 1) % total;
        else if (act == UiNavAction::Left)
            timeframe_idx_ = std::max(0, timeframe_idx_ - 1);
        else if (act == UiNavAction::Right)
            timeframe_idx_ = std::min(4, timeframe_idx_ + 1);
        else if (act == UiNavAction::Alt) {
            portfolio_subtab_ = (!snap.option_positions.empty() || !snap.share_positions.empty() || snap.trade_history.empty()) ? 0 : 1;
            transition_phone_screen_locked(PhoneScreen::Portfolio, 1);
            push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.35f);
        } else if (act == UiNavAction::Accept) {
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
            const auto& it = items[static_cast<size_t>(focus_idx_)];
            if (it.kind == HomeKind::BannerNearby) {
                selected_symbol_ = it.sym;
                selected_strike_idx_ = -1;
                selected_strike_price_ = 0.0;
                phone_back_screen_ = PhoneScreen::Home;
                transition_phone_screen_locked(PhoneScreen::TickerDetail, 1);
            } else if (it.kind == HomeKind::BannerTour) {
                onboard_step_ = 0;
                onboard_sim_phase_ = 0;
                onboard_quiz_ans_ = -1;
                onboard_card_flipped_ = false;
                onboard_card_flip_t_ = 0.0f;
                transition_phone_screen_locked(PhoneScreen::Onboarding, 1);
            } else if (it.kind == HomeKind::BuyingPower) {
                portfolio_subtab_ = 0;
                transition_phone_screen_locked(PhoneScreen::Portfolio, 1);
            } else if (it.kind == HomeKind::OptionPos || it.kind == HomeKind::SharePos) {
                selected_symbol_ = it.sym;
                selected_strike_idx_ = -1;
                selected_strike_price_ = 0.0;
                selected_position_id_ = it.opt_id;
                selected_position_symbol_ = it.sym;
                selected_position_is_share_ = (it.kind == HomeKind::SharePos);
                phone_back_screen_ = PhoneScreen::Home;
                transition_phone_screen_locked(PhoneScreen::PositionDetail, 1);
            } else {
                selected_symbol_ = it.sym;
                selected_strike_idx_ = -1;
                selected_strike_price_ = 0.0;
                phone_back_screen_ = PhoneScreen::Home;
                transition_phone_screen_locked(PhoneScreen::TickerDetail, 1);
            }
        }
        break;
    }

    case PhoneScreen::Portfolio: {
        if (act == UiNavAction::Left || act == UiNavAction::Right) {
            const int32_t next_sub = (act == UiNavAction::Right) ? 1 : 0;
            if (next_sub != portfolio_subtab_) {
                portfolio_subtab_ = next_sub;
                focus_idx_ = 0;
                push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.35f);
            }
            break;
        }
        if (act == UiNavAction::Alt) {
            options_back_screen_ = PhoneScreen::Portfolio;
            transition_phone_screen_locked(PhoneScreen::OptionsChain, 1);
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
            break;
        }

        if (portfolio_subtab_ == 0) {
            const int32_t n_opt = static_cast<int32_t>(snap.option_positions.size());
            const int32_t n_sh = static_cast<int32_t>(snap.share_positions.size());
            const int32_t n_ord = static_cast<int32_t>(snap.pending_orders.size());
            const int32_t n = n_opt + n_sh + n_ord;
            if (n <= 0) {
                if (act == UiNavAction::Accept) {
                    transition_phone_screen_locked(PhoneScreen::Markets, -1);
                    push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
                }
                break;
            }
            constexpr int32_t kVis = 4;
            const int32_t max_sc = std::max<int32_t>(0, n - kVis);
            focus_idx_ = std::clamp(focus_idx_, 0, n - 1);
            if (act == UiNavAction::Up)
                focus_idx_ = std::max(0, focus_idx_ - 1);
            else if (act == UiNavAction::Down)
                focus_idx_ = std::min(n - 1, focus_idx_ + 1);
            else if (act == UiNavAction::PageUp)
                focus_idx_ = std::max(0, focus_idx_ - 3);
            else if (act == UiNavAction::PageDown)
                focus_idx_ = std::min(n - 1, focus_idx_ + 3);
            else if (act == UiNavAction::Accept) {
                if (focus_idx_ >= n_opt + n_sh) {
                    const auto& po = snap.pending_orders[static_cast<size_t>(focus_idx_ - n_opt - n_sh)];
                    engine.enqueue_command(CmdCancelPendingOrder{po.id});
                    toast_text_ = "Cancelled resting order on $" + po.symbol;
                    toast_is_error_ = false;
                    toast_total_sec_ = 2.4f;
                    toast_remaining_sec_ = 2.4f;
                    push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
                    break;
                }
                if (focus_idx_ < n_opt) {
                    const auto& op = snap.option_positions[static_cast<size_t>(focus_idx_)];
                    selected_symbol_ = op.symbol;
                    selected_position_id_ = op.id;
                    selected_position_symbol_ = op.symbol;
                    selected_position_is_share_ = false;
                } else {
                    const auto& sp = snap.share_positions[static_cast<size_t>(focus_idx_ - n_opt)];
                    selected_symbol_ = sp.symbol;
                    selected_position_id_ = 0;
                    selected_position_symbol_ = sp.symbol;
                    selected_position_is_share_ = true;
                }
                phone_back_screen_ = PhoneScreen::Portfolio;
                transition_phone_screen_locked(PhoneScreen::PositionDetail, 1);
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
                break;
            }
            if (focus_idx_ < portfolio_scroll_)
                portfolio_scroll_ = focus_idx_;
            else if (focus_idx_ >= portfolio_scroll_ + kVis)
                portfolio_scroll_ = focus_idx_ - kVis + 1;
            portfolio_scroll_ = std::clamp(portfolio_scroll_, 0, max_sc);
        } else {
            const int32_t n = static_cast<int32_t>(snap.trade_history.size());
            if (n <= 0) break;
            constexpr int32_t kVis = 5;
            const int32_t max_sc = std::max<int32_t>(0, n - kVis);
            focus_idx_ = std::clamp(focus_idx_, 0, n - 1);
            if (act == UiNavAction::Up)
                focus_idx_ = std::max(0, focus_idx_ - 1);
            else if (act == UiNavAction::Down)
                focus_idx_ = std::min(n - 1, focus_idx_ + 1);
            else if (act == UiNavAction::PageUp)
                focus_idx_ = std::max(0, focus_idx_ - 4);
            else if (act == UiNavAction::PageDown)
                focus_idx_ = std::min(n - 1, focus_idx_ + 4);
            else if (act == UiNavAction::Accept) {
                // trade_history is already stored newest-first (push_front).
                const auto& rec = snap.trade_history[static_cast<size_t>(focus_idx_)];
                if (!rec.symbol.empty()) {
                    selected_symbol_ = rec.symbol;
                    selected_strike_idx_ = -1;
                    selected_strike_price_ = 0.0;
                    phone_back_screen_ = PhoneScreen::Portfolio;
                    transition_phone_screen_locked(PhoneScreen::TickerDetail, 1);
                    push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
                }
                break;
            }
            if (focus_idx_ < history_scroll_)
                history_scroll_ = focus_idx_;
            else if (focus_idx_ >= history_scroll_ + kVis)
                history_scroll_ = focus_idx_ - kVis + 1;
            history_scroll_ = std::clamp(history_scroll_, 0, max_sc);
        }
        break;
    }

    case PhoneScreen::Markets: {
        // Header focus (-1): lets D-Pad/Arrow users reach the Stocks | Places switch by pressing Up from row 0!
        if (focus_idx_ == -1) {
            if (act == UiNavAction::Down) {
                focus_idx_ = 0;
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.25f);
            } else if (act == UiNavAction::Left && phone_markets_places_mode_) {
                phone_markets_places_mode_ = false;
                markets_scroll_ = 0;
                markets_scroll_px_ = 0.0f;
                push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.35f);
            } else if (act == UiNavAction::Right && !phone_markets_places_mode_) {
                phone_markets_places_mode_ = true;
                phone_places_scroll_ = 0;
                phone_places_scroll_px_ = 0.0f;
                push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.35f);
            } else if (act == UiNavAction::Accept || act == UiNavAction::Alt) {
                phone_markets_places_mode_ = !phone_markets_places_mode_;
                if (phone_markets_places_mode_) {
                    phone_places_scroll_ = 0;
                    phone_places_scroll_px_ = 0.0f;
                } else {
                    markets_scroll_ = 0;
                    markets_scroll_px_ = 0.0f;
                }
                focus_idx_ = 0;
                push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.35f);
            }
            break;
        }

        if (phone_markets_places_mode_) {
            if (act == UiNavAction::Left || act == UiNavAction::Right) {
                phone_places_filter_idx_ =
                    (phone_places_filter_idx_ + (act == UiNavAction::Right ? 1 : (ui::kTargetFilterCount - 1))) %
                    ui::kTargetFilterCount;
                phone_places_scroll_ = 0;
                phone_places_scroll_px_ = 0.0f;
                focus_idx_ = 0;
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
                break;
            }
            const auto places = filtered_places(snap, phone_places_filter_idx_);
            const int32_t n = static_cast<int32_t>(places.size());
            constexpr int32_t kVis = 9;
            const int32_t max_sc = std::max<int32_t>(0, n - kVis);
            if (act == UiNavAction::Up && (n <= 0 || focus_idx_ <= 0)) {
                focus_idx_ = -1;
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.25f);
                break;
            }
            if (n <= 0)
                break;
            focus_idx_ = std::clamp(focus_idx_, 0, n - 1);
            if (act == UiNavAction::Up) {
                focus_idx_ = std::max(0, focus_idx_ - 1);
            } else if (act == UiNavAction::Down) {
                focus_idx_ = std::min(n - 1, focus_idx_ + 1);
            } else if (act == UiNavAction::PageUp) {
                focus_idx_ = std::max(0, focus_idx_ - 5);
            } else if (act == UiNavAction::PageDown) {
                focus_idx_ = std::min(n - 1, focus_idx_ + 5);
            } else if (act == UiNavAction::Accept) {
                route_to_poi_locked(engine, *places[static_cast<size_t>(focus_idx_)]);
                break;
            } else if (act == UiNavAction::Alt) {
                selected_symbol_ = places[static_cast<size_t>(focus_idx_)]->ticker;
                selected_strike_idx_ = -1;
                selected_strike_price_ = 0.0;
                phone_back_screen_ = PhoneScreen::Markets;
                transition_phone_screen_locked(PhoneScreen::TickerDetail, 1);
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
                break;
            }
            if (focus_idx_ < phone_places_scroll_)
                phone_places_scroll_ = focus_idx_;
            else if (focus_idx_ >= phone_places_scroll_ + kVis)
                phone_places_scroll_ = focus_idx_ - kVis + 1;
            phone_places_scroll_ = std::clamp(phone_places_scroll_, 0, max_sc);
            break;
        }

        if (act == UiNavAction::Alt) {
            phone_markets_places_mode_ = true;
            phone_places_scroll_ = 0;
            phone_places_scroll_px_ = 0.0f;
            focus_idx_ = 0;
            push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.35f);
            break;
        }

        const auto list = filtered_markets(snap);
        const int32_t n = static_cast<int32_t>(list.size());
        constexpr int32_t kVis = 8;
        const int32_t max_sc = std::max<int32_t>(0, n - kVis);
        if (act == UiNavAction::Left || act == UiNavAction::Right) {
            // Build full dynamic filter ring: quick chips (All, Watchlist, Disrupted, Crypto, ETFs)
            // followed by every remaining catalog sector so gamepad Left/Right reaches everything
            // and auto-scrolls the top sector carousel in sync!
            std::vector<std::string> ring = {"", "__WATCHLIST__", "__DISRUPTED__", "Crypto", "ETFs"};
            std::vector<std::string> ordered_secs = {"Crypto", "ETFs"};
            for (const auto& sec : snap.sectors) {
                if (sec != "Crypto" && sec != "ETFs") {
                    ring.push_back(sec);
                    ordered_secs.push_back(sec);
                }
            }
            const int32_t rlen = static_cast<int32_t>(ring.size());
            int32_t fi = 0;
            for (int32_t i = 0; i < rlen; ++i) {
                if (sector_filter_ == ring[static_cast<size_t>(i)]) {
                    fi = i;
                    break;
                }
            }
            fi = (fi + (act == UiNavAction::Right ? 1 : (rlen - 1))) % rlen;
            sector_filter_ = ring[static_cast<size_t>(fi)];

            // Keep the active sector card visible inside the top 3-card carousel!
            const int32_t n_sec = static_cast<int32_t>(ordered_secs.size());
            for (int32_t si = 0; si < n_sec; ++si) {
                if (ordered_secs[static_cast<size_t>(si)] == sector_filter_) {
                    // Check if si is already one of the 3 visible slots
                    bool vis = false;
                    for (int k = 0; k < 3 && k < n_sec; ++k) {
                        if ((sector_chip_offset_ + k) % n_sec == si) {
                            vis = true;
                            break;
                        }
                    }
                    if (!vis) {
                        sector_chip_offset_ = (act == UiNavAction::Right)
                            ? ((si - 2 + n_sec) % n_sec)
                            : si;
                    }
                    break;
                }
            }

            markets_scroll_ = 0;
            markets_scroll_px_ = 0.0f;
            focus_idx_ = 0;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
            break;
        }
        if (act == UiNavAction::Up && (n <= 0 || focus_idx_ <= 0)) {
            focus_idx_ = -1;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.25f);
            break;
        }
        if (n <= 0)
            break;
        focus_idx_ = std::clamp(focus_idx_, 0, n - 1);
        if (act == UiNavAction::Up) {
            focus_idx_ = std::max(0, focus_idx_ - 1);
        } else if (act == UiNavAction::Down) {
            focus_idx_ = std::min(n - 1, focus_idx_ + 1);
        } else if (act == UiNavAction::PageUp) {
            focus_idx_ = std::max(0, focus_idx_ - 5);
        } else if (act == UiNavAction::PageDown) {
            focus_idx_ = std::min(n - 1, focus_idx_ + 5);
        } else if (act == UiNavAction::Accept) {
            selected_symbol_ = list[static_cast<size_t>(focus_idx_)]->symbol;
            selected_strike_idx_ = -1;
            selected_strike_price_ = 0.0;
            phone_back_screen_ = PhoneScreen::Markets;
            transition_phone_screen_locked(PhoneScreen::TickerDetail, 1);
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
            break;
        }
        if (focus_idx_ < markets_scroll_)
            markets_scroll_ = focus_idx_;
        else if (focus_idx_ >= markets_scroll_ + kVis)
            markets_scroll_ = focus_idx_ - kVis + 1;
        markets_scroll_ = std::clamp(markets_scroll_, 0, max_sc);
        break;
    }

    case PhoneScreen::TickerDetail: {
        const UiTickerView* t = find_ticker(snap, selected_symbol_);
        if (!t) break;
        const bool has_rival = !t->rivals.empty();
        // Focus indices: 0 = Trade options (default), 1 = Buy shares, 2 = Rival (if any), 3 = GPS, 4 = Star
        auto valid_idx = [&](int32_t idx) -> int32_t {
            if (!has_rival && idx == 2) return 3;
            return std::clamp(idx, 0, 4);
        };
        focus_idx_ = valid_idx(focus_idx_);

        if (act == UiNavAction::Up) {
            if (focus_idx_ == 0 || focus_idx_ == 1)      focus_idx_ = has_rival ? 2 : 3;
            else if (focus_idx_ == 2)                    focus_idx_ = 3;
            else if (focus_idx_ == 3)                    focus_idx_ = 4;
            else                                         focus_idx_ = 0;
        } else if (act == UiNavAction::Down) {
            if (focus_idx_ == 4)                         focus_idx_ = 3;
            else if (focus_idx_ == 3)                    focus_idx_ = has_rival ? 2 : 0;
            else if (focus_idx_ == 2)                    focus_idx_ = 0;
            else if (focus_idx_ == 0)                    focus_idx_ = 1;
            else                                         focus_idx_ = 0;
        } else if (act == UiNavAction::Left || act == UiNavAction::PageUp) {
            timeframe_idx_ = std::max(0, timeframe_idx_ - 1);
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.25f);
        } else if (act == UiNavAction::Right || act == UiNavAction::PageDown) {
            timeframe_idx_ = std::min(4, timeframe_idx_ + 1);
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.25f);
        } else if (act == UiNavAction::Alt) {
            if (!pois_for_symbol(snap, t->symbol).empty()) {
                phone_targets_sheet_open_ = true;
                targets_sheet_focus_idx_ = 0;
                targets_sheet_scroll_ = 0;
                targets_sheet_scroll_px_ = 0.0f;
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
            } else if (t->has_poi) {
                engine.enqueue_command(CmdSetTargetWaypoint{t->symbol});
                toast_text_ = "GPS routed to nearest $" + t->symbol + " target";
                toast_is_error_ = false;
                toast_total_sec_ = 2.8f;
                toast_remaining_sec_ = 2.8f;
                push_feedback_cue_locked(UiFeedbackCueKind::FillSuccess, 0.5f);
            } else {
                chart_candle_mode_ = !chart_candle_mode_;
                toast_text_ = chart_candle_mode_ ? "Switched to OHLC candles" : "Switched to Line chart";
                toast_is_error_ = false;
                toast_total_sec_ = 2.0f;
                toast_remaining_sec_ = 2.0f;
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
            }
        } else if (act == UiNavAction::Accept) {
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
            if (focus_idx_ == 0) {
                options_back_screen_ = PhoneScreen::TickerDetail;
                transition_phone_screen_locked(PhoneScreen::OptionsChain, 1);
            } else if (focus_idx_ == 1) {
                shares_sell_mode_ = false;
                transition_phone_screen_locked(PhoneScreen::SharesTicket, 1);
                focus_idx_ = 2;
            } else if (focus_idx_ == 2 && has_rival) {
                selected_symbol_ = t->rivals.front().symbol;
                selected_strike_idx_ = -1;
                selected_strike_price_ = 0.0;
                focus_idx_ = 0;
            } else if (focus_idx_ == 3) {
                if (!pois_for_symbol(snap, t->symbol).empty()) {
                    phone_targets_sheet_open_ = true;
                    targets_sheet_focus_idx_ = 0;
                    targets_sheet_scroll_ = 0;
                    targets_sheet_scroll_px_ = 0.0f;
                } else if (t->has_poi) {
                    engine.enqueue_command(CmdSetTargetWaypoint{t->symbol});
                    toast_text_ = "GPS routed to nearest $" + t->symbol + " target";
                    toast_is_error_ = false;
                    toast_total_sec_ = 2.8f;
                    toast_remaining_sec_ = 2.8f;
                    push_feedback_cue_locked(UiFeedbackCueKind::FillSuccess, 0.5f);
                } else {
                    toast_text_ = "$" + t->symbol + " is a mobile fleet target — watch highways";
                    toast_is_error_ = false;
                    toast_total_sec_ = 2.8f;
                    toast_remaining_sec_ = 2.8f;
                }
            } else if (focus_idx_ == 4) {
                engine.enqueue_command(CmdToggleWatchlist{t->symbol});
                toast_text_ = t->watchlisted ? ("Removed $" + t->symbol + " from watchlist")
                                             : ("Pinned $" + t->symbol + " to watchlist");
                toast_is_error_ = false;
                toast_total_sec_ = 2.4f;
                toast_remaining_sec_ = 2.4f;
            }
        }
        break;
    }

    case PhoneScreen::SharesTicket: {
        const UiTickerView* t = find_ticker(snap, selected_symbol_);
        const int32_t max_sh = t ? compute_max_shares(snap, *t, shares_sell_mode_) : 1000;
        if (!shares_sell_mode_ && (act == UiNavAction::PageUp || act == UiNavAction::PageDown)) {
            shares_limit_mode_ = (act == UiNavAction::PageDown);
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
        } else if (act == UiNavAction::Up)
            focus_idx_ = (focus_idx_ + 2) % 3;
        else if (act == UiNavAction::Down)
            focus_idx_ = (focus_idx_ + 1) % 3;
        else if (act == UiNavAction::Left || act == UiNavAction::Right) {
            if (focus_idx_ == 0) {
                shares_sell_mode_ = !shares_sell_mode_;
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
            } else {
                const int32_t dir = (act == UiNavAction::Right) ? 1 : -1;
                const int32_t step = next_gamepad_qty_step(dir, max_sh, monotonic_ms());
                share_quantity_ = std::clamp(share_quantity_ + dir * step, 1, max_sh);
                qty_slider_knob_scale_ = 1.20f;
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.22f);
            }
        } else if (act == UiNavAction::Alt && max_sh > 0) {
            // X cycles wealth-aware quick presets: 25% -> 50% -> 75% -> MAX
            const int32_t p25 = std::max(1, max_sh / 4);
            const int32_t p50 = std::max(1, max_sh / 2);
            const int32_t p75 = std::max(1, (max_sh * 3) / 4);
            if (share_quantity_ < p25)      share_quantity_ = p25;
            else if (share_quantity_ < p50) share_quantity_ = p50;
            else if (share_quantity_ < p75) share_quantity_ = p75;
            else if (share_quantity_ < max_sh) share_quantity_ = max_sh;
            else                            share_quantity_ = std::max(1, max_sh / 10);
            qty_slider_knob_scale_ = 1.22f;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
        } else if (act == UiNavAction::Accept) {
            if (focus_idx_ == 0) {
                shares_sell_mode_ = !shares_sell_mode_;
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
            } else if (focus_idx_ == 1) {
                // Move safely to Confirm button instead of accidentally executing while picking qty!
                focus_idx_ = 2;
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
            } else if (t) {
                submit_share_order(engine, snap, *t);
            }
        }
        break;
    }

    case PhoneScreen::OrderFilled: {
        const bool has_trades_btn = !last_receipt_.is_error;
        if (has_trades_btn && (act == UiNavAction::Up || act == UiNavAction::Down)) {
            focus_idx_ = (focus_idx_ == 0) ? 1 : 0;
        } else if (act == UiNavAction::Accept) {
            if (has_trades_btn && focus_idx_ == 1) {
                portfolio_subtab_ = 0;
                transition_phone_screen_locked(PhoneScreen::Portfolio, 1);
            } else {
                transition_phone_screen_locked(PhoneScreen::TickerDetail, -1);
            }
        }
        break;
    }

    case PhoneScreen::OptionsChain: {
        const UiTickerView* t = find_ticker(snap, selected_symbol_);
        if (!t) break;
        const int max_strat = snap.phase2_writing_enabled ? 4 : 2;
        auto cycle_ticker = [&](int delta) {
            if (snap.tickers.empty()) return;
            int cur = 0;
            for (int i = 0; i < static_cast<int>(snap.tickers.size()); ++i)
                if (snap.tickers[static_cast<size_t>(i)].symbol == t->symbol) cur = i;
            const int n = static_cast<int>(snap.tickers.size());
            selected_symbol_ = snap.tickers[static_cast<size_t>((cur + delta + n) % n)].symbol;
            selected_strike_idx_ = -1;
            selected_strike_price_ = 0.0;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
        };
        auto cycle_strategy = [&](int delta) {
            const int cur = static_cast<int>(option_strategy_);
            const int nxt = (cur + delta + max_strat) % max_strat;
            option_strategy_ = static_cast<OptionStrategy>(nxt);
            selected_strike_idx_ = -1;
            selected_strike_price_ = 0.0;
            push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.35f);
        };

        // LT / RT cycles strategy from any zone; X cycles expiry from any zone.
        if (act == UiNavAction::PageUp || act == UiNavAction::PageDown) {
            cycle_strategy(act == UiNavAction::PageDown ? 1 : -1);
            break;
        }
        if (act == UiNavAction::Alt && !snap.expiry_hours.empty()) {
            expiry_idx_ = (expiry_idx_ + 1) % static_cast<int32_t>(snap.expiry_hours.size());
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
            break;
        }

        double exp_h = 24.0;
        if (!snap.expiry_hours.empty()) {
            expiry_idx_ = std::clamp(expiry_idx_, 0, static_cast<int32_t>(snap.expiry_hours.size()) - 1);
            exp_h = snap.expiry_hours[static_cast<size_t>(expiry_idx_)];
        }
        const OptionKind kind = (option_strategy_ == OptionStrategy::BuyCall ||
                                 option_strategy_ == OptionStrategy::SellCoveredCall)
                                    ? OptionKind::Call : OptionKind::Put;
        const UiOptionChainView& chain = cached_option_chain_locked(engine, snap.revision, t->symbol, kind, exp_h, 3);
        const int32_t n_strikes = static_cast<int32_t>(chain.strikes.size());
        if (n_strikes <= 0) break;
        const int32_t start_i = (n_strikes > 6) ? (n_strikes - 6) / 2 : 0;
        const int32_t count = std::min<int32_t>(6, n_strikes);
        selected_strike_idx_ = resolve_strike_index(chain);
        options_focus_zone_ = std::clamp(options_focus_zone_, 0, 2);

        if (options_focus_zone_ == 0) {
            // Header zone: L/R switches ticker, Accept toggles Greeks, Down -> Strategy
            if (act == UiNavAction::Left)       cycle_ticker(-1);
            else if (act == UiNavAction::Right) cycle_ticker(+1);
            else if (act == UiNavAction::Down)  options_focus_zone_ = 1;
            else if (act == UiNavAction::Accept) {
                show_greeks_ = !show_greeks_;
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
            }
        } else if (options_focus_zone_ == 1) {
            // Strategy bar: L/R switches strategy, Up -> Header, Down/Accept -> Strikes
            if (act == UiNavAction::Left)       cycle_strategy(-1);
            else if (act == UiNavAction::Right) cycle_strategy(+1);
            else if (act == UiNavAction::Up)    options_focus_zone_ = 0;
            else if (act == UiNavAction::Down || act == UiNavAction::Accept) {
                options_focus_zone_ = 2;
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.25f);
            }
        } else {
            // Strike list (default): Up/Down selects strike (Up past top -> Strategy), L/R accelerates contracts up to wealth max, Accept -> Review
            const auto& sq_cur = chain.strikes[static_cast<size_t>(selected_strike_idx_)];
            const int32_t max_cts = compute_max_option_contracts(snap, *t, sq_cur, option_strategy_);
            if (act == UiNavAction::Up) {
                if (selected_strike_idx_ <= start_i) {
                    options_focus_zone_ = 1;
                } else {
                    selected_strike_idx_ = std::max(start_i, selected_strike_idx_ - 1);
                    selected_strike_price_ = chain.strikes[static_cast<size_t>(selected_strike_idx_)].strike;
                }
            } else if (act == UiNavAction::Down) {
                selected_strike_idx_ = std::min(start_i + count - 1, selected_strike_idx_ + 1);
                selected_strike_price_ = chain.strikes[static_cast<size_t>(selected_strike_idx_)].strike;
            } else if (act == UiNavAction::Left || act == UiNavAction::Right) {
                const int32_t dir = (act == UiNavAction::Right) ? 1 : -1;
                const int32_t step = next_gamepad_qty_step(dir, max_cts, monotonic_ms());
                order_contracts_ = std::clamp(order_contracts_ + dir * step, 1, max_cts);
                qty_slider_knob_scale_ = 1.20f;
            } else if (act == UiNavAction::Accept) {
                const auto& sq = chain.strikes[static_cast<size_t>(selected_strike_idx_)];
                const bool is_w = (option_strategy_ == OptionStrategy::SellCoveredCall ||
                                   option_strategy_ == OptionStrategy::SellCashSecuredPut);
                selected_strike_price_ = sq.strike;
                review_quoted_contract_ = is_w ? sq.contract_bid : sq.contract_ask;
                quote_updated_flash_ = 0.0f;
                transition_phone_screen_locked(PhoneScreen::ReviewOption, 1);
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
            }
        }
        break;
    }

    case PhoneScreen::ReviewOption: {
        const UiTickerView* t = find_ticker(snap, selected_symbol_);
        if (!t) break;
        double exp_h = 24.0;
        if (!snap.expiry_hours.empty()) {
            expiry_idx_ = std::clamp(expiry_idx_, 0, static_cast<int32_t>(snap.expiry_hours.size()) - 1);
            exp_h = snap.expiry_hours[static_cast<size_t>(expiry_idx_)];
        }
        const OptionKind kind = (option_strategy_ == OptionStrategy::BuyCall ||
                                 option_strategy_ == OptionStrategy::SellCoveredCall)
                                    ? OptionKind::Call : OptionKind::Put;
        const UiOptionChainView& chain = cached_option_chain_locked(engine, snap.revision, t->symbol, kind, exp_h, 3);
        int32_t max_cts = 50000;
        if (!chain.strikes.empty()) {
            const int32_t si = resolve_strike_index(chain);
            max_cts = compute_max_option_contracts(snap, *t, chain.strikes[static_cast<size_t>(si)], option_strategy_);
        }
        if (act == UiNavAction::Left || act == UiNavAction::Right) {
            const int32_t dir = (act == UiNavAction::Right) ? 1 : -1;
            const int32_t step = next_gamepad_qty_step(dir, max_cts, monotonic_ms());
            order_contracts_ = std::clamp(order_contracts_ + dir * step, 1, max_cts);
            qty_slider_knob_scale_ = 1.20f;
        } else if (act == UiNavAction::Alt) {
            order_contracts_ = max_cts;
            qty_slider_knob_scale_ = 1.24f;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
        } else if (act == UiNavAction::Accept) {
            submit_option_order(engine, snap, *t, chain);
        }
        break;
    }

    case PhoneScreen::Feed: {
        if (act == UiNavAction::Left || act == UiNavAction::Right) {
            feed_category_filter_ = (feed_category_filter_ + (act == UiNavAction::Right ? 1 : 4)) % 5;
            feed_scroll_ = 0;
            feed_scroll_px_ = 0.0f;
            focus_idx_ = 0;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
            break;
        }
        if (act == UiNavAction::Alt) {
            const int32_t next_min = next_sms_digest_interval(snap.sms_digest_interval_minutes);
            engine.enqueue_command(CmdSetSmsDigestInterval{next_min});
            toast_text_ = fmt_sms_toast_label(next_min);
            toast_is_error_ = false;
            toast_total_sec_ = 2.6f;
            toast_remaining_sec_ = 2.6f;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
            break;
        }
        const auto ordered = filtered_feed(snap, feed_category_filter_);
        const int32_t n = static_cast<int32_t>(ordered.size());
        if (n <= 0) break;
        focus_idx_ = std::clamp(focus_idx_, 0, n - 1);
        if (act == UiNavAction::Up)
            focus_idx_ = std::max(0, focus_idx_ - 1);
        else if (act == UiNavAction::Down)
            focus_idx_ = std::min(n - 1, focus_idx_ + 1);
        else if (act == UiNavAction::PageUp)
            focus_idx_ = std::max(0, focus_idx_ - 3);
        else if (act == UiNavAction::PageDown)
            focus_idx_ = std::min(n - 1, focus_idx_ + 3);
        else if (act == UiNavAction::Accept) {
            const auto* fp = ordered[static_cast<size_t>(focus_idx_)];
            if (!fp->primary_symbol.empty()) {
                selected_symbol_ = fp->primary_symbol;
                selected_strike_idx_ = -1;
                selected_strike_price_ = 0.0;
                phone_back_screen_ = PhoneScreen::Feed;
                transition_phone_screen_locked(PhoneScreen::TickerDetail, 1);
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
            }
            break;
        }
        constexpr int32_t kVisFeed = 4;
        const int32_t max_sc = std::max<int32_t>(0, n - kVisFeed);
        if (focus_idx_ < feed_scroll_)
            feed_scroll_ = focus_idx_;
        else if (focus_idx_ >= feed_scroll_ + kVisFeed)
            feed_scroll_ = focus_idx_ - kVisFeed + 1;
        feed_scroll_ = std::clamp(feed_scroll_, 0, max_sc);
        break;
    }

    case PhoneScreen::PositionDetail: {
        // Resolve active position so we know whether Close Half (2), Auto TP (3), Auto SL (4), Roll (5) are available!
        const UiOptionPositionView* opt_pos = nullptr;
        const UiSharePositionView* sh_pos = nullptr;
        if (!selected_position_is_share_) {
            for (const auto& op : snap.option_positions) {
                if (op.id == selected_position_id_) { opt_pos = &op; break; }
            }
            if (!opt_pos && !snap.option_positions.empty())
                opt_pos = &snap.option_positions.front();
        }
        if (!opt_pos) {
            for (const auto& sp : snap.share_positions) {
                if (sp.symbol == selected_position_symbol_) { sh_pos = &sp; break; }
            }
            if (!sh_pos && !snap.share_positions.empty())
                sh_pos = &snap.share_positions.front();
        }
        const bool has_half = (opt_pos != nullptr && opt_pos->contracts >= 2);
        const int32_t max_f = (opt_pos != nullptr) ? 5 : 1;
        focus_idx_ = std::clamp(focus_idx_, 0, max_f);

        if (act == UiNavAction::Up) {
            if (opt_pos != nullptr) {
                if (focus_idx_ == 0) focus_idx_ = 1;
                else if (focus_idx_ == 1 || focus_idx_ == 2) focus_idx_ = 3;
                else focus_idx_ = 0;
            } else {
                focus_idx_ = (focus_idx_ == 0) ? 1 : 0;
            }
        } else if (act == UiNavAction::Down) {
            if (opt_pos != nullptr) {
                if (focus_idx_ == 3 || focus_idx_ == 4 || focus_idx_ == 5) focus_idx_ = 1;
                else if (focus_idx_ == 1 || focus_idx_ == 2) focus_idx_ = 0;
                else focus_idx_ = 3;
            } else {
                focus_idx_ = (focus_idx_ == 0) ? 1 : 0;
            }
        } else if (act == UiNavAction::Left || act == UiNavAction::Right) {
            const int dir = (act == UiNavAction::Right) ? 1 : -1;
            if (opt_pos != nullptr && focus_idx_ >= 3) {
                focus_idx_ = 3 + ((focus_idx_ - 3 + dir + 3) % 3);
            } else if (has_half) {
                if (focus_idx_ == 0) focus_idx_ = (dir > 0) ? 2 : 1;
                else focus_idx_ = (focus_idx_ == 1) ? 2 : 1;
            }
        } else if (act == UiNavAction::Accept) {
            if (!opt_pos && !sh_pos) {
                transition_phone_screen_locked(phone_back_screen_ == PhoneScreen::Portfolio ? PhoneScreen::Portfolio : PhoneScreen::Home, -1);
                break;
            }
            if (focus_idx_ == 1) {
                selected_symbol_ = opt_pos ? opt_pos->symbol : sh_pos->symbol;
                phone_back_screen_ = PhoneScreen::PositionDetail;
                transition_phone_screen_locked(PhoneScreen::TickerDetail, 1);
            } else if (opt_pos && (focus_idx_ == 3 || focus_idx_ == 4)) {
                const bool is_tp = (focus_idx_ == 3);
                const PendingOrderKind want_kind = is_tp ? PendingOrderKind::OptionTakeProfit : PendingOrderKind::OptionStopLoss;
                uint64_t existing_id = 0;
                for (const auto& po : snap.pending_orders) {
                    if (po.kind == want_kind && po.option_position_id == opt_pos->id) {
                        existing_id = po.id;
                        break;
                    }
                }
                if (existing_id != 0) {
                    engine.enqueue_command(CmdCancelPendingOrder{existing_id});
                    toast_text_ = is_tp ? "Cancelled Auto TP order" : "Cancelled Auto SL order";
                    toast_is_error_ = false;
                    toast_total_sec_ = 2.4f;
                    toast_remaining_sec_ = 2.4f;
                    push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
                } else {
                    const bool is_short = is_short_option(opt_pos->side);
                    const double mark_ct = is_short ? opt_pos->current_contract_ask : opt_pos->current_contract_bid;
                    const double trig = is_tp
                                            ? (is_short ? std::max(0.05, mark_ct * 0.75) : (mark_ct * 1.25))
                                            : (is_short ? (mark_ct * 1.25) : std::max(0.05, mark_ct * 0.75));
                    engine.enqueue_command(CmdPlacePendingOrder{want_kind, opt_pos->symbol, opt_pos->id, 0, trig, 0});
                    toast_text_ = std::string(is_tp ? "Auto TP set @ " : "Auto SL set @ ") + ui::fmt_money(trig, false) + "/ct";
                    toast_is_error_ = false;
                    toast_total_sec_ = 2.6f;
                    toast_remaining_sec_ = 2.6f;
                    push_feedback_cue_locked(UiFeedbackCueKind::FillSuccess, 0.45f);
                }
            } else if (opt_pos && focus_idx_ == 5) {
                const double roll_exp = std::max(24.0, opt_pos->hours_remaining + 24.0);
                engine.enqueue_command(CmdRollOption{opt_pos->id, opt_pos->strike, roll_exp, 0});
                toast_text_ = "Rolling " + opt_pos->symbol + " " + ui::fmt_strike(opt_pos->strike) + " out +24H";
                toast_is_error_ = false;
                toast_total_sec_ = 2.8f;
                toast_remaining_sec_ = 2.8f;
                push_feedback_cue_locked(UiFeedbackCueKind::FillSuccess, 0.5f);
            } else if (opt_pos) {
                const int32_t close_cts = (focus_idx_ == 2 && has_half) ? std::max(1, opt_pos->contracts / 2) : 0;
                const int32_t eff_cts = (close_cts <= 0) ? opt_pos->contracts : close_cts;
                const bool is_short = is_short_option(opt_pos->side);
                const double mark_ct = is_short ? opt_pos->current_contract_ask : opt_pos->current_contract_bid;
                OrderReceipt rc;
                rc.symbol = opt_pos->symbol;
                rc.company_name = opt_pos->symbol;
                rc.title = is_short ? "Position bought to close" : "Position closed";
                rc.instrument = opt_pos->symbol + " " + ui::fmt_strike(opt_pos->strike) + " " + ui::option_side_short_title(opt_pos->kind, opt_pos->side);
                rc.quantity = std::to_string(eff_cts) + (eff_cts == 1 ? " contract" : " contracts");
                rc.fill_price = ui::fmt_money(mark_ct, false);
                rc.total_label = is_short ? "Cost to close" : "Proceeds";
                rc.total_value = ui::fmt_money(mark_ct * static_cast<double>(eff_cts), !is_short);
                rc.footer_note = "Settled via BuckMe.";
                execute_and_record(engine, CmdCloseOption{opt_pos->id, close_cts}, std::move(rc));
            } else if (sh_pos && sh_pos->unlocked_quantity > 0) {
                OrderReceipt rc;
                rc.symbol = sh_pos->symbol;
                rc.company_name = sh_pos->symbol;
                rc.title = "Sale complete";
                rc.instrument = sh_pos->symbol + " shares";
                rc.quantity = std::to_string(sh_pos->unlocked_quantity) + " shares";
                rc.fill_price = ui::fmt_money(sh_pos->current_price, false);
                rc.total_label = "Proceeds";
                rc.total_value = ui::fmt_money(sh_pos->current_price * static_cast<double>(sh_pos->unlocked_quantity), false);
                rc.footer_note = "Settled via BuckMe.";
                execute_and_record(engine, CmdSellShares{sh_pos->symbol, sh_pos->unlocked_quantity}, std::move(rc));
            }
        }
        break;
    }

    case PhoneScreen::Onboarding: {
        auto go_step = [&](int32_t next) {
            next = std::clamp(next, 0, 4);
            if (next != onboard_step_) {
                onboard_step_dir_ = (next > onboard_step_) ? 1 : -1;
                onboard_step_ = next;
                onboard_step_enter_t_ = 0.0f;
                if (next == 3) onboard_heat_stars_t_ = 0.0f;
            }
        };
        if (act == UiNavAction::Up || act == UiNavAction::Down) {
            if (onboard_step_ == 3) {
                static constexpr const char* kIds[3] = {"chaos", "wheel", "smart"};
                int hi = 0;
                for (int i = 0; i < 3; ++i)
                    if (onboard_hustle_ == kIds[i]) hi = i;
                hi = (hi + (act == UiNavAction::Down ? 1 : 2)) % 3;
                onboard_hustle_ = kIds[hi];
                onboard_hustle_pop_t_ = 0.0f;
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
            }
        } else if (act == UiNavAction::Left) {
            if (onboard_step_ == 2) {
                onboard_slider_ = std::clamp(onboard_slider_ - 0.10f, 0.0f, 1.0f);
            } else if (onboard_step_ == 3) {
                onboard_heat_preset_ = (onboard_heat_preset_ + 2) % 3;
                onboard_heat_stars_t_ = 0.0f;
            } else if (onboard_step_ > 0) {
                go_step(onboard_step_ - 1);
            }
        } else if (act == UiNavAction::Right) {
            if (onboard_step_ == 2) {
                onboard_slider_ = std::clamp(onboard_slider_ + 0.10f, 0.0f, 1.0f);
            } else if (onboard_step_ == 3) {
                onboard_heat_preset_ = (onboard_heat_preset_ + 1) % 3;
                onboard_heat_stars_t_ = 0.0f;
            } else if (onboard_step_ < 4) {
                go_step(onboard_step_ + 1);
            }
        } else if (act == UiNavAction::Alt) {
            if (onboard_step_ == 1) {
                onboard_sim_phase_ = (onboard_sim_phase_ + 1) % 3;
                onboard_sim_t_ = 0.0f;
                if (onboard_sim_phase_ == 1) {
                    reject_shake_t_ = 0.42f;
                    push_feedback_cue_locked(UiFeedbackCueKind::BreakingAlert, 0.7f);
                } else if (onboard_sim_phase_ == 2) {
                    spawn_confetti(196.0f, 290.0f, 28, true);
                    push_feedback_cue_locked(UiFeedbackCueKind::FillSuccess, 0.6f);
                }
            } else if (onboard_step_ == 2) {
                onboard_opt_mode_ = (onboard_opt_mode_ + 1) % 3;
                onboard_burst_t_ = 0.0f;
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
            } else if (onboard_step_ == 4) {
                onboard_card_flipped_ = !onboard_card_flipped_;
                if (onboard_card_flipped_) spawn_confetti(196.0f, 340.0f, 24, false);
            }
        } else if (act == UiNavAction::Accept) {
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
            if (onboard_step_ == 1 && onboard_sim_phase_ < 2) {
                ++onboard_sim_phase_;
                onboard_sim_t_ = 0.0f;
                if (onboard_sim_phase_ == 1) {
                    reject_shake_t_ = 0.44f;
                    push_feedback_cue_locked(UiFeedbackCueKind::BreakingAlert, 0.78f);
                } else {
                    spawn_confetti(196.0f, 290.0f, 30, true);
                    push_feedback_cue_locked(UiFeedbackCueKind::FillSuccess, 0.65f);
                }
            } else if (onboard_step_ < 4) {
                go_step(onboard_step_ + 1);
            } else {
                const std::string tip = (onboard_hustle_ == "wheel") ? "FLC"
                                        : (onboard_hustle_ == "smart") ? "LTD" : "RON";
                engine.enqueue_command(CmdCompleteOnboarding{onboard_hustle_, tip});
                spawn_confetti(196.0f, 240.0f, 34, true);
                push_feedback_cue_locked(UiFeedbackCueKind::FillPayday, 0.8f);
                transition_phone_screen_locked(PhoneScreen::Home, 1);
            }
        }
        break;
    }
    }
}

void HoodwinkOverlay::apply_nav_f7_locked(UiNavAction act, const UiSnapshot& snap, HoodwinkEngine& engine)
{
    if (!preview_symbol_.empty()) {
        if (act == UiNavAction::Accept) {
            selected_symbol_ = preview_symbol_;
            selected_strike_idx_ = -1;
            selected_strike_price_ = 0.0;
            f7_tab_ = F7CenterTab::ChartIntel;
            preview_symbol_.clear();
        } else if (act == UiNavAction::Alt) {
            preview_symbol_.clear();
        }
        return;
    }

    if (act == UiNavAction::TabLeft || act == UiNavAction::TabRight) {
        const int cur = static_cast<int>(f7_tab_);
        const int next = (cur + (act == UiNavAction::TabRight ? 1 : 2)) % 3;
        f7_tab_ = static_cast<F7CenterTab>(next);
        f7_focus_pane_ = (f7_tab_ == F7CenterTab::OptionsChain) ? 1 : 0;
        push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.4f);
        return;
    }

    if (f7_tab_ == F7CenterTab::Targets) {
        if (f7_focus_pane_ == 1) {
            const auto sites = pois_for_symbol(snap, selected_symbol_);
            const int32_t ns = static_cast<int32_t>(sites.size());
            constexpr int32_t kVisS = 6;
            const int32_t max_sc = std::max<int32_t>(0, ns - kVisS);
            if (act == UiNavAction::Left) {
                f7_focus_pane_ = 0;
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
                return;
            }
            if (act == UiNavAction::Alt) {
                f7_tab_ = F7CenterTab::ChartIntel;
                f7_focus_pane_ = 1;
                push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.4f);
                return;
            }
            if (ns <= 0)
                return;
            f7_targets_site_focus_idx_ = std::clamp(f7_targets_site_focus_idx_, 0, ns - 1);
            if (act == UiNavAction::Up) {
                f7_targets_site_focus_idx_ = std::max(0, f7_targets_site_focus_idx_ - 1);
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.22f);
            } else if (act == UiNavAction::Down) {
                f7_targets_site_focus_idx_ = std::min(ns - 1, f7_targets_site_focus_idx_ + 1);
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.22f);
            } else if (act == UiNavAction::PageUp) {
                f7_targets_site_focus_idx_ = std::max(0, f7_targets_site_focus_idx_ - 4);
            } else if (act == UiNavAction::PageDown) {
                f7_targets_site_focus_idx_ = std::min(ns - 1, f7_targets_site_focus_idx_ + 4);
            } else if (act == UiNavAction::Accept) {
                route_to_poi_locked(engine, *sites[static_cast<size_t>(f7_targets_site_focus_idx_)]);
                return;
            }
            if (f7_targets_site_focus_idx_ < f7_targets_site_scroll_)
                f7_targets_site_scroll_ = f7_targets_site_focus_idx_;
            else if (f7_targets_site_focus_idx_ >= f7_targets_site_scroll_ + kVisS)
                f7_targets_site_scroll_ = f7_targets_site_focus_idx_ - kVisS + 1;
            f7_targets_site_scroll_ = std::clamp(f7_targets_site_scroll_, 0, max_sc);
            return;
        }

        // Pane 0: Targets directory list (Places | Companies)
        if (act == UiNavAction::Left || act == UiNavAction::Right) {
            f7_targets_filter_idx_ =
                (f7_targets_filter_idx_ + (act == UiNavAction::Right ? 1 : (ui::kTargetFilterCount - 1))) %
                ui::kTargetFilterCount;
            f7_targets_list_focus_idx_ = 0;
            f7_targets_list_scroll_ = 0;
            f7_targets_list_scroll_px_ = 0.0f;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
            return;
        }
        if (act == UiNavAction::Alt) {
            f7_targets_company_mode_ = !f7_targets_company_mode_;
            f7_targets_list_focus_idx_ = 0;
            f7_targets_list_scroll_ = 0;
            f7_targets_list_scroll_px_ = 0.0f;
            push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.35f);
            return;
        }

        if (!f7_targets_company_mode_) {
            const auto places = filtered_places(snap, f7_targets_filter_idx_);
            const int32_t np = static_cast<int32_t>(places.size());
            constexpr int32_t kVisP = 7;
            const int32_t max_sc = std::max<int32_t>(0, np - kVisP);
            if (np <= 0)
                return;
            f7_targets_list_focus_idx_ = std::clamp(f7_targets_list_focus_idx_, 0, np - 1);
            if (act == UiNavAction::Up) {
                f7_targets_list_focus_idx_ = std::max(0, f7_targets_list_focus_idx_ - 1);
            } else if (act == UiNavAction::Down) {
                f7_targets_list_focus_idx_ = std::min(np - 1, f7_targets_list_focus_idx_ + 1);
            } else if (act == UiNavAction::PageUp) {
                f7_targets_list_focus_idx_ = std::max(0, f7_targets_list_focus_idx_ - 5);
            } else if (act == UiNavAction::PageDown) {
                f7_targets_list_focus_idx_ = std::min(np - 1, f7_targets_list_focus_idx_ + 5);
            } else if (act == UiNavAction::Accept) {
                const UiPoiView* p = places[static_cast<size_t>(f7_targets_list_focus_idx_)];
                selected_symbol_ = p->ticker;
                route_to_poi_locked(engine, *p);
                return;
            }
            selected_symbol_ = places[static_cast<size_t>(f7_targets_list_focus_idx_)]->ticker;
            f7_targets_site_focus_idx_ = 0;
            f7_targets_site_scroll_ = 0;
            f7_targets_site_scroll_px_ = 0.0f;
            if (f7_targets_list_focus_idx_ < f7_targets_list_scroll_)
                f7_targets_list_scroll_ = f7_targets_list_focus_idx_;
            else if (f7_targets_list_focus_idx_ >= f7_targets_list_scroll_ + kVisP)
                f7_targets_list_scroll_ = f7_targets_list_focus_idx_ - kVisP + 1;
            f7_targets_list_scroll_ = std::clamp(f7_targets_list_scroll_, 0, max_sc);
        } else {
            const auto comps = filtered_target_companies(snap, f7_targets_filter_idx_);
            const int32_t nc = static_cast<int32_t>(comps.size());
            constexpr int32_t kVisC = 7;
            const int32_t max_sc = std::max<int32_t>(0, nc - kVisC);
            if (nc <= 0)
                return;
            f7_targets_list_focus_idx_ = std::clamp(f7_targets_list_focus_idx_, 0, nc - 1);
            if (act == UiNavAction::Up) {
                f7_targets_list_focus_idx_ = std::max(0, f7_targets_list_focus_idx_ - 1);
            } else if (act == UiNavAction::Down) {
                f7_targets_list_focus_idx_ = std::min(nc - 1, f7_targets_list_focus_idx_ + 1);
            } else if (act == UiNavAction::PageUp) {
                f7_targets_list_focus_idx_ = std::max(0, f7_targets_list_focus_idx_ - 5);
            } else if (act == UiNavAction::PageDown) {
                f7_targets_list_focus_idx_ = std::min(nc - 1, f7_targets_list_focus_idx_ + 5);
            } else if (act == UiNavAction::Accept) {
                selected_symbol_ = comps[static_cast<size_t>(f7_targets_list_focus_idx_)]->symbol;
                f7_focus_pane_ = 1;
                f7_targets_site_focus_idx_ = 0;
                f7_targets_site_scroll_ = 0;
                f7_targets_site_scroll_px_ = 0.0f;
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
                return;
            }
            selected_symbol_ = comps[static_cast<size_t>(f7_targets_list_focus_idx_)]->symbol;
            f7_targets_site_focus_idx_ = 0;
            f7_targets_site_scroll_ = 0;
            f7_targets_site_scroll_px_ = 0.0f;
            if (f7_targets_list_focus_idx_ < f7_targets_list_scroll_)
                f7_targets_list_scroll_ = f7_targets_list_focus_idx_;
            else if (f7_targets_list_focus_idx_ >= f7_targets_list_scroll_ + kVisC)
                f7_targets_list_scroll_ = f7_targets_list_focus_idx_ - kVisC + 1;
            f7_targets_list_scroll_ = std::clamp(f7_targets_list_scroll_, 0, max_sc);
        }
        return;
    }

    const auto f7_list = filtered_markets_ex(snap, f7_sector_filter_, f7_markets_sort_mode_);
    const int32_t n_tickers = static_cast<int32_t>(f7_list.size());
    auto current_ticker_idx = [&]() -> int32_t {
        for (int32_t i = 0; i < n_tickers; ++i) {
            if (f7_list[static_cast<size_t>(i)]->symbol == selected_symbol_)
                return i;
        }
        return 0;
    };

    if (f7_tab_ == F7CenterTab::ChartIntel) {
        if (act == UiNavAction::Left) {
            if (f7_focus_pane_ > 0) {
                --f7_focus_pane_;
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
            } else {
                timeframe_idx_ = std::max(0, timeframe_idx_ - 1);
            }
            return;
        }
        if (act == UiNavAction::Right) {
            if (f7_focus_pane_ < 2) {
                ++f7_focus_pane_;
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
            } else {
                timeframe_idx_ = std::min(4, timeframe_idx_ + 1);
            }
            return;
        }

        if (f7_focus_pane_ == 2) {
            const auto ordered = filtered_feed(snap, f7_feed_category_filter_);
            const int32_t nf = static_cast<int32_t>(ordered.size());
            constexpr int32_t kVisF = 4;
            const int32_t max_sc = std::max<int32_t>(0, nf - kVisF);
            if (act == UiNavAction::Up) f7_feed_scroll_ = std::max(0, f7_feed_scroll_ - 1);
            else if (act == UiNavAction::Down) f7_feed_scroll_ = std::min(max_sc, f7_feed_scroll_ + 1);
            else if (act == UiNavAction::PageUp) f7_feed_scroll_ = std::max(0, f7_feed_scroll_ - 3);
            else if (act == UiNavAction::PageDown) f7_feed_scroll_ = std::min(max_sc, f7_feed_scroll_ + 3);
            else if (act == UiNavAction::Alt) {
                f7_feed_category_filter_ = (f7_feed_category_filter_ + 1) % 4;
                f7_feed_scroll_ = 0;
                f7_feed_scroll_px_ = 0.0f;
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
            } else if (act == UiNavAction::Accept && nf > 0) {
                const int32_t idx = std::clamp(f7_feed_scroll_, 0, nf - 1);
                if (!ordered[static_cast<size_t>(idx)]->primary_symbol.empty()) {
                    selected_symbol_ = ordered[static_cast<size_t>(idx)]->primary_symbol;
                    selected_strike_idx_ = -1;
                    selected_strike_price_ = 0.0;
                    f7_focus_pane_ = 1;
                }
            }
            return;
        }

        if (f7_focus_pane_ == 1) {
            if (act == UiNavAction::Up) timeframe_idx_ = std::max(0, timeframe_idx_ - 1);
            else if (act == UiNavAction::Down) timeframe_idx_ = std::min(4, timeframe_idx_ + 1);
            else if (act == UiNavAction::PageUp || act == UiNavAction::PageDown) {
                const int32_t total_pos = static_cast<int32_t>(snap.option_positions.size() + snap.share_positions.size());
                if (total_pos > 1) {
                    f7_pos_scroll_ = (f7_pos_scroll_ + (act == UiNavAction::PageDown ? 1 : total_pos - 1)) % total_pos;
                    push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
                } else {
                    chart_candle_mode_ = !chart_candle_mode_;
                    push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
                }
            } else if (act == UiNavAction::Alt) preview_symbol_ = selected_symbol_;
            else if (act == UiNavAction::Accept) {
                f7_tab_ = F7CenterTab::OptionsChain;
                push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.4f);
            }
            return;
        }

        // Pane 0: Markets column (default pane on entering F7)
        if (n_tickers > 0 && (act == UiNavAction::Up || act == UiNavAction::Down ||
                              act == UiNavAction::PageUp || act == UiNavAction::PageDown)) {
            int32_t idx = current_ticker_idx();
            if (act == UiNavAction::Up) idx = std::max(0, idx - 1);
            else if (act == UiNavAction::Down) idx = std::min(n_tickers - 1, idx + 1);
            else if (act == UiNavAction::PageUp) idx = std::max(0, idx - 5);
            else if (act == UiNavAction::PageDown) idx = std::min(n_tickers - 1, idx + 5);
            selected_symbol_ = f7_list[static_cast<size_t>(idx)]->symbol;
            selected_strike_idx_ = -1;
            selected_strike_price_ = 0.0;
            constexpr int32_t kRows = 6;
            const int32_t max_sc = std::max<int32_t>(0, n_tickers - kRows);
            if (idx < f7_markets_scroll_) f7_markets_scroll_ = idx;
            else if (idx >= f7_markets_scroll_ + kRows) f7_markets_scroll_ = idx - kRows + 1;
            f7_markets_scroll_ = std::clamp(f7_markets_scroll_, 0, max_sc);
        } else if (act == UiNavAction::Alt) {
            preview_symbol_ = selected_symbol_;
        } else if (act == UiNavAction::Accept) {
            f7_tab_ = F7CenterTab::OptionsChain;
            f7_focus_pane_ = 1;
        }
    } else {
        const UiTickerView* t = find_ticker(snap, selected_symbol_);
        if (!t) return;
        double exp_h = 24.0;
        if (!snap.expiry_hours.empty()) {
            expiry_idx_ = std::clamp(expiry_idx_, 0, static_cast<int32_t>(snap.expiry_hours.size()) - 1);
            exp_h = snap.expiry_hours[static_cast<size_t>(expiry_idx_)];
        }
        const OptionKind kind = (option_strategy_ == OptionStrategy::BuyCall ||
                                 option_strategy_ == OptionStrategy::SellCoveredCall)
                                    ? OptionKind::Call : OptionKind::Put;
        const UiOptionChainView& chain = cached_option_chain_locked(engine, snap.revision, t->symbol, kind, exp_h, 3);
        const int32_t n_strikes = static_cast<int32_t>(chain.strikes.size());
        if (n_strikes <= 0) return;
        const int32_t start_i = (n_strikes > 6) ? (n_strikes - 6) / 2 : 0;
        const int32_t count = std::min<int32_t>(6, n_strikes);
        selected_strike_idx_ = resolve_strike_index(chain);

        if (act == UiNavAction::Up) {
            selected_strike_idx_ = std::max(start_i, selected_strike_idx_ - 1);
            selected_strike_price_ = chain.strikes[static_cast<size_t>(selected_strike_idx_)].strike;
        } else if (act == UiNavAction::Down) {
            selected_strike_idx_ = std::min(start_i + count - 1, selected_strike_idx_ + 1);
            selected_strike_price_ = chain.strikes[static_cast<size_t>(selected_strike_idx_)].strike;
        } else if (act == UiNavAction::Left || act == UiNavAction::Right) {
            const auto& sq_f7 = chain.strikes[static_cast<size_t>(selected_strike_idx_)];
            const int32_t max_cts = compute_max_option_contracts(snap, *t, sq_f7, option_strategy_);
            const int32_t dir = (act == UiNavAction::Right) ? 1 : -1;
            const int32_t step = next_gamepad_qty_step(dir, max_cts, monotonic_ms());
            order_contracts_ = std::clamp(order_contracts_ + dir * step, 1, max_cts);
            qty_slider_knob_scale_ = 1.20f;
        } else if (act == UiNavAction::Alt) {
            const int max_s = snap.phase2_writing_enabled ? 4 : 2;
            option_strategy_ = static_cast<OptionStrategy>((static_cast<int>(option_strategy_) + 1) % max_s);
            selected_strike_idx_ = -1;
            selected_strike_price_ = 0.0;
        } else if ((act == UiNavAction::PageUp || act == UiNavAction::PageDown) && !snap.expiry_hours.empty()) {
            const int n_exp = static_cast<int>(snap.expiry_hours.size());
            expiry_idx_ = (expiry_idx_ + (act == UiNavAction::PageDown ? 1 : n_exp - 1)) % n_exp;
        } else if (act == UiNavAction::Accept && !chain.strikes.empty()) {
            const auto& sq = chain.strikes[static_cast<size_t>(selected_strike_idx_)];
            const OptionSide target_side =
                (option_strategy_ == OptionStrategy::SellCoveredCall) ? OptionSide::ShortCovered
                : (option_strategy_ == OptionStrategy::SellCashSecuredPut) ? OptionSide::ShortCashSecured
                : OptionSide::Long;
            const UiOptionPositionView* matching = nullptr;
            for (const auto& op : snap.option_positions) {
                if (op.symbol == t->symbol && op.kind == kind && op.side == target_side &&
                    std::abs(op.strike - sq.strike) < 0.05) {
                    matching = &op;
                    break;
                }
            }
            if (matching) {
                OrderReceipt rc;
                rc.symbol = matching->symbol;
                rc.company_name = t->name;
                rc.title = "Position closed";
                rc.instrument = matching->symbol + " " + ui::fmt_strike(matching->strike) + " " +
                                ui::option_side_short_title(matching->kind, matching->side);
                rc.quantity = std::to_string(matching->contracts) + " contracts";
                rc.fill_price = ui::fmt_money(matching->current_contract_bid, false);
                rc.total_label = "Settlement";
                rc.total_value = ui::fmt_money(matching->market_value, false);
                execute_and_record(engine, CmdCloseOption{matching->id, 0}, std::move(rc));
            } else {
                submit_option_order(engine, snap, *t, chain);
            }
        }
    }
}

// ============================================================================
// 60-144fps Animation Engine, Live Market Heartbeat & Order Receipt Polling
// ============================================================================
void HoodwinkOverlay::spawn_confetti(float cx, float cy, int count, bool payday)
{
    static constexpr uint32_t kNormalCols[5] = {0x45EBB0u, 0x7CAEFFu, 0xFFBB62u, 0xF5F6F8u, 0xBD9CFFu};
    static constexpr uint32_t kPaydayCols[5] = {0x45EBB0u, 0xFFBB62u, 0x63F3BEu, 0xF5F6F8u, 0xFFD86Bu};
    const uint32_t* pal = payday ? kPaydayCols : kNormalCols;

    uint32_t seed = static_cast<uint32_t>(
        static_cast<uint64_t>(anim_time_sec_ * 1000.0f) ^ (next_client_order_id_ * 2654435761u) ^ 0x9E3779B9u);
    auto next_rand = [&]() -> float {
        seed ^= seed << 13u;
        seed ^= seed >> 17u;
        seed ^= seed << 5u;
        return static_cast<float>(seed & 0xFFFFu) / 65535.0f;
    };

    const int n = std::clamp(count, 4, 48);
    if (particles_.size() > 120) {
        particles_.erase(particles_.begin(), particles_.begin() + static_cast<std::ptrdiff_t>(particles_.size() - 80));
    }
    for (int i = 0; i < n; ++i) {
        const float angle = -3.14159f * (0.12f + 0.76f * next_rand()) + (next_rand() - 0.5f) * 0.4f;
        const float spd = 120.0f + next_rand() * (payday ? 240.0f : 185.0f);
        UiParticle p{};
        p.x = cx + (next_rand() - 0.5f) * 26.0f;
        p.y = cy + (next_rand() - 0.5f) * 16.0f;
        p.vx = std::cos(angle) * spd;
        p.vy = std::sin(angle) * spd - 40.0f;
        p.size = 3.5f + next_rand() * 3.5f;
        p.max_life = 0.75f + next_rand() * 0.55f;
        p.life = p.max_life;
        p.color_hex = pal[static_cast<size_t>(i % 5)];
        particles_.push_back(p);
    }
}

void HoodwinkOverlay::draw_particles(LayoutCtx& ui)
{
    for (const auto& p : particles_) {
        if (p.life <= 0.0f || p.max_life <= 0.001f)
            continue;
        const float frac = ui::anim::clamp01(p.life / p.max_life);
        const ui::Color c = ui::rgb_hex(p.color_hex, frac);
        ui.rect(p.x - p.size * 0.5f, p.y - p.size * 0.5f, p.size, p.size * 0.72f, c, 1.5f);
    }
}

void HoodwinkOverlay::draw_fib_atmosphere(LayoutCtx& ui, const UiSnapshot& snap,
                                          float x, float y, float w, float h, float rounding)
{
    const bool high = (snap.fib_heat >= 70.0 || snap.fib_tier >= FibHeatTier::Scrutiny);
    const bool watch = (snap.fib_heat >= 40.0 || snap.fib_tier >= FibHeatTier::Watchlist);
    if (!watch && fib_spike_flash_ <= 0.01f)
        return;

    const float pulse = high
                            ? (0.58f + 0.42f * std::sin(anim_time_sec_ * 4.2f))
                            : (0.45f + 0.15f * std::sin(anim_time_sec_ * 2.2f));
    const ui::Color wash = high ? ui::kCoral : ui::kAmber;
    const float wash_a = (high ? 0.16f : 0.08f) * pulse + std::min(0.18f, fib_spike_flash_ * 0.12f);
    ui.rect_grad_v_rounded(x, y, w, 92.0f, rounding, wash.with_alpha(wash_a), wash.with_alpha(0.0f));
    (void)h;
}

void HoodwinkOverlay::draw_toast_pill(LayoutCtx& ui, float cx, float bottom_y, float max_w)
{
    if (toast_text_.empty() || toast_remaining_sec_ <= 0.0f)
        return;

    const float elapsed = toast_total_sec_ - toast_remaining_sec_;
    const float in_t = ui.is_live_mouse ? ui::anim::ease_out_cubic(std::clamp(elapsed / 0.16f, 0.0f, 1.0f)) : 1.0f;
    const float out_t = ui::anim::clamp01(toast_remaining_sec_ / 0.30f);
    const float alpha = in_t * out_t;
    if (alpha <= 0.01f)
        return;

    const float slide_y = -(1.0f - in_t) * 12.0f;
    float tw = 0.0f, th = 0.0f;
    ui.measure_text(toast_text_, 13.0f, VISE_TEXT_WEIGHT_SEMIBOLD, tw, th);
    const float w = std::clamp(tw + 38.0f, 180.0f, max_w);
    const float h = 36.0f;
    const float x = cx - w * 0.5f;
    const float y = bottom_y - h + slide_y;

    const ui::Color bg = toast_is_error_ ? ui::rgb_hex(0x281014u) : ui::rgb_hex(0x131820u);
    const ui::Color border = toast_is_error_ ? ui::kCoral : ui::kMint;
    const ui::Color fg = toast_is_error_ ? ui::kCoral : ui::kWhite;

    const float prev_a = ui.alpha_mul;
    ui.alpha_mul *= alpha;
    ui.rect(x, y, w, h, bg, 12.0f);
    ui.rect_outline(x, y, w, h, border.with_alpha(0.75f), 12.0f, 1.2f);
    ui.circle(x + 15.0f, y + h * 0.5f, 3.5f, border);
    ui.text_in_box(x + 24.0f, y, w - 34.0f, h, ui.ellipsize(toast_text_, w - 36.0f, 13.0f, VISE_TEXT_WEIGHT_SEMIBOLD),
                   13.0f, VISE_TEXT_WEIGHT_SEMIBOLD, fg, VISE_TEXT_ALIGN_LEFT);
    ui.alpha_mul = prev_a;
}

void HoodwinkOverlay::poll_order_receipts_locked(const UiSnapshot& snap)
{
    // On first observation without an active submitted UI order, seed watermark
    // so pre-existing startup/programmatic orders don't pop stale toasts.
    if (last_seen_receipt_seq_ == 0 && !order_submitting_) {
        for (const auto& rec : snap.recent_receipts) {
            if (rec.receipt_seq > last_seen_receipt_seq_)
                last_seen_receipt_seq_ = rec.receipt_seq;
        }
        return;
    }

    auto format_receipt_label = [](const UiTradeReceipt& rec, const std::string& fallback) -> std::string {
        const std::string sym = rec.symbol.empty() ? fallback : ("$" + rec.symbol);
        if (rec.instrument == "SHARES_BUY")       return sym + " shares bought";
        if (rec.instrument == "SHARES_SELL")      return sym + " shares sold";
        if (rec.instrument == "LONG_CALL")        return sym + " call filled";
        if (rec.instrument == "LONG_PUT")         return sym + " put filled";
        if (rec.instrument == "COVERED_CALL")     return sym + " CC written";
        if (rec.instrument == "CASH_SECURED_PUT") return sym + " CSP written";
        if (rec.instrument == "CLOSE_OPTION")     return sym + " position closed";
        return (rec.instrument.empty() ? fallback : rec.instrument) + " filled";
    };

    for (const auto& rec : snap.recent_receipts) {
        if (rec.receipt_seq <= last_seen_receipt_seq_)
            continue;
        last_seen_receipt_seq_ = rec.receipt_seq;

        const bool is_tracked = (rec.client_order_id != 0 && rec.client_order_id == pending_client_order_id_);
        if (is_tracked) {
            order_submitting_ = false;
            pending_client_order_id_ = 0;
            receipt_anim_t_ = 0.0f;

            if (rec.ok) {
                last_receipt_.is_error = false;
                if (rec.fill_price > 0.0)
                    last_receipt_.fill_price = ui::fmt_money(rec.fill_price, false);
                if (std::abs(rec.cash_delta) > 0.004)
                    last_receipt_.total_value = ui::fmt_money(std::abs(rec.cash_delta), rec.cash_delta > 0.0);
                if (std::abs(rec.realized_pnl) > 0.004) {
                    last_receipt_.footer_note = "Settled via BuckMe. Realized P&L: " +
                                                ui::fmt_money(rec.realized_pnl, true) + ".";
                }
                const bool payday = rec.realized_pnl >= 250.0;
                const float cx = (mode_ == OverlayMode::ExpandedF7) ? 596.0f : 196.0f;
                const float cy = (mode_ == OverlayMode::ExpandedF7) ? 260.0f : 172.0f;
                spawn_confetti(cx, cy, payday ? 36 : 24, payday);
                push_feedback_cue_locked(payday ? UiFeedbackCueKind::FillPayday : UiFeedbackCueKind::FillSuccess,
                                         payday ? 0.9f : 0.6f);

                std::string tmsg = format_receipt_label(rec, last_receipt_.instrument);
                if (std::abs(rec.realized_pnl) > 0.004)
                    tmsg += " (" + ui::fmt_money(rec.realized_pnl, true) + ")";
                toast_text_ = std::move(tmsg);
                toast_is_error_ = false;
                toast_total_sec_ = 3.2f;
                toast_remaining_sec_ = 3.2f;
            } else {
                last_receipt_.is_error = true;
                last_receipt_.title = "Order rejected";
                last_receipt_.footer_note = rec.error.empty() ? "Order rejected by BuckMe." : rec.error;
                reject_shake_t_ = 0.45f;
                push_feedback_cue_locked(UiFeedbackCueKind::OrderRejected, 0.75f);
                toast_text_ = last_receipt_.footer_note;
                toast_is_error_ = true;
                toast_total_sec_ = 4.0f;
                toast_remaining_sec_ = 4.0f;
            }
        } else {
            // Untracked receipt (e.g., quick close from Live HUD or external command)
            if (rec.ok) {
                const bool payday = rec.realized_pnl >= 250.0;
                if (rec.realized_pnl > 1.0) {
                    const float cx = (mode_ == OverlayMode::ExpandedF7) ? 596.0f : 196.0f;
                    const float cy = (mode_ == OverlayMode::ExpandedF7) ? 260.0f : 220.0f;
                    spawn_confetti(cx, cy, payday ? 32 : 18, payday);
                }
                push_feedback_cue_locked(payday ? UiFeedbackCueKind::FillPayday : UiFeedbackCueKind::FillSuccess, 0.6f);
                std::string tmsg = format_receipt_label(rec, rec.symbol);
                if (std::abs(rec.realized_pnl) > 0.004)
                    tmsg += " " + ui::fmt_money(rec.realized_pnl, true);
                toast_text_ = std::move(tmsg);
                toast_is_error_ = false;
                toast_total_sec_ = 3.0f;
                toast_remaining_sec_ = 3.0f;
            } else if (!rec.error.empty()) {
                push_feedback_cue_locked(UiFeedbackCueKind::OrderRejected, 0.7f);
                toast_text_ = rec.error;
                toast_is_error_ = true;
                toast_total_sec_ = 3.8f;
                toast_remaining_sec_ = 3.8f;
            }
        }
    }
}

void HoodwinkOverlay::step_animations_locked(const UiSnapshot& snap, float dt)
{
    anim_time_sec_ += dt;
    last_dt_ = dt;

    // Track real_seconds delta from snapshot for deterministic breaking fade support
    double snap_real_dt = 0.0;
    if (prev_snap_real_sec_ >= 0.0 && snap.real_seconds >= prev_snap_real_sec_) {
        snap_real_dt = snap.real_seconds - prev_snap_real_sec_;
    }
    prev_snap_real_sec_ = snap.real_seconds;

    if (breaking_seen_id_ != 0 && !snap.player_context.game_paused) {
        const double step_sec = std::max(static_cast<double>(dt), snap_real_dt);
        breaking_elapsed_sec_ += step_sec;
        if (breaking_seen_real_sec_ >= 0.0) {
            const double snap_elapsed = std::max(0.0, snap.real_seconds - breaking_seen_real_sec_);
            breaking_elapsed_sec_ = std::max(breaking_elapsed_sec_, snap_elapsed);
        }
    }

    overlay_open_t_ = std::min(1.0f, overlay_open_t_ + dt / 0.22f);
    screen_trans_t_ = std::min(1.0f, screen_trans_t_ + dt / 0.18f);
    breaking_slide_t_ = std::min(1.0f, breaking_slide_t_ + dt / 0.28f);
    receipt_anim_t_ = std::min(1.0f, receipt_anim_t_ + dt / 0.48f);

    const float pop_target = preview_symbol_.empty() ? 0.0f : 1.0f;
    f7_popover_t_ = ui::anim::damp(f7_popover_t_, pop_target, 18.0f, dt);

    if (quote_updated_flash_ > 0.0f) quote_updated_flash_ = std::max(0.0f, quote_updated_flash_ - dt);
    if (reject_shake_t_ > 0.0f)      reject_shake_t_ = std::max(0.0f, reject_shake_t_ - dt);
    if (breaking_shake_t_ > 0.0f)    breaking_shake_t_ = std::max(0.0f, breaking_shake_t_ - dt);
    if (fib_spike_flash_ > 0.0f)     fib_spike_flash_ = std::max(0.0f, fib_spike_flash_ - dt);
    if (toast_remaining_sec_ > 0.0f) {
        toast_remaining_sec_ = std::max(0.0f, toast_remaining_sec_ - dt);
        if (toast_remaining_sec_ <= 0.0f)
            toast_text_.clear();
    }

    if (order_submitting_) {
        order_submit_elapsed_ += dt;
        if (order_submit_elapsed_ > 3.5f) {
            order_submitting_ = false;
            pending_client_order_id_ = 0;
        }
    }

    // Live market heartbeat: detect price tick flashes
    for (const auto& t : snap.tickers) {
        auto it = prev_ticker_prices_.find(t.symbol);
        if (it != prev_ticker_prices_.end()) {
            const double diff = t.price - it->second;
            if (std::abs(diff) > 0.004) {
                ticker_flash_[t.symbol] = (diff > 0.0) ? 1.0f : -1.0f;
            }
            it->second = t.price;
        } else {
            prev_ticker_prices_.emplace(t.symbol, t.price);
        }
    }
    const float flash_decay = dt / 0.70f;
    for (auto& kv : ticker_flash_) {
        float& val = kv.second;
        if (val > 0.0f)      val = std::max(0.0f, val - flash_decay);
        else if (val < 0.0f) val = std::min(0.0f, val + flash_decay);
    }

    // Rolling hero numbers
    if (!rolling_init_) {
        rolling_equity_ = snap.total_equity;
        rolling_pnl_ = snap.unrealized_pnl;
        rolling_init_ = true;
    } else {
        rolling_equity_ = ui::anim::damp_d(rolling_equity_, snap.total_equity, 9.0, dt);
        rolling_pnl_ = ui::anim::damp_d(rolling_pnl_, snap.unrealized_pnl, 9.0, dt);
    }

    // FIB escalation pulse
    if (snap.fib_tier > last_fib_tier_seen_) {
        fib_spike_flash_ = 1.4f;
        push_feedback_cue_locked(UiFeedbackCueKind::FibSpike, 0.8f);
    }
    last_fib_tier_seen_ = snap.fib_tier;

    // Bankrupt / Low-cash stamp slam animation
    const bool is_bankrupt = (snap.total_equity < 150.0 &&
                              snap.option_positions.empty() &&
                              snap.share_positions.empty());
    const bool is_low_cash = !is_bankrupt && (snap.cash_available < 250.0);
    if (is_bankrupt && !was_bankrupt_) {
        bankrupt_stamp_t_ = 0.01f;
        was_bankrupt_ = true;
        reject_shake_t_ = 0.45f;
        push_feedback_cue_locked(UiFeedbackCueKind::OrderRejected, 0.9f);
    } else if (!is_bankrupt) {
        was_bankrupt_ = false;
    }
    if (is_bankrupt || is_low_cash) {
        bankrupt_stamp_t_ = std::min(1.0f, bankrupt_stamp_t_ + dt / 0.42f);
    } else {
        bankrupt_stamp_t_ = 0.0f;
    }

    // Onboarding Apple-eased & SwiftUI-spring animations
    onboard_step_enter_t_ = std::min(1.0f, onboard_step_enter_t_ + dt / 0.36f);
    onboard_prog_fill_ = ui::anim::damp(onboard_prog_fill_, static_cast<float>(onboard_step_), 12.0f, dt);
    onboard_sim_t_ = std::min(1.0f, onboard_sim_t_ + dt / 0.55f);
    const double ron_tgt = (onboard_sim_phase_ == 1) ? 40.48 : (onboard_sim_phase_ == 2 ? 46.95 : 48.20);
    const double ltd_tgt = (onboard_sim_phase_ == 1) ? 68.38 : (onboard_sim_phase_ == 2 ? 65.10 : 62.50);
    onboard_ron_disp_ = ui::anim::damp_d(onboard_ron_disp_, ron_tgt, 9.0, dt);
    onboard_ltd_disp_ = ui::anim::damp_d(onboard_ltd_disp_, ltd_tgt, 9.0, dt);

    onboard_opt_pill_x_ = ui::anim::apple_spring_step(
        onboard_opt_pill_x_, static_cast<float>(onboard_opt_mode_),
        onboard_opt_pill_vel_, 0.30f, 0.78f, dt);
    onboard_heat_pill_x_ = ui::anim::apple_spring_step(
        onboard_heat_pill_x_, static_cast<float>(onboard_heat_preset_),
        onboard_heat_pill_vel_, 0.32f, 0.78f, dt);
    onboard_burst_t_ = std::min(1.0f, onboard_burst_t_ + dt / 0.48f);
    onboard_heat_stars_t_ = std::min(1.0f, onboard_heat_stars_t_ + dt / 0.55f);
    onboard_quiz_pop_t_ = std::min(1.0f, onboard_quiz_pop_t_ + dt / 0.36f);
    onboard_hustle_pop_t_ = std::min(1.0f, onboard_hustle_pop_t_ + dt / 0.32f);
    for (float& wp : onboard_wl_pop_)
        wp = std::min(1.0f, wp + dt / 0.30f);
    onboard_slider_scale_ = ui::anim::damp(onboard_slider_scale_, 1.0f, 14.0f, dt);
    qty_slider_knob_scale_ = ui::anim::damp(qty_slider_knob_scale_, 1.0f, 14.0f, dt);

    const float flip_target = onboard_card_flipped_ ? 1.0f : 0.0f;
    if (onboard_card_flip_t_ < flip_target)
        onboard_card_flip_t_ = std::min(flip_target, onboard_card_flip_t_ + dt / 0.44f);
    else if (onboard_card_flip_t_ > flip_target)
        onboard_card_flip_t_ = std::max(flip_target, onboard_card_flip_t_ - dt / 0.44f);
    onboard_reveal_t_ = ui::anim::damp(onboard_reveal_t_, flip_target, 9.0f, dt);

    onboard_marquee_x_ += dt * 24.0f;
    if (onboard_marquee_x_ >= 768.0f)
        onboard_marquee_x_ -= 768.0f;

    // Smooth pixel list scrolling
    markets_scroll_px_ = ui::anim::damp(markets_scroll_px_, static_cast<float>(markets_scroll_) * 58.0f, 16.0f, dt);
    phone_places_scroll_px_ = ui::anim::damp(phone_places_scroll_px_, static_cast<float>(phone_places_scroll_) * 58.0f, 16.0f, dt);
    targets_sheet_scroll_px_ = ui::anim::damp(targets_sheet_scroll_px_, static_cast<float>(targets_sheet_scroll_) * 62.0f, 16.0f, dt);
    feed_scroll_px_ = ui::anim::damp(feed_scroll_px_, static_cast<float>(feed_scroll_) * 140.0f, 16.0f, dt);
    portfolio_scroll_px_ = ui::anim::damp(portfolio_scroll_px_, static_cast<float>(portfolio_scroll_) * 120.0f, 16.0f, dt);
    history_scroll_px_ = ui::anim::damp(history_scroll_px_, static_cast<float>(history_scroll_) * 98.0f, 16.0f, dt);
    f7_markets_scroll_px_ = ui::anim::damp(f7_markets_scroll_px_, static_cast<float>(f7_markets_scroll_) * 57.0f, 16.0f, dt);
    f7_feed_scroll_px_ = ui::anim::damp(f7_feed_scroll_px_, static_cast<float>(f7_feed_scroll_) * 144.0f, 16.0f, dt);
    f7_targets_list_scroll_px_ = ui::anim::damp(f7_targets_list_scroll_px_, static_cast<float>(f7_targets_list_scroll_) * 60.0f, 16.0f, dt);
    f7_targets_site_scroll_px_ = ui::anim::damp(f7_targets_site_scroll_px_, static_cast<float>(f7_targets_site_scroll_) * 58.0f, 16.0f, dt);

    // Step confetti particles
    for (auto& p : particles_) {
        p.x += p.vx * dt;
        p.y += p.vy * dt;
        p.vy += 380.0f * dt;
        p.vx *= std::pow(0.92f, dt * 60.0f);
        p.life -= dt;
    }
    particles_.erase(
        std::remove_if(particles_.begin(), particles_.end(), [](const UiParticle& p) { return p.life <= 0.0f; }),
        particles_.end());
}

// ============================================================================
// Multi-Method Scrolling Helpers (Touch-Drag, ▲/▼ Buttons, Interactive Track)
// ============================================================================
void HoodwinkOverlay::update_list_drag(LayoutCtx& ui, int32_t target_id,
                                       float x, float y, float w, float h,
                                       float row_step_px, int32_t& scroll_var, int32_t max_scroll)
{
    if (ui.hovered(x, y, w, h) && std::abs(ui.input.wheel_delta) > 0.01f) {
        scroll_var += (ui.input.wheel_delta < 0.0f) ? 2 : -2;
    }

    if (ui.input.mouse_pressed && ui.hovered(x, y, w, h)) {
        mouse_drag_active_ = true;
        mouse_drag_moved_ = false;
        active_drag_target_ = target_id;
        drag_start_y_ = ui.local_my();
        drag_last_y_ = drag_start_y_;
        drag_accum_y_ = 0.0f;
    }

    if (mouse_drag_active_ && active_drag_target_ == target_id) {
        if (ui.input.mouse_down) {
            const float cy = ui.local_my();
            if (std::abs(cy - drag_start_y_) > 6.0f) {
                mouse_drag_moved_ = true;
            }
            if (mouse_drag_moved_) {
                drag_accum_y_ += (drag_last_y_ - cy);
                const float step = std::max(24.0f, row_step_px * 0.72f);
                while (drag_accum_y_ >= step) {
                    ++scroll_var;
                    drag_accum_y_ -= step;
                }
                while (drag_accum_y_ <= -step) {
                    --scroll_var;
                    drag_accum_y_ += step;
                }
            }
            drag_last_y_ = cy;
        }
        if (ui.input.mouse_released || !ui.input.mouse_down) {
            if (mouse_drag_moved_) {
                ui.suppress_list_click = true;
            }
            mouse_drag_active_ = false;
            mouse_drag_moved_ = false;
            active_drag_target_ = 0;
        }
    }

    scroll_var = std::clamp(scroll_var, 0, std::max(0, max_scroll));
}

bool HoodwinkOverlay::draw_scroll_controls(LayoutCtx& ui, float btn_x, float btn_y,
                                           int32_t& scroll_var, int32_t max_scroll, int32_t step)
{
    if (max_scroll <= 0)
        return false;
    bool changed = false;
    const bool can_up = scroll_var > 0;
    const bool can_dn = scroll_var < max_scroll;

    const bool up_hov = can_up && ui.hovered(btn_x, btn_y, 26.0f, 24.0f);
    ui.rect(btn_x, btn_y, 26.0f, 24.0f, up_hov ? ui::kHover : ui::kRaised, 6.0f);
    ui.icon_chevron_up(btn_x + 13.0f, btn_y + 12.0f, can_up ? ui::kWhite : ui::kDim);
    if (can_up && ui.clicked(btn_x, btn_y, 26.0f, 24.0f)) {
        scroll_var = std::max(0, scroll_var - step);
        changed = true;
    }

    const float dn_x = btn_x + 30.0f;
    const bool dn_hov = can_dn && ui.hovered(dn_x, btn_y, 26.0f, 24.0f);
    ui.rect(dn_x, btn_y, 26.0f, 24.0f, dn_hov ? ui::kHover : ui::kRaised, 6.0f);
    ui.icon_chevron_down(dn_x + 13.0f, btn_y + 12.0f, can_dn ? ui::kWhite : ui::kDim);
    if (can_dn && ui.clicked(dn_x, btn_y, 26.0f, 24.0f)) {
        scroll_var = std::min(max_scroll, scroll_var + step);
        changed = true;
    }
    return changed;
}

void HoodwinkOverlay::draw_scrollbar_interactive(LayoutCtx& ui, float track_x, float track_y, float track_h,
                                                 int32_t visible_rows, int32_t total_rows,
                                                 int32_t& scroll_var, int32_t max_scroll)
{
    if (max_scroll <= 0 || total_rows <= 0)
        return;
    const float thumb_h = std::max(36.0f, track_h * (static_cast<float>(visible_rows) / static_cast<float>(total_rows)));
    const float usable = std::max(1.0f, track_h - thumb_h);
    const float thumb_y = track_y + usable * (static_cast<float>(scroll_var) / static_cast<float>(max_scroll));

    const bool hov = ui.hovered(track_x - 6.0f, track_y, 16.0f, track_h);
    ui.rect(track_x, track_y, 4.0f, track_h, ui::kLine.with_alpha(0.45f), 2.0f);
    ui.rect(track_x, thumb_y, 4.0f, thumb_h, hov ? ui::kMint : ui::kMist.with_alpha(0.70f), 2.0f);

    if (hov && (ui.input.mouse_pressed || ui.input.mouse_down)) {
        const float rel = std::clamp((ui.local_my() - track_y - thumb_h * 0.5f) / usable, 0.0f, 1.0f);
        scroll_var = std::clamp(static_cast<int32_t>(std::round(rel * static_cast<float>(max_scroll))), 0, max_scroll);
        ui.suppress_list_click = true;
    }
}

// ============================================================================
// Main Render Dispatcher (Responsive High-DPI / Aspect-Aware Scaling)
// ============================================================================
void HoodwinkOverlay::render(const vise_draw_api_v1& draw,
                             HoodwinkEngine& engine,
                             const OverlayInputState* override_input)
{
    auto snap = engine.snapshot();
    if (!snap)
        return;

    const bool is_live_mouse = (override_input == nullptr);
    OverlayInputState input = override_input ? *override_input : poll_win32_input(draw);
    std::lock_guard<std::mutex> lock(state_mutex_);

    if (gpu_release_requested_) {
        gpu_release_requested_ = false;
        logos_.release_gpu(&draw);
        return;
    }

    const uint64_t now_ms = monotonic_ms();
    float dt = 0.016f;
    if (last_render_ms_ > 0 && now_ms >= last_render_ms_) {
        const uint64_t delta_ms = now_ms - last_render_ms_;
        dt = std::clamp(static_cast<float>(delta_ms) * 0.001f, 0.001f, 0.05f);
    }
    last_render_ms_ = now_ms;

    if (is_live_mouse) {
        if (std::abs(pending_wheel_delta_) > 0.001f) {
            input.wheel_delta += pending_wheel_delta_;
            pending_wheel_delta_ = 0.0f;
        }
        poll_keyboard_hotkeys_locked(now_ms);
        poll_gamepad_locked(now_ms);
        if (input.mouse_pressed) {
            gamepad_mode_ = false;
            keyboard_focus_visible_ = false;
        }
    }

    // When Hoodwink Phone is rendering directly onto Lucia/Jason's held 3D phone glass
    // via D3D12 CopyTextureRegion, keep the external D3D11 overlay completely clear!
    if (is_live_mouse && mode_ == OverlayMode::Phone && in_hand_3d_active_) {
        return;
    }

    poll_order_receipts_locked(*snap);
    step_animations_locked(*snap, dt);
    process_nav_actions_locked(*snap, engine);

    // For single-frame offline preview renders & headless unit tests, snap entrance animations
    // so snapshots render at crisp full opacity and settled scroll coordinates.
    if (!is_live_mouse) {
        overlay_open_t_ = 1.0f;
        screen_trans_t_ = 1.0f;
        f7_popover_t_ = preview_symbol_.empty() ? 0.0f : 1.0f;
        breaking_slide_t_ = 1.0f;
        rolling_equity_ = snap->total_equity;
        rolling_pnl_ = snap->unrealized_pnl;
        rolling_init_ = true;
        live_pos_y_init_ = false;
        markets_scroll_px_ = static_cast<float>(markets_scroll_) * 58.0f;
        feed_scroll_px_ = static_cast<float>(feed_scroll_) * 140.0f;
        f7_markets_scroll_px_ = static_cast<float>(f7_markets_scroll_) * 57.0f;
        f7_feed_scroll_px_ = static_cast<float>(f7_feed_scroll_) * 144.0f;
        tf_pill_init_ = false;
        strat_pill_init_ = false;
        shares_pill_init_ = false;
        f7_tab_pill_init_ = false;
        tab_ind_init_ = false;
    }

    // Live HUD cursor guard: never let gunshots click "Close position" when cursor is hidden
    // (unless the QA Test Lab menu is intentionally open for clicking test actions).
    if (is_live_mouse && mode_ == OverlayMode::Hidden && !test_lab_open_) {
#ifdef _WIN32
        CURSORINFO ci{};
        ci.cbSize = sizeof(ci);
        if (!GetCursorInfo(&ci) || (ci.flags & CURSOR_SHOWING) == 0) {
            input.mouse_down = false;
            input.mouse_pressed = false;
            input.mouse_released = false;
            input.wheel_delta = 0.0f;
        }
#endif
    }

    const float vw = draw.viewport_width > 1.0f ? draw.viewport_width : 1920.0f;
    const float vh = draw.viewport_height > 1.0f ? draw.viewport_height : 1080.0f;

    auto draw_in_game_cursor_if_hidden = [&]() {
#ifdef _WIN32
        if (!is_live_mouse || gamepad_mode_ || !draw.draw_rect || !draw.draw_rect_outline)
            return;
        CURSORINFO ci{};
        ci.cbSize = sizeof(ci);
        if (GetCursorInfo(&ci) && (ci.flags & CURSOR_SHOWING) != 0)
            return;
        if (input.mouse_x < 0.0f || input.mouse_y < 0.0f || input.mouse_x > vw || input.mouse_y > vh)
            return;
        const float r = 6.5f;
        draw.draw_rect(draw.ctx, input.mouse_x - r - 1.5f, input.mouse_y - r - 1.5f,
                       (r + 1.5f) * 2.0f, (r + 1.5f) * 2.0f, 0.03f, 0.04f, 0.05f, 0.80f, r + 1.5f);
        draw.draw_rect(draw.ctx, input.mouse_x - r, input.mouse_y - r,
                       r * 2.0f, r * 2.0f, 0.96f, 0.965f, 0.973f, 0.95f, r);
        draw.draw_rect(draw.ctx, input.mouse_x - 2.5f, input.mouse_y - 2.5f,
                       5.0f, 5.0f, 0.27f, 0.92f, 0.69f, 1.0f, 2.5f);
#endif
    };

    if (mode_ == OverlayMode::Hidden) {
        if (live_hud_enabled_) {
            const float hud_scale = std::clamp(std::min(vh / 920.0f, vw / 1600.0f), 0.90f, 1.85f);
            last_render_scale_ = hud_scale;
            const float hud_w = 352.0f * hud_scale;
            LayoutCtx ui{draw, input, std::max(16.0f, vw - hud_w - 24.0f * hud_scale),
                         24.0f * hud_scale, hud_scale, false, is_live_mouse, false, 1.0f};
            render_live_hud(ui, *snap, engine);
        }
        render_desk_sms_bubble(draw, input, vw, vh, is_live_mouse);
        if (test_lab_open_) {
            render_test_lab(draw, input, vw, vh, *snap, engine, is_live_mouse);
            draw_in_game_cursor_if_hidden();
        }
        return;
    }

    const float open_e = ui::anim::ease_out_cubic(overlay_open_t_);

    if (mode_ == OverlayMode::Phone) {
        // Focused App Takeover: on real game/desktop viewports (vw >= 640), dim the blurred
        // background (including the inactive 3D home-screen phone) and center Hoodwink cleanly
        // so there are never two competing phones side-by-side.
        const bool is_full_viewport = (vw >= 640.0f);
        if (is_full_viewport && draw.draw_rect) {
            draw.draw_rect(draw.ctx, 0.0f, 0.0f, vw, vh, 0.012f, 0.015f, 0.022f, 0.72f * open_e, 0.0f);
        }

        const bool portrait = vw < vh;
        const float max_w_ratio = portrait ? 0.90f : 0.44f;
        const float reserve_h = (is_full_viewport && !portrait) ? 62.0f : 36.0f;
        const float s = std::clamp(
            std::min(((vh - reserve_h) * 0.88f) / 810.0f, ((vw - 36.0f) * max_w_ratio) / 392.0f),
            0.65f, 1.90f);
        const float pw = 392.0f * s;
        const float ph = 810.0f * s;
        const float ox = (vw - pw) * 0.5f;
        const float oy = std::max(16.0f, (vh - ph) * 0.5f - (is_full_viewport && !portrait ? 10.0f * s : 0.0f));

        last_render_scale_ = s;
        const float slide_y = (1.0f - open_e) * 32.0f * s;
        const float shake_x = ui::anim::shake_offset(reject_shake_t_, 8.0f) * s;
        const float px = ox + shake_x;
        const float py = oy + slide_y;

        // Soft multi-layer ambient drop shadow behind the focused phone shell
        if (is_full_viewport && draw.draw_rect) {
            draw.draw_rect(draw.ctx, px - 14.0f * s, py - 8.0f * s, pw + 28.0f * s, ph + 26.0f * s,
                           0.0f, 0.0f, 0.0f, 0.24f * open_e, 46.0f * s);
            draw.draw_rect(draw.ctx, px - 6.0f * s, py - 3.0f * s, pw + 12.0f * s, ph + 12.0f * s,
                           0.0f, 0.0f, 0.0f, 0.34f * open_e, 40.0f * s);
        }

        LayoutCtx ui{draw, input, px, py, s, false, is_live_mouse, false, open_e};
        render_phone(ui, *snap, engine);

        // Subtle bottom control hint strip beneath the focused phone on wide game viewports
        if (is_full_viewport && !portrait && (py + ph + 26.0f * s) <= vh) {
            const float hy = py + ph + 10.0f * s;
            const std::string hint = gamepad_mode_
                ? "B  Close   ·   Y  Full Terminal   ·   LB / RB  Tabs"
                : "Esc / F6  Close   ·   F7  Full Terminal   ·   Q / E  Tabs";
            const float font_px = std::clamp(12.5f * s, 11.0f, 18.0f);
            if (draw.draw_text_px) {
                float tw = 0.0f, th = 0.0f;
                if (draw.measure_text_px) {
                    draw.measure_text_px(draw.ctx, vise_str_view_t{hint.data(), hint.size()},
                                         font_px, VISE_TEXT_WEIGHT_SEMIBOLD, &tw, &th);
                } else {
                    tw = static_cast<float>(hint.size()) * font_px * 0.52f;
                }
                const float hx = std::max(16.0f, (vw - tw) * 0.5f);
                draw.draw_text_px(draw.ctx, hx, hy, vise_str_view_t{hint.data(), hint.size()},
                                  font_px, VISE_TEXT_WEIGHT_SEMIBOLD,
                                  0.62f, 0.67f, 0.74f, 0.85f * open_e, VISE_TEXT_ALIGN_LEFT);
            }
        }

        draw_in_game_cursor_if_hidden();
        return;
    }

    if (mode_ == OverlayMode::ExpandedF7) {
        if (draw.draw_rect) {
            draw.draw_rect(draw.ctx, 0.0f, 0.0f, vw, vh, 0.015f, 0.018f, 0.025f, 0.58f * open_e, 0.0f);
        }
        const float sw = ((vw - 40.0f) * 0.92f) / 1192.0f;
        const float sh = ((vh - 40.0f) * 0.90f) / 748.0f;
        const float base_s = std::clamp(std::min(sw, sh), 0.55f, 1.90f);
        last_render_scale_ = base_s;
        const float anim_s = base_s * (0.95f + 0.05f * open_e);
        const float fw = 1192.0f * anim_s;
        const float fh = 748.0f * anim_s;
        const float ox = (vw - fw) * 0.5f;
        const float oy = (vh - fh) * 0.5f;
        LayoutCtx ui{draw, input, ox, oy, anim_s, false, is_live_mouse, false, open_e};
        render_f7(ui, *snap, engine);
        draw_in_game_cursor_if_hidden();
    }
}

void HoodwinkOverlay::render_3d_phone_frame(const vise_draw_api_v1& d2d_draw,
                                            HoodwinkEngine& engine)
{
    auto snap = engine.snapshot();
    if (!snap)
        return;

    std::lock_guard<std::mutex> lock(state_mutex_);
    if (mode_ != OverlayMode::Phone)
        return;

    const uint64_t now_ms = monotonic_ms();
    float dt = 0.016f;
    if (last_render_ms_ > 0 && now_ms >= last_render_ms_) {
        const uint64_t delta_ms = now_ms - last_render_ms_;
        dt = std::clamp(static_cast<float>(delta_ms) * 0.001f, 0.001f, 0.05f);
    }
    last_render_ms_ = now_ms;

    // Keep controller/keyboard navigation responsive even if external D3D11 overlay is off
    poll_keyboard_hotkeys_locked(now_ms);
    poll_gamepad_locked(now_ms);
    poll_order_receipts_locked(*snap);
    step_animations_locked(*snap, dt);
    process_nav_actions_locked(*snap, engine);
    if (mode_ != OverlayMode::Phone)
        return;

    const float vw = d2d_draw.viewport_width > 1.0f ? d2d_draw.viewport_width : 512.0f;
    const float vh = d2d_draw.viewport_height > 1.0f ? d2d_draw.viewport_height : 1024.0f;

    // Inset 16px top/bottom inside the 512x1024 RT so GTA VI's physical rounded 3D phone
    // bezel corners never clip our status bar or bottom tab icons.
    constexpr float kSafePadY = 16.0f;
    const float s = std::min((vh - kSafePadY * 2.0f) / 810.0f, (vw - 16.0f) / 392.0f);
    const float pw = 392.0f * s;
    const float ph = 810.0f * s;
    const float ox = (vw - pw) * 0.5f;
    const float oy = (vh - ph) * 0.5f;

    // Ensure selection highlight rings are always visible on the controller-driven 3D glass.
    const bool prev_kb_focus = keyboard_focus_visible_;
    keyboard_focus_visible_ = true;
    in_hand_3d_pass_ = true;
    last_3d_snap_rev_ = snap->revision;

    OverlayInputState no_mouse{};
    LayoutCtx ui{d2d_draw, no_mouse, ox, oy, s, false, true, false, 1.0f};
    render_phone(ui, *snap, engine);

    in_hand_3d_pass_ = false;
    keyboard_focus_visible_ = prev_kb_focus;
}

// ============================================================================
// Shared Visual Primitives
// ============================================================================
const UiTickerView* HoodwinkOverlay::find_ticker(const UiSnapshot& snap, std::string_view sym) const
{
    for (const auto& t : snap.tickers) {
        if (t.symbol == sym)
            return &t;
    }
    return snap.tickers.empty() ? nullptr : &snap.tickers.front();
}

void HoodwinkOverlay::draw_brand_mark(LayoutCtx& ui, float x, float y, float height, float alpha)
{
    const float ea = ui.eff_alpha(alpha);
    if (ea <= 0.001f)
        return;
    float aspect = 242.0f / 168.348f;
    if (const RgbaImage* img = logos_.find_image("HOODWINK"); img && img->height > 0) {
        aspect = static_cast<float>(img->width) / static_cast<float>(img->height);
    }
    const float w = height * aspect;
    if (logos_.draw_logo(ui.draw, "HOODWINK", ui.sx(x), ui.sy(y), ui.sv(w), ui.sv(height), ea)) {
        return;
    }
    const float th = std::max(2.2f, height * 0.16f);
    const ui::Color mc = ui::kMint.with_alpha(alpha);
    ui.line(x + w * 0.08f, y + height * 0.30f, x + w * 0.18f, y + height * 0.90f, mc, th);
    ui.line(x + w * 0.18f, y + height * 0.90f, x + w * 0.45f, y + height * 0.32f, mc, th);
    ui.line(x + w * 0.45f, y + height * 0.32f, x + w * 0.56f, y + height * 0.90f, mc, th);
    ui.line(x + w * 0.56f, y + height * 0.90f, x + w * 0.88f, y + height * 0.16f, mc, th);
    ui.line(x + w * 0.68f, y + height * 0.22f, x + w * 0.92f, y + height * 0.08f, mc, th);
    ui.line(x + w * 0.92f, y + height * 0.08f, x + w * 0.90f, y + height * 0.48f, mc, th);
}

std::string HoodwinkOverlay::wordmark_key_for_symbol(std::string_view symbol, bool dark_ink) const
{
    if (symbol.empty())
        return {};
    std::string sym(symbol);
    for (char& c : sym)
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));

    std::string key;
    if (sym == "BUCK" || sym == "BKM") key = "WM_BKM";
    else if (sym == "GEN")  key = "WM_BOX";
    else if (sym == "RYDE") key = "WM_RME";
    else if (sym == "DAC")  key = "WM_VIC";
    else if (sym == "MZB")  key = "WM_LMB";
    else                    key = "WM_" + sym;

    if (dark_ink) {
        const std::string dark_key = key + "_DARK";
        if (logos_.has_image(dark_key))
            return dark_key;
    }
    return logos_.has_image(key) ? key : std::string{};
}

float HoodwinkOverlay::draw_wordmark(LayoutCtx& ui, std::string_view symbol,
                                     float x, float y, float height, float max_width,
                                     float alpha, bool dark_ink)
{
    const std::string key = wordmark_key_for_symbol(symbol, dark_ink);
    if (key.empty() || height <= 1.0f || max_width <= 1.0f)
        return 0.0f;
    const RgbaImage* img = logos_.find_image(key);
    if (!img || !img->valid())
        return 0.0f;

    const float aspect = static_cast<float>(img->width) / static_cast<float>(img->height);
    float draw_h = height;
    float draw_w = draw_h * aspect;
    if (draw_w > max_width) {
        draw_w = max_width;
        draw_h = draw_w / std::max(0.1f, aspect);
    }
    const float draw_y = y + (height - draw_h) * 0.5f;
    if (!logos_.draw_logo(ui.draw, key, ui.sx(x), ui.sy(draw_y), ui.sv(draw_w), ui.sv(draw_h),
                          ui.eff_alpha(alpha), true))
        return 0.0f;
    return draw_w;
}

void HoodwinkOverlay::draw_inline_brand_headline(LayoutCtx& ui, float x, float y, float max_w,
                                                 float line_h, int max_lines,
                                                 const std::string& headline,
                                                 const std::string& symbol,
                                                 const std::string& company_name,
                                                 float font_px, uint32_t rgb_hex_col)
{
    if (headline.empty() || max_lines <= 0)
        return;
    const ui::Color col = ui::rgb_hex(rgb_hex_col);

    const std::string wm_key = wordmark_key_for_symbol(symbol);
    const RgbaImage* wm_img = !wm_key.empty() ? logos_.find_image(wm_key) : nullptr;
    const bool has_icon = !symbol.empty() && logos_.has_image(symbol);

    // Derive primary brand word from company_name (e.g. "Fleeca" from "Fleeca Bank", "RON" from "RON Oil & Fuel")
    std::string brand_first_word;
    {
        const size_t sp = company_name.find(' ');
        brand_first_word = (sp == std::string::npos) ? company_name : company_name.substr(0, sp);
    }

    auto to_upper = [](std::string_view sv) {
        std::string out(sv);
        for (char& c : out)
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        return out;
    };
    const std::string sym_up = to_upper(symbol);
    const std::string brand_up = to_upper(brand_first_word);

    struct InlineToken {
        std::string text;
        std::string suffix; // e.g. "'s" or ","
        bool use_wordmark = false;
        bool prefix_icon = false;
        float width = 0.0f;
        float wm_w = 0.0f;
        float wm_h = 0.0f;
    };

    float space_w = 0.0f, tmp_h = 0.0f;
    ui.measure_text(" ", font_px, VISE_TEXT_WEIGHT_BOLD, space_w, tmp_h);
    space_w = std::max(4.5f, space_w);

    // Split headline into whitespace-delimited tokens and tag the first brand match
    std::vector<InlineToken> tokens;
    bool brand_woven = false;
    size_t i = 0;
    while (i < headline.size()) {
        while (i < headline.size() && (headline[i] == ' ' || headline[i] == '\t' || headline[i] == '\n' || headline[i] == '\r'))
            ++i;
        if (i >= headline.size())
            break;
        size_t j = i;
        while (j < headline.size() && headline[j] != ' ' && headline[j] != '\t' && headline[j] != '\n' && headline[j] != '\r')
            ++j;

        std::string raw = headline.substr(i, j - i);
        i = j;

        InlineToken tok;
        tok.text = raw;

        if (!brand_woven && (!sym_up.empty() || !brand_up.empty())) {
            std::string_view core(raw);
            if (!core.empty() && core.front() == '$')
                core.remove_prefix(1);
            std::string suffix;
            // Strip ASCII "'s" or UTF-8 right-single-quote "\xE2\x80\x99s" or trailing punctuation
            if (core.size() >= 2 && (core.ends_with("'s") || core.ends_with("'S"))) {
                suffix = std::string(core.substr(core.size() - 2));
                core.remove_suffix(2);
            } else if (core.size() >= 4 && core.ends_with("\xE2\x80\x99s")) {
                suffix = std::string(core.substr(core.size() - 4));
                core.remove_suffix(4);
            } else if (!core.empty() && (core.back() == ',' || core.back() == ':' || core.back() == '.')) {
                suffix.push_back(core.back());
                core.remove_suffix(1);
            }

            const std::string core_up = to_upper(core);
            const bool is_match =
                (!sym_up.empty() && core_up == sym_up) ||
                (brand_up.size() >= 3u && core_up == brand_up);

            if (is_match) {
                if (wm_img && wm_img->valid()) {
                    const float aspect = static_cast<float>(wm_img->width) / static_cast<float>(wm_img->height);
                    float wh = font_px * 1.08f;
                    float ww = wh * aspect;
                    const float max_wm_w = std::min(88.0f, max_w * 0.42f);
                    if (ww > max_wm_w) {
                        ww = max_wm_w;
                        wh = ww / std::max(0.1f, aspect);
                    }
                    tok.use_wordmark = true;
                    tok.wm_w = ww;
                    tok.wm_h = wh;
                    tok.suffix = suffix;
                    float sw = 0.0f, sh = 0.0f;
                    if (!suffix.empty())
                        ui.measure_text(suffix, font_px, VISE_TEXT_WEIGHT_BOLD, sw, sh);
                    tok.width = ww + sw;
                    brand_woven = true;
                } else if (has_icon) {
                    const float ic = font_px * 0.96f;
                    float tw = 0.0f, th = 0.0f;
                    ui.measure_text(raw, font_px, VISE_TEXT_WEIGHT_BOLD, tw, th);
                    tok.prefix_icon = true;
                    tok.wm_w = ic;
                    tok.wm_h = ic;
                    tok.width = ic + 4.0f + tw;
                    brand_woven = true;
                }
            }
        }

        if (!tok.use_wordmark && !tok.prefix_icon) {
            float tw = 0.0f, th = 0.0f;
            ui.measure_text(tok.text, font_px, VISE_TEXT_WEIGHT_BOLD, tw, th);
            tok.width = tw;
        }
        tokens.push_back(std::move(tok));
    }

    if (!brand_woven) {
        ui.text_wrapped(x, y, max_w, line_h, max_lines, headline, font_px, VISE_TEXT_WEIGHT_BOLD, col);
        return;
    }

    // Greedy line layout up to max_lines
    std::vector<std::vector<size_t>> lines;
    lines.emplace_back();
    float cur_w = 0.0f;
    for (size_t idx = 0; idx < tokens.size(); ++idx) {
        const float add_w = lines.back().empty() ? tokens[idx].width : (space_w + tokens[idx].width);
        if (!lines.back().empty() && cur_w + add_w > max_w) {
            if (static_cast<int>(lines.size()) < max_lines) {
                lines.emplace_back();
                cur_w = 0.0f;
            } else {
                // Append remaining tokens on final line (trimmed on render)
                lines.back().push_back(idx);
                cur_w += add_w;
                continue;
            }
        }
        lines.back().push_back(idx);
        cur_w += lines.back().size() == 1 ? tokens[idx].width : (space_w + tokens[idx].width);
    }

    for (size_t li = 0; li < lines.size(); ++li) {
        float cx = x;
        const float ly = y + static_cast<float>(li) * line_h;
        const auto& row = lines[li];
        for (size_t ri = 0; ri < row.size(); ++ri) {
            const auto& tok = tokens[row[ri]];
            if (ri > 0)
                cx += space_w;
            const float rem = (x + max_w) - cx;
            if (rem < 12.0f)
                break;

            if (tok.use_wordmark) {
                const float wy = ly + (line_h - tok.wm_h) * 0.5f - 0.5f;
                (void)logos_.draw_logo(ui.draw, wm_key, ui.sx(cx), ui.sy(wy), ui.sv(tok.wm_w), ui.sv(tok.wm_h), ui.eff_alpha(1.0f));
                cx += tok.wm_w;
                if (!tok.suffix.empty()) {
                    float sw = 0.0f, sh = 0.0f;
                    ui.measure_text(tok.suffix, font_px, VISE_TEXT_WEIGHT_BOLD, sw, sh);
                    ui.text_in_box(cx, ly, sw + 4.0f, line_h, tok.suffix, font_px, VISE_TEXT_WEIGHT_BOLD, col, VISE_TEXT_ALIGN_LEFT);
                    cx += sw;
                }
            } else if (tok.prefix_icon) {
                const float iy = ly + (line_h - tok.wm_h) * 0.5f;
                (void)logos_.draw_logo(ui.draw, symbol, ui.sx(cx), ui.sy(iy), ui.sv(tok.wm_w), ui.sv(tok.wm_h), ui.eff_alpha(1.0f));
                cx += tok.wm_w + 4.0f;
                const std::string fit = ui.ellipsize(tok.text, std::max(10.0f, (x + max_w) - cx), font_px, VISE_TEXT_WEIGHT_BOLD);
                float tw = 0.0f, th = 0.0f;
                ui.measure_text(fit, font_px, VISE_TEXT_WEIGHT_BOLD, tw, th);
                ui.text_in_box(cx, ly, tw + 4.0f, line_h, fit, font_px, VISE_TEXT_WEIGHT_BOLD, col, VISE_TEXT_ALIGN_LEFT);
                cx += tw;
            } else {
                const bool last_row = (li + 1 == lines.size());
                const std::string disp = (last_row && tok.width > rem)
                                             ? ui.ellipsize(tok.text, rem, font_px, VISE_TEXT_WEIGHT_BOLD)
                                             : tok.text;
                ui.text_in_box(cx, ly, std::min(tok.width + 4.0f, rem + 4.0f), line_h, disp, font_px, VISE_TEXT_WEIGHT_BOLD, col, VISE_TEXT_ALIGN_LEFT);
                cx += tok.width;
            }
        }
    }
}

void HoodwinkOverlay::draw_logo_badge(LayoutCtx& ui, const std::string& symbol, const std::string& accent_hex,
                                      float x, float y, float size, float rounding, float alpha)
{
    const float ea = ui.eff_alpha(alpha);
    if (ea <= 0.001f)
        return;
    if (logos_.draw_logo(ui.draw, symbol, ui.sx(x), ui.sy(y), ui.sv(size), ui.sv(size), ea)) {
        return;
    }
    const ui::Color ac = ui::parse_hex_color(accent_hex, ui::kMint);
    const ui::Color bg{0.06f + ac.r * 0.18f, 0.07f + ac.g * 0.18f, 0.09f + ac.b * 0.18f, alpha};
    ui.rect(x, y, size, size, bg, rounding);
    ui.rect_outline(x, y, size, size, ac.with_alpha(0.32f * alpha), rounding, 1.0f);
    const std::string tag = symbol.size() > 3 ? symbol.substr(0, 3) : symbol;
    ui.text_in_box(x, y, size, size, tag, size * 0.34f, VISE_TEXT_WEIGHT_BOLD, ac.with_alpha(alpha), VISE_TEXT_ALIGN_CENTER);
}

void HoodwinkOverlay::draw_sparkline(LayoutCtx& ui, const std::vector<double>& pts,
                                     float x, float y, float w, float h, bool positive, bool flat)
{
    const ui::Color col = flat ? ui::kMist : (positive ? ui::kMint : ui::kCoral);
    if (pts.size() < 2) {
        ui.line(x, y + h * 0.5f, x + w, y + h * 0.5f, col, 1.6f);
        return;
    }
    double mn = pts.front();
    double mx = pts.front();
    for (double v : pts) {
        mn = std::min(mn, v);
        mx = std::max(mx, v);
    }
    double span = mx - mn;
    if (span < 1e-6) {
        ui.line(x, y + h * 0.5f, x + w, y + h * 0.5f, col, 1.6f);
        return;
    }
    const float pad_y = 2.0f;
    const float usable_h = std::max(2.0f, h - pad_y * 2.0f);
    const float step_x = w / static_cast<float>(pts.size() - 1);
    for (size_t i = 0; i + 1 < pts.size(); ++i) {
        const float x1 = x + step_x * static_cast<float>(i);
        const float x2 = x + step_x * static_cast<float>(i + 1);
        const float y1 = y + pad_y + usable_h * static_cast<float>(1.0 - (pts[i] - mn) / span);
        const float y2 = y + pad_y + usable_h * static_cast<float>(1.0 - (pts[i + 1] - mn) / span);
        ui.line(x1, y1, x2, y2, col, 1.65f);
    }
}

void HoodwinkOverlay::draw_area_chart(LayoutCtx& ui,
                                      const std::vector<double>& pts,
                                      double baseline,
                                      float x, float y, float w, float h,
                                      bool positive, bool flat,
                                      bool show_hit_tag,
                                      const std::string& hit_label,
                                      bool allow_scrub,
                                      double* out_scrub_val,
                                      float* out_scrub_t,
                                      bool* out_is_scrubbing,
                                      int32_t timeframe_idx)
{
    if (out_is_scrubbing)
        *out_is_scrubbing = false;

    for (int i = 1; i <= 5; ++i) {
        const float gx = x + w * (static_cast<float>(i) / 6.0f);
        ui.dashed_line(gx, y, gx, y + h, ui::kGrid, 2.5f, 5.0f, 1.0f);
    }

    if (pts.size() < 2)
        return;

    double mn = baseline > 0.0 ? baseline : pts.front();
    double mx = mn;
    for (double v : pts) {
        mn = std::min(mn, v);
        mx = std::max(mx, v);
    }
    double span = mx - mn;
    if (span < std::max(0.05, std::abs(mx) * 0.008)) {
        const double pad = std::max(0.25, std::abs(mx) * 0.02);
        mn -= pad;
        mx += pad;
        span = mx - mn;
    } else {
        mn -= span * 0.14;
        mx += span * 0.14;
        span = mx - mn;
    }

    const float pad_top = 12.0f;
    const float pad_bot = 8.0f;
    const float usable_h = std::max(10.0f, h - pad_top - pad_bot);
    auto map_y = [&](double v) -> float {
        const double norm = std::clamp((v - mn) / span, 0.0, 1.0);
        return y + pad_top + usable_h * static_cast<float>(1.0 - norm);
    };

    if (baseline > 0.0) {
        const float by = map_y(baseline);
        ui.dashed_line(x, by, x + w, by, ui::kBaseline, 3.5f, 5.0f, 1.0f);
    }

    const ui::Color stroke_col = flat ? ui::kMist : (positive ? ui::kMint : ui::kCoral);
    const float curve_w = std::max(8.0f, w - 7.0f);
    const float step_x = curve_w / static_cast<float>(pts.size() - 1);

    const float bot_y = y + h;
    if (!flat) {
        const int slices = std::clamp(static_cast<int>(curve_w / 4.0f), 24, 120);
        const float slice_w = curve_w / static_cast<float>(slices);
        for (int s = 0; s < slices; ++s) {
            const float t = (static_cast<float>(s) + 0.5f) / static_cast<float>(slices);
            const float fidx = t * static_cast<float>(pts.size() - 1);
            const size_t i0 = static_cast<size_t>(fidx);
            const size_t i1 = std::min(pts.size() - 1, i0 + 1);
            const float frac = fidx - static_cast<float>(i0);
            const double val = pts[i0] + (pts[i1] - pts[i0]) * static_cast<double>(frac);
            const float cy = map_y(val);
            const float strip_h = std::max(0.0f, bot_y - cy);
            if (strip_h > 1.0f) {
                ui.rect_grad_v(x + static_cast<float>(s) * slice_w, cy, slice_w + 0.6f, strip_h,
                               stroke_col.with_alpha(0.20f), stroke_col.with_alpha(0.0f));
            }
        }
    }

    for (size_t i = 0; i + 1 < pts.size(); ++i) {
        const float x1 = x + step_x * static_cast<float>(i);
        const float x2 = x + step_x * static_cast<float>(i + 1);
        ui.line(x1, map_y(pts[i]), x2, map_y(pts[i + 1]), stroke_col, 2.25f);
    }

    if (show_hit_tag && pts.size() >= 4) {
        size_t drop_idx = pts.size() / 2;
        double worst_drop = 0.0;
        for (size_t i = 1; i < pts.size(); ++i) {
            const double d = pts[i] - pts[i - 1];
            if (d < worst_drop) {
                worst_drop = d;
                drop_idx = i - 1;
            }
        }
        const float hx = x + step_x * static_cast<float>(drop_idx);
        const float hy = map_y(pts[drop_idx]);
        ui.circle(hx, hy, 4.0f, ui::kAmber);
        const std::string tag = hit_label.empty() ? "Catalyst" : hit_label;
        float tw = 0.0f, th = 0.0f;
        ui.measure_text(tag, 12.0f, VISE_TEXT_WEIGHT_SEMIBOLD, tw, th);
        const float pw = std::clamp(tw + 18.0f, 68.0f, 156.0f);
        const float px = std::clamp(hx - pw * 0.5f, x + 2.0f, x + w - pw - 2.0f);
        const float py = (hy + 28.0f < y + h - 4.0f) ? (hy + 10.0f) : std::max(y + 4.0f, hy - 30.0f);
        ui.rect(px, py, pw, 22.0f, ui::kAmberBg, 10.0f);
        ui.text_in_box(px, py, pw, 22.0f, ui.ellipsize(tag, pw - 10.0f, 12.0f, VISE_TEXT_WEIGHT_SEMIBOLD),
                       12.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kAmber, VISE_TEXT_ALIGN_CENTER);
    }

    // Breathing live pulse halo on chart endpoint
    const float ex = x + curve_w;
    const float ey = map_y(pts.back());
    const float pulse = 0.5f + 0.5f * std::sin(anim_time_sec_ * 3.2f);
    ui.circle(ex, ey, 6.0f + pulse * 3.8f, stroke_col.with_alpha(0.14f + 0.14f * (1.0f - pulse)));
    ui.circle(ex, ey, 4.0f, stroke_col);
    ui.circle(ex, ey, 2.0f, ui::kNight);

    const bool hover_scrub = allow_scrub && !gamepad_mode_ && ui.hovered(x, y, w, h);
    const bool forced_scrub = allow_scrub && force_scrub_ratio_ >= 0.0f && force_scrub_ratio_ <= 1.0f;
    if (hover_scrub || forced_scrub) {
        const float t = forced_scrub
                            ? force_scrub_ratio_
                            : std::clamp((ui.local_mx() - x) / curve_w, 0.0f, 1.0f);
        const float fidx = t * static_cast<float>(pts.size() - 1);
        const size_t i0 = static_cast<size_t>(fidx);
        const size_t i1 = std::min(pts.size() - 1, i0 + 1);
        const float frac = fidx - static_cast<float>(i0);
        const double sval = pts[i0] + (pts[i1] - pts[i0]) * static_cast<double>(frac);
        const float cx = x + t * curve_w;
        const float cy = map_y(sval);

        ui.line(cx, y + 6.0f, cx, y + h - 4.0f, ui::kMist.with_alpha(0.75f), 1.0f);
        ui.circle(cx, cy, 5.5f, ui::kWhite);
        ui.circle(cx, cy, 2.5f, ui::kNight);

        std::string time_str;
        char tbuf[24]{};
        if (timeframe_idx == 0) {
            const int mins_ago = std::max(0, static_cast<int>(std::round((1.0f - t) * 60.0f)));
            std::snprintf(tbuf, sizeof(tbuf), mins_ago == 0 ? "Now" : "-%dm", mins_ago);
            time_str = tbuf;
        } else if (timeframe_idx == 2) {
            const int day_i = 1 + static_cast<int>(std::round(t * 6.0f));
            std::snprintf(tbuf, sizeof(tbuf), "Day %d", day_i);
            time_str = tbuf;
        } else if (timeframe_idx == 3) {
            const int day_i = 1 + static_cast<int>(std::round(t * 29.0f));
            std::snprintf(tbuf, sizeof(tbuf), "D%d", day_i);
            time_str = tbuf;
        } else if (timeframe_idx == 4) {
            std::snprintf(tbuf, sizeof(tbuf), "%d%%", static_cast<int>(std::round(t * 100.0f)));
            time_str = tbuf;
        } else {
            const double scrub_min = 540.0 + static_cast<double>(t) * 420.0;
            const int sh = static_cast<int>(scrub_min / 60.0) % 24;
            const int sm = static_cast<int>(scrub_min) % 60;
            std::snprintf(tbuf, sizeof(tbuf), "%02d:%02d", sh, sm);
            time_str = tbuf;
        }

        const std::string val_str = ui::fmt_money(sval, false);
        float w1 = 0.0f, h1 = 0.0f, w2 = 0.0f, h2 = 0.0f;
        ui.measure_text(time_str, 12.5f, VISE_TEXT_WEIGHT_REGULAR, w1, h1);
        ui.measure_text(val_str, 12.5f, VISE_TEXT_WEIGHT_SEMIBOLD, w2, h2);
        const float pill_w = w1 + w2 + 24.0f;
        const float pill_h = 28.0f;
        float px = (cx - pill_w - 14.0f >= x) ? (cx - pill_w - 14.0f) : std::min(x + w - pill_w, cx + 14.0f);
        px = std::clamp(px, x + 2.0f, x + w - pill_w - 2.0f);
        const float py = y + 12.0f;

        ui.rect(px, py, pill_w, pill_h, ui::kRaised, 8.0f);
        ui.rect_outline(px, py, pill_w, pill_h, ui::kLine, 8.0f, 1.0f);
        ui.text_in_box(px + 8.0f, py, w1 + 4.0f, pill_h, time_str, 12.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(px + 14.0f + w1, py, w2 + 4.0f, pill_h, val_str, 12.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);

        if (out_scrub_val) *out_scrub_val = sval;
        if (out_scrub_t) *out_scrub_t = t;
        if (out_is_scrubbing) *out_is_scrubbing = true;
    }
}

void HoodwinkOverlay::draw_fib_meter(LayoutCtx& ui, double fib_heat,
                                     float x, float y, float w,
                                     float bar_w, float bar_h, float gap, float label_size)
{
    const int pct = std::clamp(static_cast<int>(std::round(fib_heat)), 0, 100);
    const ui::Color active_col = pct >= 70 ? ui::kCoral : ui::kAmber;
    const ui::Color body_col = ui::rgb_hex(0xCDD0D6);
    const float fs = std::max(12.0f, label_size);

    // Crisp miniature shield icon matching the FigCraft Market Event card
    const float sx = x + 1.0f;
    const float sy = y + 3.0f;
    ui.line(sx + 5.5f, sy, sx + 11.0f, sy + 2.2f, active_col, 1.4f);
    ui.line(sx + 11.0f, sy + 2.2f, sx + 10.2f, sy + 8.2f, active_col, 1.4f);
    ui.line(sx + 10.2f, sy + 8.2f, sx + 5.5f, sy + 12.2f, active_col, 1.4f);
    ui.line(sx + 5.5f, sy + 12.2f, sx + 0.8f, sy + 8.2f, active_col, 1.4f);
    ui.line(sx + 0.8f, sy + 8.2f, sx + 0.0f, sy + 2.2f, active_col, 1.4f);
    ui.line(sx + 0.0f, sy + 2.2f, sx + 5.5f, sy, active_col, 1.4f);
    ui.line(sx + 5.5f, sy + 3.4f, sx + 5.5f, sy + 6.8f, active_col, 1.3f);
    ui.rect(sx + 4.9f, sy + 8.3f, 1.3f, 1.3f, active_col, 0.6f);

    const std::string lbl_prefix = "FIB heat";
    const std::string pct_str = std::to_string(pct) + "%";
    float pw = 0.0f, ph = 0.0f;
    ui.measure_text(lbl_prefix, fs, VISE_TEXT_WEIGHT_SEMIBOLD, pw, ph);
    ui.text_in_box(x + 18.0f, y, pw + 4.0f, 18.0f, lbl_prefix, fs, VISE_TEXT_WEIGHT_SEMIBOLD, body_col, VISE_TEXT_ALIGN_LEFT);
    ui.text_in_box(x + 18.0f + pw + 7.0f, y, 48.0f, 18.0f, pct_str, fs, VISE_TEXT_WEIGHT_SEMIBOLD, active_col, VISE_TEXT_ALIGN_LEFT);

    constexpr int kSegs = 22;
    const int lit = std::clamp(static_cast<int>(std::round(static_cast<double>(pct) * static_cast<double>(kSegs) / 100.0)), 0, kSegs);
    const float total_w = static_cast<float>(kSegs) * bar_w + static_cast<float>(kSegs - 1) * gap;
    const float bx = x + w - total_w;
    const float by = y + (18.0f - bar_h) * 0.5f;
    for (int i = 0; i < kSegs; ++i) {
        const ui::Color sc = (i < lit) ? active_col : ui::kBarOff;
        ui.rect(bx + static_cast<float>(i) * (bar_w + gap), by, bar_w, bar_h, sc, 1.5f);
    }
}

void HoodwinkOverlay::draw_phone_status_bar(LayoutCtx& ui, const UiSnapshot& snap)
{
    const std::string clock_str = ui::fmt_game_clock(snap.game_minutes);
    ui.text_in_box(22.0f, 11.0f, 56.0f, 18.0f, clock_str, 13.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
    if (show_focus_ring()) {
        const char* hint = "A Open · B Back · LB/RB Tabs";
        if (phone_targets_sheet_open_) {
            hint = "U/D Site · A GPS · B Close";
        } else {
            switch (phone_screen_) {
            case PhoneScreen::Home:           hint = "A Open · L/R Chart · X Trades"; break;
            case PhoneScreen::Portfolio:      hint = (portfolio_subtab_ == 0)
                                                         ? "A Inspect · L/R History · X Chain"
                                                         : "A Chart · L/R Active · X Chain"; break;
            case PhoneScreen::Markets:        hint = (focus_idx_ == -1)
                                                         ? "L/R Switch · Down List · B Back"
                                                         : (phone_markets_places_mode_
                                                                ? "A GPS · L/R Filter · X Stock · B Back"
                                                                : "A Open · L/R Filter · X Places"); break;
            case PhoneScreen::TickerDetail:   hint = "A Select · L/R Chart · X Targets"; break;
            case PhoneScreen::SharesTicket:   hint = shares_sell_mode_ ? "A Next/Sell · Hold L/R · X %"
                                                                       : "A Next/Buy · X % · LT/RT Type"; break;
            case PhoneScreen::OptionsChain:   hint = "A Review · Hold L/R · X Exp · LT Type"; break;
            case PhoneScreen::ReviewOption:   hint = "A Confirm · Hold L/R · X Max"; break;
            case PhoneScreen::PositionDetail: hint = "A Confirm · L/R Opt · B Back"; break;
            case PhoneScreen::Feed:           hint = "A Open · X SMS Alert · LB/RB Tabs"; break;
            case PhoneScreen::OrderFilled:    hint = "A Continue · B Back"; break;
            case PhoneScreen::Onboarding:     hint = "A Next · L/R Adjust · X Demo"; break;
            }
        }
        ui.text_in_box(80.0f, 11.0f, 222.0f, 18.0f,
                       ui.ellipsize(hint, 220.0f, 11.0f, VISE_TEXT_WEIGHT_SEMIBOLD),
                       11.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kMint, VISE_TEXT_ALIGN_CENTER);
    }
    ui.text_in_box(306.0f, 12.0f, 30.0f, 16.0f, "5G", 12.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
    ui.rect(340.0f, 14.0f, 22.0f, 11.0f, ui::kWhite, 3.0f);
    ui.rect(365.0f, 17.0f, 2.5f, 5.0f, ui::kMist, 1.0f);
}

void HoodwinkOverlay::draw_phone_tab_bar(LayoutCtx& ui, const UiSnapshot& snap)
{
    if (in_hand_3d_pass_) {
        // Bleed tab bar seamlessly into the 3D phone's physical bottom bezel
        ui.rect(-24.0f, 746.0f, 440.0f, 92.0f, ui::kTabBar, 0.0f);
        ui.rect(-24.0f, 746.0f, 440.0f, 1.0f, ui::kLine, 0.0f);
    } else {
        // Bottom-rounded tab bar matching the 36px phone bezel (zero square bottom corner bleed)
        ui.rect(1.0f, 746.0f, 390.0f, 28.0f, ui::kTabBar, 0.0f);
        ui.rect(1.0f, 746.0f, 390.0f, 63.0f, ui::kTabBar, 35.0f);
        ui.rect(1.5f, 746.0f, 389.0f, 1.0f, ui::kLine, 0.0f);
    }

    struct TabDef {
        const char* label;
        PhoneScreen target;
        bool active;
    };
    const bool is_home = (phone_screen_ == PhoneScreen::Home);
    const bool is_markets = (phone_screen_ == PhoneScreen::Markets ||
                             phone_screen_ == PhoneScreen::TickerDetail ||
                             phone_screen_ == PhoneScreen::SharesTicket ||
                             phone_screen_ == PhoneScreen::OptionsChain ||
                             phone_screen_ == PhoneScreen::ReviewOption ||
                             phone_screen_ == PhoneScreen::OrderFilled);
    const bool is_trades = (phone_screen_ == PhoneScreen::Portfolio ||
                            phone_screen_ == PhoneScreen::PositionDetail);
    const TabDef tabs[4] = {
        {"Home", PhoneScreen::Home, is_home},
        {"Markets", PhoneScreen::Markets, is_markets},
        {"Trades", PhoneScreen::Portfolio, is_trades},
        {"Feed", PhoneScreen::Feed, phone_screen_ == PhoneScreen::Feed},
    };

    const float tab_w = 90.0f;
    const float start_x = 16.0f;
    int active_i = 0;
    for (int i = 0; i < 4; ++i) {
        if (tabs[i].active) active_i = i;
    }
    const float ind_target = start_x + static_cast<float>(active_i) * tab_w + 25.0f;
    if (!tab_ind_init_ || !ui.is_live_mouse) {
        tab_ind_x_ = ind_target;
        tab_ind_init_ = true;
    } else {
        tab_ind_x_ = ui::anim::damp(tab_ind_x_, ind_target, 18.0f, last_dt_);
    }
    ui.rect(tab_ind_x_, 747.0f, 40.0f, 2.5f, ui::kMint, 1.25f);

    // Check unread badge without deadlocking state_mutex_ (caller already holds state_mutex_)
    bool unread = false;
    for (const auto& fp : snap.feed) {
        if (fp.id > last_seen_feed_id_ &&
            (fp.category == FeedCategory::Breaking || fp.category == FeedCategory::FibWatch ||
             fp.category == FeedCategory::Recovery || fp.category == FeedCategory::UnusualFlow)) {
            unread = true;
            break;
        }
    }
    const size_t open_count = snap.option_positions.size() + snap.share_positions.size();

    for (int i = 0; i < 4; ++i) {
        const float tx = start_x + static_cast<float>(i) * tab_w;
        const bool hov = ui.hovered(tx, 748.0f, tab_w, 56.0f);
        const ui::Color icon_c = tabs[i].active ? ui::kWhite : (hov ? ui::kMist : ui::kDim);
        const ui::Color text_c = tabs[i].active ? ui::kWhite : ui::kMist;
        const float cx = tx + tab_w * 0.5f;
        const float cy = 764.0f;
        if (i == 0) ui.icon_tab_home(cx, cy, icon_c);
        else if (i == 1) ui.icon_tab_markets(cx, cy, icon_c);
        else if (i == 2) {
            ui.icon_tab_options(cx, cy, icon_c);
            if (open_count > 0) {
                const std::string badge = (open_count > 9) ? "9+" : std::to_string(open_count);
                const float bw = (badge.size() > 1) ? 20.0f : 15.0f;
                ui.rect(cx + 6.0f, cy - 11.0f, bw, 14.0f, ui::kMint, 7.0f);
                ui.text_in_box(cx + 6.0f, cy - 11.0f, bw, 14.0f, badge, 10.0f, VISE_TEXT_WEIGHT_BOLD, ui::kNight, VISE_TEXT_ALIGN_CENTER);
            }
        } else {
            ui.icon_tab_feed(cx, cy, icon_c);
            if (unread && !tabs[i].active)
                ui.circle(cx + 9.0f, cy - 7.0f, 3.2f, ui::kCoral);
        }

        ui.text_in_box(tx, 780.0f, tab_w, 18.0f, tabs[i].label, 12.5f, VISE_TEXT_WEIGHT_SEMIBOLD, text_c, VISE_TEXT_ALIGN_CENTER);

        if (ui.clicked(tx, 748.0f, tab_w, 56.0f)) {
            const int dir = (i >= active_i) ? 1 : -1;
            transition_phone_screen_locked(tabs[i].target, dir);
            push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.35f);
        }
    }
}

// ============================================================================
// Phone Container & All "After — Tells pass" Screens
// ============================================================================
void HoodwinkOverlay::render_phone(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine)
{
    const float shell_round = in_hand_3d_pass_ ? 0.0f : 36.0f;
    if (in_hand_3d_pass_) {
        ui.rect(-24.0f, -24.0f, 440.0f, 858.0f, ui::kNight, 0.0f);
        ui.push_clip(-24.0f, -24.0f, 440.0f, 858.0f);
    } else {
        ui.rect(0.0f, 0.0f, 392.0f, 810.0f, ui::kNight, 36.0f);
        ui.push_clip(0.0f, 0.0f, 392.0f, 810.0f);
    }

    draw_fib_atmosphere(ui, snap, 0.0f, 0.0f, 392.0f, 810.0f, shell_round);
    draw_phone_status_bar(ui, snap);

    const bool modal_open = phone_settings_open_ || phone_fib_sheet_open_ || phone_targets_sheet_open_;
    const float se = ui::anim::ease_out_cubic(screen_trans_t_);
    const float slide_x = (1.0f - se) * 26.0f * static_cast<float>(screen_trans_dir_);
    LayoutCtx body_ui = ui;
    body_ui.ox += slide_x * ui.scale;
    body_ui.alpha_mul *= (0.45f + 0.55f * se);
    body_ui.input_blocked = modal_open;

    switch (phone_screen_) {
    case PhoneScreen::Home:           render_phone_home(body_ui, snap, engine); break;
    case PhoneScreen::Portfolio:      render_phone_portfolio(body_ui, snap, engine); break;
    case PhoneScreen::Markets:        render_phone_markets(body_ui, snap, engine); break;
    case PhoneScreen::TickerDetail:   render_phone_ticker(body_ui, snap, engine); break;
    case PhoneScreen::SharesTicket:   render_phone_shares(body_ui, snap, engine); break;
    case PhoneScreen::OrderFilled:    render_phone_filled(body_ui, snap); break;
    case PhoneScreen::OptionsChain:   render_phone_options(body_ui, snap, engine); break;
    case PhoneScreen::ReviewOption:   render_phone_review(body_ui, snap, engine); break;
    case PhoneScreen::Feed:           render_phone_feed(body_ui, snap, engine); break;
    case PhoneScreen::Onboarding:     render_phone_onboarding(body_ui, snap, engine); break;
    case PhoneScreen::PositionDetail: render_phone_position_detail(body_ui, snap, engine); break;
    }

    if (phone_screen_ != PhoneScreen::Onboarding) {
        LayoutCtx tab_ui = ui;
        tab_ui.input_blocked = modal_open;
        draw_phone_tab_bar(tab_ui, snap);
    }

    if (phone_settings_open_) {
        render_phone_settings_sheet(ui, snap, engine);
    } else if (phone_fib_sheet_open_) {
        render_phone_fib_sheet(ui, snap, engine);
    } else if (phone_targets_sheet_open_) {
        render_phone_targets_sheet(ui, snap, engine);
    }

    draw_particles(ui);
    draw_toast_pill(ui, 196.0f, 88.0f, 352.0f);

    ui.pop_clip();
    if (!in_hand_3d_pass_) {
        ui.rect_outline(0.0f, 0.0f, 392.0f, 810.0f, ui::kLine, 36.0f, 1.25f);
    }
    const bool fib_high = (snap.fib_heat >= 70.0 || snap.fib_tier >= FibHeatTier::Scrutiny);
    if (fib_high || fib_spike_flash_ > 0.05f) {
        const float pulse = 0.58f + 0.42f * std::sin(anim_time_sec_ * 4.2f);
        const ui::Color border_col = fib_high ? ui::kCoral : ui::kAmber;
        const float border_a = (fib_high ? 0.42f * pulse : 0.0f) + std::min(0.40f, fib_spike_flash_ * 0.28f);
        ui.rect_outline(0.5f, 0.5f, 391.0f, 809.0f, border_col.with_alpha(border_a),
                        in_hand_3d_pass_ ? 24.0f : 35.5f, 1.6f);
    }
}

// ---------- After · 01 / Home & After · 07 / Chart inspection ----------
void HoodwinkOverlay::render_phone_home(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& /*engine*/)
{
    draw_brand_mark(ui, 20.0f, 58.0f, 20.0f);
    ui.text_in_box(56.0f, 54.0f, 118.0f, 28.0f, "Hoodwink", 18.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);

    // Quick Tour "?" button
    const bool q_hov = ui.hovered(154.0f, 54.0f, 26.0f, 28.0f);
    ui.rect(154.0f, 54.0f, 26.0f, 28.0f, q_hov ? ui::kHover : ui::kPlate, 8.0f);
    ui.text_in_box(154.0f, 54.0f, 26.0f, 28.0f, "?", 13.0f, VISE_TEXT_WEIGHT_BOLD, q_hov ? ui::kMint : ui::kMist, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(154.0f, 50.0f, 28.0f, 36.0f)) {
        onboard_step_ = 0;
        onboard_sim_phase_ = 0;
        onboard_quiz_ans_ = -1;
        onboard_card_flipped_ = false;
        onboard_card_flip_t_ = 0.0f;
        transition_phone_screen_locked(PhoneScreen::Onboarding, 1);
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
        return;
    }

    // Settings gear button (direct access from Home!)
    const bool s_hov = ui.hovered(184.0f, 54.0f, 26.0f, 28.0f);
    ui.rect(184.0f, 54.0f, 26.0f, 28.0f, s_hov ? ui::kHover : ui::kPlate, 8.0f);
    ui.circle(197.0f, 68.0f, 5.2f, s_hov ? ui::kWhite : ui::kMist);
    ui.circle(197.0f, 68.0f, 2.3f, s_hov ? ui::kHover : ui::kPlate);
    if (ui.clicked(184.0f, 50.0f, 28.0f, 36.0f)) {
        phone_settings_open_ = true;
        settings_focus_idx_ = 0;
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
        return;
    }

    // Dynamic FIB heat pill -> opens FIB Compliance Sheet (Clean = neutral/mint, Watchlist = amber, Scrutiny/Raid = pulsing coral)
    const int fib_pct = std::clamp(static_cast<int>(std::floor(snap.fib_heat + 1e-4)), 0, 100);
    const bool fib_clean = (snap.fib_tier == FibHeatTier::Clean);
    const bool fib_hot = (snap.fib_tier >= FibHeatTier::Scrutiny);
    const bool fib_raid = (snap.fib_tier >= FibHeatTier::HighAlert);
    const float fib_pulse = fib_hot ? (0.70f + 0.30f * std::sin(anim_time_sec_ * 5.0f)) : 1.0f;
    const ui::Color fib_bg = fib_hot ? ui::kRust : (fib_clean ? ui::kPine : ui::kAmberBg);
    const ui::Color fib_fg = fib_hot ? ui::kCoral : (fib_clean ? ui::kMint : ui::kAmber);
    const float pill_w = 90.0f;
    const float pill_x = 304.0f - pill_w;
    ui.rect(pill_x, 54.0f, pill_w, 28.0f, fib_bg.with_alpha(fib_pulse), 8.0f);
    if (fib_hot) {
        ui.rect_outline(pill_x, 54.0f, pill_w, 28.0f, ui::kCoral.with_alpha(0.55f * fib_pulse), 8.0f, 1.0f);
        logos_.draw_logo(ui.draw, fib_raid ? "WANTED_STAR" : "FIB_CCTV",
                         ui.sx(pill_x + 5.0f), ui.sy(60.0f), ui.sv(16.0f), ui.sv(16.0f), ui.eff_alpha(1.0f));
        ui.text_in_box(pill_x + 23.0f, 54.0f, pill_w - 28.0f, 28.0f, "FIB " + std::to_string(fib_pct) + "%",
                       12.0f, VISE_TEXT_WEIGHT_BOLD, fib_fg, VISE_TEXT_ALIGN_RIGHT);
    } else if (fib_clean) {
        ui.text_in_box(pill_x + 7.0f, 54.0f, 48.0f, 28.0f, "Clean", 12.0f, VISE_TEXT_WEIGHT_SEMIBOLD, fib_fg, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(pill_x + pill_w - 34.0f, 54.0f, 28.0f, 28.0f, std::to_string(fib_pct) + "%",
                       12.0f, VISE_TEXT_WEIGHT_SEMIBOLD, fib_fg, VISE_TEXT_ALIGN_RIGHT);
    } else {
        ui.text_in_box(pill_x + 7.0f, 54.0f, 50.0f, 28.0f, "FIB heat", 12.0f, VISE_TEXT_WEIGHT_REGULAR, fib_fg, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(pill_x + pill_w - 32.0f, 54.0f, 26.0f, 28.0f, std::to_string(fib_pct) + "%",
                       12.0f, VISE_TEXT_WEIGHT_SEMIBOLD, fib_fg, VISE_TEXT_ALIGN_RIGHT);
    }
    if (ui.clicked(pill_x, 48.0f, pill_w, 40.0f)) {
        phone_fib_sheet_open_ = true;
        fib_sheet_focus_idx_ = 0;
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
        return;
    }

    // Bell button -> Feed (true unread dot)
    bool unread_feed = false;
    for (const auto& fp : snap.feed) {
        if (fp.id > last_seen_feed_id_ &&
            (fp.category == FeedCategory::Breaking || fp.category == FeedCategory::FibWatch ||
             fp.category == FeedCategory::Recovery || fp.category == FeedCategory::UnusualFlow)) {
            unread_feed = true;
            break;
        }
    }
    if (ui.hovered(306.0f, 48.0f, 34.0f, 38.0f))
        ui.rect(308.0f, 50.0f, 30.0f, 34.0f, ui::kRaised, 9.0f);
    ui.icon_bell(311.0f, 56.0f, ui::kWhite, unread_feed);
    if (ui.clicked(306.0f, 48.0f, 34.0f, 38.0f)) {
        transition_phone_screen_locked(PhoneScreen::Feed, 1);
        push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.35f);
        return;
    }

    // Close X button
    if (ui.hovered(342.0f, 48.0f, 34.0f, 38.0f))
        ui.rect(344.0f, 50.0f, 30.0f, 34.0f, ui::kRaised, 9.0f);
    ui.icon_close(347.0f, 56.0f, ui::kMist);
    if (ui.clicked(342.0f, 48.0f, 34.0f, 38.0f)) {
        mode_ = OverlayMode::Hidden;
        opened_from_native_phone_ = false;
        return;
    }

    const std::vector<double> eq_pts = extract_equity_series(snap, timeframe_idx_);
    const double base_eq = eq_pts.empty() ? snap.total_equity : eq_pts.front();

    double scrub_val = snap.total_equity;
    float scrub_t = 1.0f;
    bool is_scrubbing = false;
    const bool eq_pos = (snap.total_equity - base_eq) >= -0.005;
    const bool eq_flat = std::abs(snap.total_equity - base_eq) < 0.01;
    draw_area_chart(ui, eq_pts, base_eq, 20.0f, 162.0f, 352.0f, 118.0f,
                    eq_pos, eq_flat, false, "", true, &scrub_val, &scrub_t, &is_scrubbing, timeframe_idx_);

    const double shown_eq = is_scrubbing ? scrub_val : rolling_equity_;
    const double delta = shown_eq - base_eq;
    const double delta_pct = base_eq > 1e-6 ? (delta / base_eq) * 100.0 : 0.0;
    const ui::Color delta_col = (std::abs(delta) < 0.01) ? ui::kMist : (delta >= 0.0 ? ui::kMint : ui::kCoral);

    std::string delta_suffix = std::string(" ") + ui::timeframe_delta_suffix(timeframe_idx_);
    if (is_scrubbing && timeframe_idx_ == 1) {
        const double sm = 540.0 + static_cast<double>(scrub_t) * 420.0;
        char tb[24]{};
        std::snprintf(tb, sizeof(tb), " at %02d:%02d", static_cast<int>(sm / 60.0) % 24, static_cast<int>(sm) % 60);
        delta_suffix = tb;
    }
    const std::string delta_line = ui::fmt_money(delta, true) + " (" + ui::fmt_pct(delta_pct, true) + ")" + delta_suffix;

    ui.text_in_box(20.0f, 92.0f, 250.0f, 42.0f, ui::fmt_money(shown_eq, false), 34.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
    if (snap.active_extra_spread_pct > 0.001) {
        char spbuf[32]{};
        std::snprintf(spbuf, sizeof(spbuf), "+%.1f%% FIB spread", snap.active_extra_spread_pct * 100.0);
        ui.rect(256.0f, 100.0f, 116.0f, 22.0f, ui::kRust, 7.0f);
        ui.text_in_box(256.0f, 100.0f, 116.0f, 22.0f, spbuf, 11.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kCoral, VISE_TEXT_ALIGN_CENTER);
    }
    ui.text_in_box(20.0f, 136.0f, 352.0f, 20.0f, delta_line, 14.0f, VISE_TEXT_WEIGHT_SEMIBOLD, delta_col, VISE_TEXT_ALIGN_LEFT);

    const char* ax_l = "Open";
    const char* ax_m = "Mid";
    const char* ax_r = "Now";
    ui::timeframe_axis_labels(timeframe_idx_, ax_l, ax_m, ax_r);
    ui.text_in_box(20.0f, 282.0f, 60.0f, 16.0f, ax_l, 12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kDim, VISE_TEXT_ALIGN_LEFT);
    ui.text_in_box(166.0f, 282.0f, 60.0f, 16.0f, ax_m, 12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kDim, VISE_TEXT_ALIGN_CENTER);
    ui.text_in_box(312.0f, 282.0f, 60.0f, 16.0f, ax_r, 12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kDim, VISE_TEXT_ALIGN_RIGHT);

    // Gliding timeframe pill bar
    ui.rect(20.0f, 302.0f, 352.0f, 34.0f, ui::kPlate, 11.0f);
    static constexpr const char* kRanges[5] = {"1H", "1D", "1W", "1M", "ALL"};
    const float rw = 65.6f;
    const float tf_target_x = 24.0f + static_cast<float>(timeframe_idx_) * (rw + 4.0f);
    if (!tf_pill_init_ || !ui.is_live_mouse) {
        tf_pill_x_ = tf_target_x;
        tf_pill_init_ = true;
    } else {
        tf_pill_x_ = ui::anim::damp(tf_pill_x_, tf_target_x, 18.0f, last_dt_);
    }
    ui.rect(tf_pill_x_, 305.0f, rw, 28.0f, ui::kWhite, 8.0f);
    for (int i = 0; i < 5; ++i) {
        const float rx = 24.0f + static_cast<float>(i) * (rw + 4.0f);
        const bool active = (timeframe_idx_ == i);
        if (!active && ui.hovered(rx, 305.0f, rw, 28.0f))
            ui.rect(rx, 305.0f, rw, 28.0f, ui::kRaised, 8.0f);
        ui.text_in_box(rx, 305.0f, rw, 28.0f, kRanges[i], 12.5f, VISE_TEXT_WEIGHT_SEMIBOLD,
                       active ? ui::kNight : ui::kMist, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(rx, 302.0f, rw, 34.0f)) {
            timeframe_idx_ = i;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
        }
    }

    // Bankrupt dramatic slam stamp over chart when equity wiped out
    const bool is_bankrupt = (snap.total_equity < 150.0 &&
                              snap.option_positions.empty() &&
                              snap.share_positions.empty());
    if (is_bankrupt && bankrupt_stamp_t_ > 0.01f) {
        const float st = ui::anim::ease_out_back(bankrupt_stamp_t_);
        const float sc = 1.55f - 0.55f * st;
        const float sw = 240.0f * sc;
        const float sh = 120.0f * sc;
        logos_.draw_logo(ui.draw, "STAMP_BANKRUPT",
                         ui.sx(196.0f - sw * 0.5f), ui.sy(218.0f - sh * 0.5f),
                         ui.sv(sw), ui.sv(sh), ui.eff_alpha(0.92f));
    }

    float cur_y = 344.0f;
    int32_t home_focus_cursor = 0;

    // Nearby Corporate Target Radar banner (highest priority) OR Onboarding Tour OR District/Turf banner
    const bool has_nearby_facility =
        snap.nearby_poi.valid && !snap.nearby_poi.is_district_fallback && !snap.nearby_poi.symbol.empty();
    const bool has_district_banner =
        snap.nearby_poi.valid && snap.nearby_poi.is_district_fallback && !snap.nearby_poi.symbol.empty();
    if (has_nearby_facility) {
        const float pulse = 0.65f + 0.35f * std::sin(anim_time_sec_ * 4.5f);
        const bool nb_foc = show_focus_ring() && focus_idx_ == home_focus_cursor;
        const bool nb_hov = ui.hovered(20.0f, cur_y, 352.0f, 34.0f);
        ui.rect(20.0f, cur_y, 352.0f, 34.0f, (nb_hov || nb_foc) ? ui::kRaised : ui::kPine, 10.0f);
        ui.rect_outline(20.0f, cur_y, 352.0f, 34.0f, ui::kMint.with_alpha(0.55f * pulse), 10.0f, 1.0f);
        if (nb_foc) ui.focus_ring(19.0f, cur_y - 1.0f, 354.0f, 36.0f, 11.0f);
        ui.circle(34.0f, cur_y + 17.0f, 4.0f, ui::kMint.with_alpha(pulse));
        char nbuf[128]{};
        std::snprintf(nbuf, sizeof(nbuf), "NEARBY · $%s %s (%dm)",
                      snap.nearby_poi.symbol.c_str(),
                      snap.nearby_poi.label.c_str(),
                      std::max(1, static_cast<int>(std::round(snap.nearby_poi.distance_m))));
        ui.text_in_box(46.0f, cur_y, 294.0f, 34.0f, ui.ellipsize(nbuf, 290.0f, 12.5f, VISE_TEXT_WEIGHT_SEMIBOLD),
                       12.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kMint, VISE_TEXT_ALIGN_LEFT);
        ui.icon_chevron_right(344.0f, cur_y + 5.0f, ui::kMint);
        if (ui.clicked(20.0f, cur_y, 352.0f, 34.0f)) {
            selected_symbol_ = snap.nearby_poi.symbol;
            selected_strike_idx_ = -1;
            selected_strike_price_ = 0.0;
            phone_back_screen_ = PhoneScreen::Home;
            transition_phone_screen_locked(PhoneScreen::TickerDetail, 1);
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
            return;
        }
        cur_y += 42.0f;
        ++home_focus_cursor;
    } else if (!snap.onboarding_completed) {
        const bool ob_foc = show_focus_ring() && focus_idx_ == home_focus_cursor;
        const bool ob_hov = ui.hovered(20.0f, cur_y, 352.0f, 34.0f);
        ui.rect(20.0f, cur_y, 352.0f, 34.0f, (ob_hov || ob_foc) ? ui::kRaised : ui::kPine.with_alpha(0.85f), 10.0f);
        ui.rect_outline(20.0f, cur_y, 352.0f, 34.0f, ui::kMint.with_alpha(0.42f), 10.0f, 1.0f);
        if (ob_foc) ui.focus_ring(19.0f, cur_y - 1.0f, 354.0f, 36.0f, 11.0f);
        ui.text_in_box(32.0f, cur_y, 300.0f, 34.0f, "New to Hoodwink? Start 60s Tour", 12.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kMint, VISE_TEXT_ALIGN_LEFT);
        ui.icon_chevron_right(344.0f, cur_y + 5.0f, ui::kMint);
        if (ui.clicked(20.0f, cur_y, 352.0f, 34.0f)) {
            onboard_step_ = 0;
            onboard_sim_phase_ = 0;
            onboard_quiz_ans_ = -1;
            onboard_card_flipped_ = false;
            onboard_card_flip_t_ = 0.0f;
            transition_phone_screen_locked(PhoneScreen::Onboarding, 1);
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
            return;
        }
        cur_y += 42.0f;
        ++home_focus_cursor;
    } else if (has_district_banner) {
        const bool nb_foc = show_focus_ring() && focus_idx_ == home_focus_cursor;
        const bool nb_hov = ui.hovered(20.0f, cur_y, 352.0f, 34.0f);
        ui.rect(20.0f, cur_y, 352.0f, 34.0f, (nb_hov || nb_foc) ? ui::kRaised : ui::kPlate, 10.0f);
        ui.rect_outline(20.0f, cur_y, 352.0f, 34.0f, ui::kAmber.with_alpha(0.45f), 10.0f, 1.0f);
        if (nb_foc) ui.focus_ring(19.0f, cur_y - 1.0f, 354.0f, 36.0f, 11.0f);
        ui.circle(34.0f, cur_y + 17.0f, 3.5f, ui::kAmber);
        char nbuf[128]{};
        if (!snap.nearby_poi.gang_symbol.empty()) {
            std::snprintf(nbuf, sizeof(nbuf), "ZONE · %s ($%s Turf)",
                          snap.nearby_poi.label.c_str(),
                          snap.nearby_poi.gang_symbol.c_str());
        } else {
            std::snprintf(nbuf, sizeof(nbuf), "ZONE · %s ($%s)",
                          snap.nearby_poi.label.c_str(),
                          snap.nearby_poi.symbol.c_str());
        }
        ui.text_in_box(46.0f, cur_y, 294.0f, 34.0f, ui.ellipsize(nbuf, 290.0f, 12.2f, VISE_TEXT_WEIGHT_SEMIBOLD),
                       12.2f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kAmber, VISE_TEXT_ALIGN_LEFT);
        ui.icon_chevron_right(344.0f, cur_y + 5.0f, ui::kAmber);
        if (ui.clicked(20.0f, cur_y, 352.0f, 34.0f)) {
            selected_symbol_ = snap.nearby_poi.symbol;
            selected_strike_idx_ = -1;
            selected_strike_price_ = 0.0;
            phone_back_screen_ = PhoneScreen::Home;
            transition_phone_screen_locked(PhoneScreen::TickerDetail, 1);
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
            return;
        }
        cur_y += 42.0f;
        ++home_focus_cursor;
    }

    // Buying power card with circular BuckMe app icon -> opens Trades & History hub!
    const bool bp_foc = show_focus_ring() && focus_idx_ == home_focus_cursor;
    const bool bp_hov = ui.hovered(20.0f, cur_y, 352.0f, 60.0f);
    ui.rect(20.0f, cur_y, 352.0f, 60.0f, (bp_hov || bp_foc) ? ui::kRaised : ui::kPlate, 12.0f);
    if (bp_foc) ui.focus_ring(20.0f, cur_y, 352.0f, 60.0f, 12.0f);

    const double wealth = std::max(snap.total_equity, snap.cash_available);
    const char* card_key = (wealth >= 250000.0) ? "BUCKME_CARD_BLK"
                           : (wealth >= 50000.0 ? "BUCKME_CARD_GOLD" : "BUCKME_CARD_STD");
    bool has_icon = logos_.draw_logo(ui.draw, card_key, ui.sx(28.0f), ui.sy(cur_y + 17.0f),
                                     ui.sv(48.0f), ui.sv(24.0f), ui.eff_alpha(0.96f));
    if (!has_icon) {
        const char* buckme_icon = buckme_tier_key(wealth);
        has_icon = logos_.draw_logo(ui.draw, buckme_icon, ui.sx(32.0f), ui.sy(cur_y + 12.0f),
                                    ui.sv(36.0f), ui.sv(36.0f), ui.eff_alpha(1.0f));
    }
    if (!has_icon) {
        draw_logo_badge(ui, "BUCK", "#7C3AED", 32.0f, cur_y + 12.0f, 36.0f, 18.0f);
    }
    const float bp_tx = 84.0f;

    ui.text_in_box(bp_tx, cur_y + 10.0f, 130.0f, 20.0f, "Buying power", 14.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
    std::string sub_bp = snap.player_context.protagonist_name.empty()
                             ? "Trades & history"
                             : (snap.player_context.protagonist_name + " · BuckMe");
    ui::Color sub_col = ui::kMist;
    if (snap.pending_credit_usd > 0.5) {
        sub_bp = "+" + ui::fmt_money_whole(snap.pending_credit_usd) + " settling";
        sub_col = ui::kMint;
    } else if (snap.locked_collateral_usd > 1.0) {
        sub_bp = ui::fmt_money_whole(snap.locked_collateral_usd) + " locked";
    } else if (!snap.pending_orders.empty()) {
        sub_bp = std::to_string(snap.pending_orders.size()) + " resting order" + (snap.pending_orders.size() == 1 ? "" : "s");
        sub_col = ui::kBlue;
    }
    ui.text_in_box(bp_tx, cur_y + 31.0f, 145.0f, 17.0f, sub_bp, 12.0f, VISE_TEXT_WEIGHT_REGULAR, sub_col, VISE_TEXT_ALIGN_LEFT);
    ui.text_in_box(212.0f, cur_y + 19.0f, 122.0f, 22.0f, ui::fmt_money(snap.cash_available, false), 14.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_RIGHT);
    ui.icon_chevron_right(338.0f, cur_y + 18.0f, ui::kMist);

    if (!is_bankrupt && snap.cash_available < 250.0 && bankrupt_stamp_t_ > 0.01f) {
        logos_.draw_logo(ui.draw, "STAMP_LOWCASH", ui.sx(230.0f), ui.sy(cur_y + 4.0f),
                         ui.sv(104.0f), ui.sv(52.0f), ui.eff_alpha(0.75f * bankrupt_stamp_t_));
    }

    if (ui.clicked(20.0f, cur_y, 352.0f, 60.0f)) {
        portfolio_subtab_ = 0;
        transition_phone_screen_locked(PhoneScreen::Portfolio, 1);
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
        return;
    }
    cur_y += 68.0f;
    ++home_focus_cursor;

    // Positions section (plain-English cues + in-phone "All & History >" link!)
    const size_t total_holdings = snap.option_positions.size() + snap.share_positions.size();
    ui.text_in_box(20.0f, cur_y, 148.0f, 22.0f, "Active trades", 16.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
    const std::string all_lbl = (total_holdings > 2)
                                    ? ("All (" + std::to_string(total_holdings) + ") & History >")
                                    : "View all & history >";
    const bool m_hov = ui.hovered(200.0f, cur_y - 2.0f, 172.0f, 26.0f);
    ui.text_in_box(200.0f, cur_y + 1.0f, 172.0f, 20.0f, all_lbl, 12.0f, VISE_TEXT_WEIGHT_SEMIBOLD,
                   m_hov ? ui::kWhite : ui::kMint, VISE_TEXT_ALIGN_RIGHT);
    if (ui.clicked(200.0f, cur_y - 2.0f, 172.0f, 26.0f)) {
        portfolio_subtab_ = (total_holdings == 0 && !snap.trade_history.empty()) ? 1 : 0;
        transition_phone_screen_locked(PhoneScreen::Portfolio, 1);
        push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.35f);
        return;
    }
    cur_y += 26.0f;

    int shown_pos = 0;
    int32_t row_focus_cursor = home_focus_cursor;

    for (const auto& op : snap.option_positions) {
        if (shown_pos >= 2 || cur_y + 52.0f > 740.0f) break;
        const auto* tk = find_ticker(snap, op.symbol);
        const auto exp = ui::explain_option_position(op, tk ? tk->price : op.strike);
        const bool foc = show_focus_ring() && focus_idx_ == row_focus_cursor;
        const bool row_hov = ui.hovered(16.0f, cur_y, 360.0f, 52.0f);
        if (row_hov || foc)
            ui.rect(16.0f, cur_y, 360.0f, 52.0f, ui::kPlate, 12.0f);
        if (foc) ui.focus_ring(16.0f, cur_y, 360.0f, 52.0f, 12.0f);
        draw_logo_badge(ui, op.symbol, tk ? tk->accent_hex : "#45EBB0", 20.0f, cur_y + 8.0f, 36.0f, 10.0f);
        const std::string title = op.symbol + " " + ui::fmt_strike(op.strike) + " " + ui::option_side_short_title(op.kind, op.side);
        std::string sub = std::to_string(op.contracts) + "x · " + exp.home_cue + " · " + ui::fmt_expiry(op.hours_remaining);
        ui.text_in_box(66.0f, cur_y + 6.0f, 178.0f, 20.0f,
                       ui.ellipsize(title, 174.0f, 14.0f, VISE_TEXT_WEIGHT_SEMIBOLD),
                       14.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(66.0f, cur_y + 27.0f, 188.0f, 17.0f,
                       ui.ellipsize(sub, 184.0f, 11.5f, VISE_TEXT_WEIGHT_REGULAR),
                       11.5f, VISE_TEXT_WEIGHT_REGULAR,
                       (op.expiring_soon || op.assignment_risk) ? ui::kAmber : (exp.favorable ? ui::kMint : ui::kMist),
                       VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(260.0f, cur_y + 6.0f, 112.0f, 20.0f, ui::fmt_money(op.market_value, false), 14.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_RIGHT);
        ui.text_in_box(260.0f, cur_y + 27.0f, 112.0f, 17.0f, ui::fmt_money(op.unrealized_pnl, true), 12.0f, VISE_TEXT_WEIGHT_SEMIBOLD,
                       op.unrealized_pnl >= 0.0 ? ui::kMint : ui::kCoral, VISE_TEXT_ALIGN_RIGHT);
        if (ui.clicked(16.0f, cur_y, 360.0f, 52.0f)) {
            selected_symbol_ = op.symbol;
            selected_position_id_ = op.id;
            selected_position_symbol_ = op.symbol;
            selected_position_is_share_ = false;
            phone_back_screen_ = PhoneScreen::Home;
            transition_phone_screen_locked(PhoneScreen::PositionDetail, 1);
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
            return;
        }
        cur_y += 53.0f;
        ++shown_pos;
        ++row_focus_cursor;
    }

    for (const auto& sp : snap.share_positions) {
        if (shown_pos >= 2 || cur_y + 52.0f > 740.0f) break;
        const auto* tk = find_ticker(snap, sp.symbol);
        const bool foc = show_focus_ring() && focus_idx_ == row_focus_cursor;
        const bool row_hov = ui.hovered(16.0f, cur_y, 360.0f, 52.0f);
        if (row_hov || foc)
            ui.rect(16.0f, cur_y, 360.0f, 52.0f, ui::kPlate, 12.0f);
        if (foc) ui.focus_ring(16.0f, cur_y, 360.0f, 52.0f, 12.0f);
        draw_logo_badge(ui, sp.symbol, tk ? tk->accent_hex : "#7CAEFF", 20.0f, cur_y + 8.0f, 36.0f, 10.0f);
        ui.text_in_box(66.0f, cur_y + 6.0f, 130.0f, 20.0f, sp.symbol + " shares", 14.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        const std::string sh_sub = std::to_string(sp.quantity) + " sh · avg " + ui::fmt_money(sp.avg_cost, false);
        ui.text_in_box(66.0f, cur_y + 27.0f, 165.0f, 17.0f, ui.ellipsize(sh_sub, 162.0f, 11.5f, VISE_TEXT_WEIGHT_REGULAR), 11.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(260.0f, cur_y + 6.0f, 112.0f, 20.0f, ui::fmt_money(sp.market_value, false), 14.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_RIGHT);
        ui.text_in_box(260.0f, cur_y + 27.0f, 112.0f, 17.0f, ui::fmt_money(sp.unrealized_pnl, true), 12.0f, VISE_TEXT_WEIGHT_SEMIBOLD,
                       sp.unrealized_pnl >= 0.0 ? ui::kMint : ui::kCoral, VISE_TEXT_ALIGN_RIGHT);
        if (ui.clicked(16.0f, cur_y, 360.0f, 52.0f)) {
            selected_symbol_ = sp.symbol;
            selected_position_id_ = 0;
            selected_position_symbol_ = sp.symbol;
            selected_position_is_share_ = true;
            phone_back_screen_ = PhoneScreen::Home;
            transition_phone_screen_locked(PhoneScreen::PositionDetail, 1);
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
            return;
        }
        cur_y += 53.0f;
        ++shown_pos;
        ++row_focus_cursor;
    }

    if (shown_pos == 0) {
        ui.rect(20.0f, cur_y + 2.0f, 352.0f, 44.0f, ui::kPlate, 12.0f);
        ui.text_in_box(34.0f, cur_y + 2.0f, 324.0f, 44.0f, "No open positions yet — pick a ticker below", 12.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
        cur_y += 50.0f;
    }

    ui.rect(20.0f, cur_y + 2.0f, 352.0f, 1.0f, ui::kLine, 0.0f);
    cur_y += 8.0f;

    ui.text_in_box(20.0f, cur_y + 4.0f, 220.0f, 22.0f, "Watchlist", 16.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
    const bool am_hov = ui.hovered(260.0f, cur_y, 112.0f, 32.0f);
    ui.text_in_box(260.0f, cur_y + 5.0f, 112.0f, 20.0f, "All markets", 12.5f, VISE_TEXT_WEIGHT_SEMIBOLD,
                   am_hov ? ui::kMint : ui::kWhite, VISE_TEXT_ALIGN_RIGHT);
    if (ui.clicked(260.0f, cur_y, 112.0f, 32.0f)) {
        transition_phone_screen_locked(PhoneScreen::Markets, 1);
        push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.35f);
        return;
    }
    cur_y += 30.0f;

    std::vector<const UiTickerView*> wl;
    for (const auto& t : snap.tickers) {
        if (t.watchlisted) wl.push_back(&t);
    }
    if (wl.empty()) {
        for (size_t i = 0; i < std::min<size_t>(4, snap.tickers.size()); ++i)
            wl.push_back(&snap.tickers[i]);
    }

    for (const auto* t : wl) {
        if (cur_y + 50.0f > 744.0f) break;
        const bool foc = show_focus_ring() && focus_idx_ == row_focus_cursor;
        const bool hov = ui.hovered(16.0f, cur_y, 360.0f, 50.0f);
        float flash = 0.0f;
        if (auto fit = ticker_flash_.find(t->symbol); fit != ticker_flash_.end())
            flash = fit->second;

        if (hov || foc)
            ui.rect(16.0f, cur_y, 360.0f, 50.0f, ui::kPlate, 12.0f);
        if (std::abs(flash) > 0.02f) {
            const ui::Color fc = (flash > 0.0f) ? ui::kMint : ui::kCoral;
            ui.rect(16.0f, cur_y, 360.0f, 50.0f, fc.with_alpha(std::abs(flash) * 0.14f), 12.0f);
        }
        if (foc) ui.focus_ring(16.0f, cur_y, 360.0f, 50.0f, 12.0f);
        draw_logo_badge(ui, t->symbol, t->accent_hex, 20.0f, cur_y + 7.0f, 36.0f, 10.0f);
        ui.text_in_box(66.0f, cur_y + 5.0f, 126.0f, 20.0f, t->symbol, 14.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(66.0f, cur_y + 26.0f, 134.0f, 17.0f, ui.ellipsize(t->name, 130.0f, 12.0f, VISE_TEXT_WEIGHT_REGULAR), 12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
        const bool flat = std::abs(t->change_pct) < 0.01;
        draw_sparkline(ui, t->sparkline, 212.0f, cur_y + 15.0f, 60.0f, 20.0f, t->change_pct >= 0.0, flat);
        ui.text_in_box(280.0f, cur_y + 5.0f, 92.0f, 20.0f, ui::fmt_money(t->price, false), 14.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_RIGHT);
        const ui::Color pc = flat ? ui::kMist : (t->change_pct > 0.0 ? ui::kMint : ui::kCoral);
        ui.text_in_box(280.0f, cur_y + 26.0f, 92.0f, 17.0f, ui::fmt_pct(t->change_pct, true), 12.0f, VISE_TEXT_WEIGHT_REGULAR, pc, VISE_TEXT_ALIGN_RIGHT);

        if (ui.clicked(16.0f, cur_y, 360.0f, 50.0f)) {
            selected_symbol_ = t->symbol;
            selected_strike_idx_ = -1;
            selected_strike_price_ = 0.0;
            phone_back_screen_ = PhoneScreen::Home;
            transition_phone_screen_locked(PhoneScreen::TickerDetail, 1);
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
            return;
        }
        cur_y += 52.0f;
        ++row_focus_cursor;
    }
}

// ---------- Phone Trades & Activity Hub (ALL Active Options/Shares + Past Transactions) ----------
void HoodwinkOverlay::render_phone_portfolio(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine)
{
    draw_brand_mark(ui, 20.0f, 58.0f, 20.0f);
    ui.text_in_box(56.0f, 54.0f, 130.0f, 28.0f, "Trades", 18.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);

    // Quick "+ Options" button -> jumps directly to OptionsChain (also mapped to X on gamepad)
    const bool opt_hov = ui.hovered(206.0f, 54.0f, 94.0f, 28.0f);
    ui.rect(206.0f, 54.0f, 94.0f, 28.0f, opt_hov ? ui::kHover : ui::kPine, 8.0f);
    ui.rect_outline(206.0f, 54.0f, 94.0f, 28.0f, ui::kMint.with_alpha(0.45f), 8.0f, 1.0f);
    ui.text_in_box(206.0f, 54.0f, 94.0f, 28.0f, show_focus_ring() ? "X · Chain" : "+ Options",
                   11.5f, VISE_TEXT_WEIGHT_BOLD, ui::kMint, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(206.0f, 50.0f, 94.0f, 36.0f)) {
        options_back_screen_ = PhoneScreen::Portfolio;
        transition_phone_screen_locked(PhoneScreen::OptionsChain, 1);
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
        return;
    }

    // Bell button -> Feed
    bool unread = false;
    for (const auto& fp : snap.feed) {
        if (fp.id > last_seen_feed_id_ &&
            (fp.category == FeedCategory::Breaking || fp.category == FeedCategory::FibWatch ||
             fp.category == FeedCategory::Recovery || fp.category == FeedCategory::UnusualFlow)) {
            unread = true;
            break;
        }
    }
    if (ui.hovered(306.0f, 48.0f, 34.0f, 38.0f))
        ui.rect(308.0f, 50.0f, 30.0f, 34.0f, ui::kRaised, 9.0f);
    ui.icon_bell(311.0f, 56.0f, ui::kWhite, unread);
    if (ui.clicked(306.0f, 48.0f, 34.0f, 38.0f)) {
        transition_phone_screen_locked(PhoneScreen::Feed, 1);
        return;
    }

    if (ui.hovered(342.0f, 48.0f, 34.0f, 38.0f))
        ui.rect(344.0f, 50.0f, 30.0f, 34.0f, ui::kRaised, 9.0f);
    ui.icon_close(347.0f, 56.0f, ui::kMist);
    if (ui.clicked(342.0f, 48.0f, 34.0f, 38.0f)) {
        mode_ = OverlayMode::Hidden;
        opened_from_native_phone_ = false;
        return;
    }

    const int32_t n_opt = static_cast<int32_t>(snap.option_positions.size());
    const int32_t n_sh = static_cast<int32_t>(snap.share_positions.size());
    const int32_t n_open = n_opt + n_sh;
    const int32_t n_hist = static_cast<int32_t>(snap.trade_history.size());

    // Gliding Segmented Toggle: Active (N) | History (M)
    ui.rect(20.0f, 94.0f, 352.0f, 40.0f, ui::kPlate, 11.0f);
    const float pill_target = (portfolio_subtab_ == 1) ? 196.0f : 24.0f;
    if (!portfolio_tab_pill_init_ || !ui.is_live_mouse) {
        portfolio_tab_pill_x_ = pill_target;
        portfolio_tab_pill_init_ = true;
    } else {
        portfolio_tab_pill_x_ = ui::anim::damp(portfolio_tab_pill_x_, pill_target, 18.0f, last_dt_);
    }
    ui.rect(portfolio_tab_pill_x_, 98.0f, 172.0f, 32.0f, ui::kWhite, 8.0f);

    const std::string act_lbl = "Active (" + std::to_string(n_open) + ")";
    const std::string hist_lbl = "History (" + std::to_string(n_hist) + ")";
    ui.text_in_box(24.0f, 98.0f, 172.0f, 32.0f, act_lbl, 13.0f, VISE_TEXT_WEIGHT_BOLD,
                   portfolio_subtab_ == 0 ? ui::kNight : ui::kMist, VISE_TEXT_ALIGN_CENTER);
    ui.text_in_box(196.0f, 98.0f, 172.0f, 32.0f, hist_lbl, 13.0f, VISE_TEXT_WEIGHT_BOLD,
                   portfolio_subtab_ == 1 ? ui::kNight : ui::kMist, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(20.0f, 94.0f, 176.0f, 40.0f) && portfolio_subtab_ != 0) {
        portfolio_subtab_ = 0;
        focus_idx_ = 0;
        push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.35f);
    }
    if (ui.clicked(196.0f, 94.0f, 176.0f, 40.0f) && portfolio_subtab_ != 1) {
        portfolio_subtab_ = 1;
        focus_idx_ = 0;
        push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.35f);
    }

    // Compact Summary Metric Strip (y = 142..196) — includes Net Portfolio Greeks & Win Rate!
    ui.rect(20.0f, 142.0f, 352.0f, 54.0f, ui::kPlate, 12.0f);
    if (portfolio_subtab_ == 0) {
        const double open_val = snap.options_value + snap.shares_value;
        ui.text_in_box(28.0f, 148.0f, 108.0f, 15.0f, "Open value", 10.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(28.0f, 164.0f, 108.0f, 20.0f, ui::fmt_money(open_val, false), 13.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);

        ui.text_in_box(138.0f, 148.0f, 106.0f, 15.0f, "Unrealized P&L", 10.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
        const ui::Color pc = (std::abs(snap.unrealized_pnl) < 0.01) ? ui::kMist
                                                                    : (snap.unrealized_pnl >= 0.0 ? ui::kMint : ui::kCoral);
        ui.text_in_box(138.0f, 164.0f, 106.0f, 20.0f, ui::fmt_money(snap.unrealized_pnl, true), 13.5f, VISE_TEXT_WEIGHT_BOLD, pc, VISE_TEXT_ALIGN_LEFT);

        char g_lbl[48];
        std::snprintf(g_lbl, sizeof(g_lbl), "Δ%+.0f  Θ%+.0f/d",
                      snap.analytics.net_delta_shares, snap.analytics.net_theta_per_day);
        ui.text_in_box(246.0f, 148.0f, 118.0f, 15.0f, "Net Greeks", 10.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_RIGHT);
        ui.text_in_box(246.0f, 164.0f, 118.0f, 20.0f, g_lbl, 11.5f, VISE_TEXT_WEIGHT_SEMIBOLD,
                       snap.analytics.net_theta_per_day >= 0.0 ? ui::kMint : ui::kBlue, VISE_TEXT_ALIGN_RIGHT);
    } else {
        ui.text_in_box(28.0f, 148.0f, 120.0f, 15.0f, "Realized P&L", 10.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
        const ui::Color rc = (std::abs(snap.realized_pnl) < 0.01) ? ui::kMist
                                                                  : (snap.realized_pnl >= 0.0 ? ui::kMint : ui::kCoral);
        ui.text_in_box(28.0f, 164.0f, 120.0f, 20.0f, ui::fmt_money(snap.realized_pnl, true), 13.5f, VISE_TEXT_WEIGHT_BOLD, rc, VISE_TEXT_ALIGN_LEFT);

        char wr_buf[48];
        std::snprintf(wr_buf, sizeof(wr_buf), "%.0f%% (%dW/%d)",
                      snap.analytics.win_rate_pct, snap.analytics.winning_trades, snap.analytics.total_closed_trades);
        ui.text_in_box(150.0f, 148.0f, 106.0f, 15.0f, "Win rate", 10.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(150.0f, 164.0f, 106.0f, 20.0f, wr_buf, 12.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);

        char pf_buf[32];
        std::snprintf(pf_buf, sizeof(pf_buf), "PF %.1fx", snap.analytics.profit_factor);
        ui.text_in_box(258.0f, 148.0f, 106.0f, 15.0f, "Profit factor", 10.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_RIGHT);
        ui.text_in_box(258.0f, 164.0f, 106.0f, 20.0f, pf_buf, 12.5f, VISE_TEXT_WEIGHT_SEMIBOLD,
                       snap.analytics.profit_factor >= 1.2 ? ui::kMint : ui::kMist, VISE_TEXT_ALIGN_RIGHT);
    }

    const float list_top = 234.0f;
    const float list_h = 506.0f; // 234 + 506 = 740 (6px safe above Tab Bar at 746)

    // ==================== SUBTAB 0: ACTIVE OPTIONS, SHARES & RESTING ORDERS ====================
    if (portfolio_subtab_ == 0) {
        const int32_t n_ord = static_cast<int32_t>(snap.pending_orders.size());
        const int32_t n_total = n_open + n_ord;
        constexpr int32_t kVis = 4;
        const int32_t max_sc = std::max<int32_t>(0, n_total - kVis);
        portfolio_scroll_ = std::clamp(portfolio_scroll_, 0, max_sc);

        const std::string sub_hdr = (n_ord > 0)
                                        ? ("Positions & orders (" + std::to_string(n_ord) + ")")
                                        : "Open options & shares";
        ui.text_in_box(20.0f, 204.0f, 210.0f, 24.0f, sub_hdr, 14.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        if (n_total > 0) {
            const std::string rng = std::to_string(portfolio_scroll_ + 1) + "-" +
                                    std::to_string(std::min<int32_t>(n_total, portfolio_scroll_ + kVis)) +
                                    " / " + std::to_string(n_total);
            ui.text_in_box(226.0f, 206.0f, 84.0f, 20.0f, rng, 12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_RIGHT);
            draw_scroll_controls(ui, 316.0f, 204.0f, portfolio_scroll_, max_sc, 2);
        }

        if (n_total == 0) {
            ui.rect(20.0f, 246.0f, 352.0f, 184.0f, ui::kPlate, 16.0f);
            ui.text_in_box(34.0f, 264.0f, 324.0f, 24.0f, "No active options or shares yet", 15.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
            ui.text_wrapped(36.0f, 296.0f, 320.0f, 19.0f, 3,
                            "Buy a Call to bet a stock goes UP, a Put to bet it goes DOWN, or Shares to hold long-term. Open trades show live profit progress here.",
                            12.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist);
            const bool bm_hov = ui.hovered(36.0f, 370.0f, 320.0f, 44.0f);
            ui.rect(36.0f, 370.0f, 320.0f, 44.0f, bm_hov ? ui::rgb_hex(0x5FF5C0) : ui::kMint, 11.0f);
            if (show_focus_ring()) ui.focus_ring(34.0f, 368.0f, 324.0f, 48.0f, 12.0f);
            ui.text_in_box(36.0f, 370.0f, 320.0f, 44.0f, "Browse Markets", 14.5f, VISE_TEXT_WEIGHT_BOLD, ui::kNight, VISE_TEXT_ALIGN_CENTER);
            if (ui.clicked(36.0f, 370.0f, 320.0f, 44.0f)) {
                transition_phone_screen_locked(PhoneScreen::Markets, -1);
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
            }
            return;
        }

        update_list_drag(ui, 5, 16.0f, list_top, 356.0f, list_h, 120.0f, portfolio_scroll_, max_sc);
        draw_scrollbar_interactive(ui, 381.0f, 238.0f, 496.0f, kVis, n_total, portfolio_scroll_, max_sc);

        const bool mouse_in_clip = (ui.local_my() >= list_top && ui.local_my() <= list_top + list_h);
        ui.push_clip(12.0f, list_top, 366.0f, list_h);

        for (int32_t i = 0; i < n_total; ++i) {
            const float ry = 238.0f + static_cast<float>(i) * 120.0f - portfolio_scroll_px_;
            if (ry + 112.0f < list_top || ry > list_top + list_h)
                continue;

            const bool foc = show_focus_ring() && focus_idx_ == i;
            const bool hov = mouse_in_clip && ui.hovered(18.0f, ry, 356.0f, 112.0f);
            ui.rect(18.0f, ry, 356.0f, 112.0f, (hov || foc) ? ui::kRaised : ui::kPlate, 13.0f);
            if (foc) ui.focus_ring(18.0f, ry, 356.0f, 112.0f, 13.0f);

            if (i >= n_open) {
                const auto& po = snap.pending_orders[static_cast<size_t>(i - n_open)];
                const auto* tk = find_ticker(snap, po.symbol);
                const bool is_alert = (po.kind == PendingOrderKind::PriceAlertAbove || po.kind == PendingOrderKind::PriceAlertBelow);
                const bool is_sl = (po.kind == PendingOrderKind::OptionStopLoss || po.kind == PendingOrderKind::ShareStopLoss);
                const ui::Color pbg = is_alert ? ui::kBlueBg : (is_sl ? ui::kRust : ui::kPine);
                const ui::Color pfg = is_alert ? ui::kBlue : (is_sl ? ui::kCoral : ui::kMint);

                draw_logo_badge(ui, po.symbol, tk ? tk->accent_hex : "#7CAEFF", 28.0f, ry + 12.0f, 34.0f, 9.0f);
                const char* kname = is_alert ? (po.kind == PendingOrderKind::PriceAlertAbove ? "Price Alert Above" : "Price Alert Below")
                                    : (po.kind == PendingOrderKind::ShareLimitBuy ? "Limit Buy Shares"
                                       : (po.kind == PendingOrderKind::OptionTakeProfit ? "Auto Take-Profit"
                                          : (po.kind == PendingOrderKind::OptionStopLoss ? "Auto Stop-Loss"
                                             : (po.kind == PendingOrderKind::ShareTakeProfit ? "Share Take-Profit" : "Share Stop-Loss"))));
                ui.text_in_box(70.0f, ry + 10.0f, 188.0f, 20.0f,
                               po.symbol + " · " + kname, 13.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
                const std::string trig_s = "Trigger @ " + ui::fmt_money(po.trigger_price, false) +
                                           ((po.kind == PendingOrderKind::OptionTakeProfit || po.kind == PendingOrderKind::OptionStopLoss) ? "/ct" : "");
                ui.text_in_box(70.0f, ry + 32.0f, 200.0f, 18.0f, trig_s, 12.0f, VISE_TEXT_WEIGHT_SEMIBOLD, pfg, VISE_TEXT_ALIGN_LEFT);

                ui.rect(264.0f, ry + 10.0f, 100.0f, 22.0f, pbg, 6.0f);
                ui.text_in_box(264.0f, ry + 10.0f, 100.0f, 22.0f, is_alert ? "ALERT" : "RESTING",
                               10.5f, VISE_TEXT_WEIGHT_BOLD, pfg, VISE_TEXT_ALIGN_CENTER);

                const std::string qty_desc = is_alert
                                                 ? "Notifies phone when price crosses target"
                                                 : (po.quantity > 0 ? ("Qty: " + std::to_string(po.quantity)) : "Qty: Full position");
                ui.text_in_box(28.0f, ry + 64.0f, 210.0f, 18.0f, qty_desc, 11.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);

                const bool cx_hov = mouse_in_clip && ui.hovered(254.0f, ry + 64.0f, 110.0f, 32.0f);
                ui.rect(254.0f, ry + 64.0f, 110.0f, 32.0f, cx_hov ? ui::kCoral : ui::kRust, 8.0f);
                ui.text_in_box(254.0f, ry + 64.0f, 110.0f, 32.0f, "Cancel", 12.0f, VISE_TEXT_WEIGHT_BOLD,
                               cx_hov ? ui::kNight : ui::kCoral, VISE_TEXT_ALIGN_CENTER);
                if (mouse_in_clip && ui.list_clicked(254.0f, ry + 64.0f, 110.0f, 32.0f)) {
                    engine.enqueue_command(CmdCancelPendingOrder{po.id});
                    toast_text_ = "Cancelled resting order on $" + po.symbol;
                    toast_is_error_ = false;
                    toast_total_sec_ = 2.4f;
                    toast_remaining_sec_ = 2.4f;
                    push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
                }
                continue;
            }

            if (i < n_opt) {
                const auto& op = snap.option_positions[static_cast<size_t>(i)];
                const auto* tk = find_ticker(snap, op.symbol);
                const double spot = tk ? tk->price : op.strike;
                const auto exp = ui::explain_option_position(op, spot);

                draw_logo_badge(ui, op.symbol, tk ? tk->accent_hex : "#45EBB0", 28.0f, ry + 10.0f, 34.0f, 9.0f);
                const std::string title = op.symbol + " " + ui::fmt_strike(op.strike) + " " +
                                          ui::option_side_short_title(op.kind, op.side) + " · " +
                                          std::to_string(op.contracts) + "x";
                ui.text_in_box(70.0f, ry + 8.0f, 166.0f, 20.0f,
                               ui.ellipsize(title, 164.0f, 13.5f, VISE_TEXT_WEIGHT_BOLD),
                               13.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);

                const std::string meta = ui::fmt_expiry(op.hours_remaining) + " left · Spot " + ui::fmt_money(spot, false);
                ui.text_in_box(70.0f, ry + 28.0f, 168.0f, 17.0f,
                               ui.ellipsize(meta, 166.0f, 11.5f, VISE_TEXT_WEIGHT_REGULAR),
                               11.5f, VISE_TEXT_WEIGHT_REGULAR,
                               op.expiring_soon ? ui::kAmber : ui::kMist, VISE_TEXT_ALIGN_LEFT);

                ui.text_in_box(238.0f, ry + 8.0f, 126.0f, 20.0f, ui::fmt_money(op.market_value, false),
                               14.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_RIGHT);
                const std::string pnl_s = ui::fmt_money(op.unrealized_pnl, true) + " (" + ui::fmt_pct_1dec(op.unrealized_pnl_pct, true) + ")";
                ui.text_in_box(234.0f, ry + 28.0f, 130.0f, 17.0f,
                               ui.ellipsize(pnl_s, 128.0f, 11.5f, VISE_TEXT_WEIGHT_SEMIBOLD),
                               11.5f, VISE_TEXT_WEIGHT_SEMIBOLD,
                               op.unrealized_pnl >= 0.0 ? ui::kMint : ui::kCoral, VISE_TEXT_ALIGN_RIGHT);

                // Row 3: Plain-English goal + status pill
                ui.text_in_box(28.0f, ry + 53.0f, 224.0f, 19.0f,
                               ui.ellipsize(exp.goal_short, 222.0f, 12.0f, VISE_TEXT_WEIGHT_SEMIBOLD),
                               12.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
                ui.rect(256.0f, ry + 51.0f, 108.0f, 22.0f, exp.status_bg, 6.0f);
                ui.text_in_box(256.0f, ry + 51.0f, 108.0f, 22.0f, exp.status_badge,
                               11.0f, VISE_TEXT_WEIGHT_BOLD, exp.status_fg, VISE_TEXT_ALIGN_CENTER);

                // Row 4: Visual Spot-vs-Breakeven progress track (center tick = target threshold!)
                const float tr_x = 28.0f;
                const float tr_y = ry + 80.0f;
                const float tr_w = 336.0f;
                ui.rect(tr_x, tr_y, tr_w, 6.0f, ui::kBarOff, 3.0f);
                const ui::Color bar_c = exp.favorable ? ui::kMint : (op.kind == OptionKind::Put ? ui::kCoral : ui::kBlue);
                ui.rect(tr_x, tr_y, std::max(6.0f, tr_w * exp.progress_01), 6.0f, bar_c, 3.0f);
                ui.rect(tr_x + tr_w * 0.5f - 1.0f, tr_y - 2.0f, 2.0f, 10.0f, ui::kWhite.with_alpha(0.85f), 1.0f);

                const char* tgt_lbl = is_short_option(op.side) ? "Strike " : "BE ";
                ui.text_in_box(28.0f, ry + 91.0f, 160.0f, 15.0f,
                               std::string(tgt_lbl) + ui::fmt_money(exp.target_price, false),
                               11.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kDim, VISE_TEXT_ALIGN_LEFT);
                ui.text_in_box(210.0f, ry + 91.0f, 154.0f, 15.0f, "Inspect / Cash out >",
                               11.0f, VISE_TEXT_WEIGHT_SEMIBOLD, foc ? ui::kMint : ui::kMist, VISE_TEXT_ALIGN_RIGHT);

                if (mouse_in_clip && ui.list_clicked(18.0f, ry, 356.0f, 112.0f)) {
                    selected_symbol_ = op.symbol;
                    selected_position_id_ = op.id;
                    selected_position_symbol_ = op.symbol;
                    selected_position_is_share_ = false;
                    phone_back_screen_ = PhoneScreen::Portfolio;
                    transition_phone_screen_locked(PhoneScreen::PositionDetail, 1);
                    push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
                }
            } else {
                const auto& sp = snap.share_positions[static_cast<size_t>(i - n_opt)];
                const auto* tk = find_ticker(snap, sp.symbol);

                draw_logo_badge(ui, sp.symbol, tk ? tk->accent_hex : "#7CAEFF", 28.0f, ry + 10.0f, 34.0f, 9.0f);
                ui.text_in_box(70.0f, ry + 8.0f, 166.0f, 20.0f,
                               sp.symbol + " shares · " + std::to_string(sp.quantity) + " sh",
                               13.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
                const std::string sh_meta = "Avg " + ui::fmt_money(sp.avg_cost, false) + " · Now " + ui::fmt_money(sp.current_price, false);
                ui.text_in_box(70.0f, ry + 28.0f, 174.0f, 17.0f,
                               ui.ellipsize(sh_meta, 170.0f, 11.5f, VISE_TEXT_WEIGHT_REGULAR),
                               11.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);

                ui.text_in_box(238.0f, ry + 8.0f, 126.0f, 20.0f, ui::fmt_money(sp.market_value, false),
                               14.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_RIGHT);
                const std::string pnl_s = ui::fmt_money(sp.unrealized_pnl, true) + " (" + ui::fmt_pct_1dec(sp.unrealized_pnl_pct, true) + ")";
                ui.text_in_box(234.0f, ry + 28.0f, 130.0f, 17.0f,
                               ui.ellipsize(pnl_s, 128.0f, 11.5f, VISE_TEXT_WEIGHT_SEMIBOLD),
                               11.5f, VISE_TEXT_WEIGHT_SEMIBOLD,
                               sp.unrealized_pnl >= 0.0 ? ui::kMint : ui::kCoral, VISE_TEXT_ALIGN_RIGHT);

                const std::string sh_goal = (sp.locked_for_calls > 0)
                                                ? (std::to_string(sp.locked_for_calls) + " sh reserved for Covered Calls")
                                                : "Own outright — sell anytime";
                ui.text_in_box(28.0f, ry + 54.0f, 232.0f, 19.0f,
                               ui.ellipsize(sh_goal, 230.0f, 12.0f, VISE_TEXT_WEIGHT_SEMIBOLD),
                               12.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
                ui.rect(266.0f, ry + 52.0f, 98.0f, 22.0f, sp.locked_for_calls > 0 ? ui::kBlueBg : ui::kRaised, 6.0f);
                ui.text_in_box(266.0f, ry + 52.0f, 98.0f, 22.0f, sp.locked_for_calls > 0 ? "CC LOCKED" : "SHARES",
                               11.0f, VISE_TEXT_WEIGHT_BOLD, sp.locked_for_calls > 0 ? ui::kBlue : ui::kMist, VISE_TEXT_ALIGN_CENTER);

                if (tk)
                    draw_sparkline(ui, tk->sparkline, 28.0f, ry + 83.0f, 110.0f, 18.0f, sp.unrealized_pnl >= 0.0, false);
                ui.text_in_box(200.0f, ry + 85.0f, 164.0f, 17.0f, "View or sell shares >",
                               11.5f, VISE_TEXT_WEIGHT_SEMIBOLD, foc ? ui::kMint : ui::kMist, VISE_TEXT_ALIGN_RIGHT);

                if (mouse_in_clip && ui.list_clicked(18.0f, ry, 356.0f, 112.0f)) {
                    selected_symbol_ = sp.symbol;
                    selected_position_id_ = 0;
                    selected_position_symbol_ = sp.symbol;
                    selected_position_is_share_ = true;
                    phone_back_screen_ = PhoneScreen::Portfolio;
                    transition_phone_screen_locked(PhoneScreen::PositionDetail, 1);
                    push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
                }
            }
        }
        ui.pop_clip();
        return;
    }

    // ==================== SUBTAB 1: PAST TRANSACTIONS / HISTORY ====================
    constexpr int32_t kVisH = 5;
    const int32_t max_sc = std::max<int32_t>(0, n_hist - kVisH);
    history_scroll_ = std::clamp(history_scroll_, 0, max_sc);

    ui.text_in_box(20.0f, 204.0f, 210.0f, 24.0f, "Past transactions", 14.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
    if (n_hist > 0) {
        const std::string rng = std::to_string(history_scroll_ + 1) + "-" +
                                std::to_string(std::min<int32_t>(n_hist, history_scroll_ + kVisH)) +
                                " / " + std::to_string(n_hist);
        ui.text_in_box(226.0f, 206.0f, 84.0f, 20.0f, rng, 12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_RIGHT);
        draw_scroll_controls(ui, 316.0f, 204.0f, history_scroll_, max_sc, 3);
    }

    if (n_hist == 0) {
        ui.rect(20.0f, 246.0f, 352.0f, 132.0f, ui::kPlate, 16.0f);
        ui.text_in_box(34.0f, 266.0f, 324.0f, 24.0f, "No past transactions yet", 15.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
        ui.text_wrapped(36.0f, 298.0f, 320.0f, 19.0f, 3,
                        "When you cash out an option, sell shares, or a contract expires, your full entry, exit, and realized P&L record appears here.",
                        12.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist);
        return;
    }

    update_list_drag(ui, 6, 16.0f, list_top, 356.0f, list_h, 98.0f, history_scroll_, max_sc);
    draw_scrollbar_interactive(ui, 381.0f, 238.0f, 496.0f, kVisH, n_hist, history_scroll_, max_sc);

    const bool mouse_in_clip = (ui.local_my() >= list_top && ui.local_my() <= list_top + list_h);
    ui.push_clip(12.0f, list_top, 366.0f, list_h);

    for (int32_t i = 0; i < n_hist; ++i) {
        const float ry = 238.0f + static_cast<float>(i) * 98.0f - history_scroll_px_;
        if (ry + 90.0f < list_top || ry > list_top + list_h)
            continue;

        // Newest trade first (PortfolioEngine::push_history already uses push_front)!
        const auto& rec = snap.trade_history[static_cast<size_t>(i)];
        const auto* tk = find_ticker(snap, rec.symbol);
        const bool foc = show_focus_ring() && focus_idx_ == i;
        const bool hov = mouse_in_clip && ui.hovered(18.0f, ry, 356.0f, 90.0f);
        ui.rect(18.0f, ry, 356.0f, 90.0f, (hov || foc) ? ui::kRaised : ui::kPlate, 12.0f);
        if (foc) ui.focus_ring(18.0f, ry, 356.0f, 90.0f, 12.0f);

        draw_logo_badge(ui, rec.symbol, tk ? tk->accent_hex : "#7CAEFF", 28.0f, ry + 10.0f, 32.0f, 8.0f);
        const std::string title = rec.is_option
                                      ? (rec.symbol + " " + ui::fmt_strike(rec.strike) + " " +
                                         ui::option_side_short_title(rec.option_kind, rec.option_side) + " · " +
                                         std::to_string(rec.quantity) + "x")
                                      : (rec.symbol + " shares · " + std::to_string(rec.quantity) + " sh");
        ui.text_in_box(68.0f, ry + 8.0f, 178.0f, 20.0f,
                       ui.ellipsize(title, 174.0f, 13.5f, VISE_TEXT_WEIGHT_BOLD),
                       13.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);

        const ui::Color pnl_c = (std::abs(rec.realized_pnl) < 0.01)
                                    ? ui::kMist
                                    : (rec.realized_pnl >= 0.0 ? ui::kMint : ui::kCoral);
        ui.text_in_box(248.0f, ry + 8.0f, 116.0f, 20.0f, ui::fmt_money(rec.realized_pnl, true),
                       14.0f, VISE_TEXT_WEIGHT_BOLD, pnl_c, VISE_TEXT_ALIGN_RIGHT);

        std::string r_lbl;
        ui::Color r_bg = ui::kRaised;
        ui::Color r_fg = ui::kMist;
        ui::describe_closed_reason(rec.reason, rec.realized_pnl, r_lbl, r_bg, r_fg);
        float rw_txt = 0.0f, rh_txt = 0.0f;
        ui.measure_text(r_lbl, 11.0f, VISE_TEXT_WEIGHT_BOLD, rw_txt, rh_txt);
        const float pill_w = std::clamp(rw_txt + 16.0f, 76.0f, 118.0f);
        ui.rect(68.0f, ry + 31.0f, pill_w, 20.0f, r_bg, 6.0f);
        ui.text_in_box(68.0f, ry + 31.0f, pill_w, 20.0f, r_lbl, 11.0f, VISE_TEXT_WEIGHT_BOLD, r_fg, VISE_TEXT_ALIGN_CENTER);

        const std::string rel = ui::fmt_rel_age(snap.game_minutes, rec.game_minutes);
        const std::string age = (rel == "Now") ? "Just now" : (rel + " ago");
        ui.text_in_box(68.0f + pill_w + 8.0f, ry + 31.0f, 76.0f, 20.0f, age, 11.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kDim, VISE_TEXT_ALIGN_LEFT);

        if (rec.entry_value > 1.0) {
            const double ret_pct = (rec.realized_pnl / rec.entry_value) * 100.0;
            ui.text_in_box(264.0f, ry + 31.0f, 100.0f, 20.0f, ui::fmt_pct_1dec(ret_pct, true),
                           11.5f, VISE_TEXT_WEIGHT_SEMIBOLD, pnl_c, VISE_TEXT_ALIGN_RIGHT);
        }

        const std::string flow = "In " + ui::fmt_money(rec.entry_value, false) + "  ->  Out " + ui::fmt_money(rec.exit_value, false);
        ui.text_in_box(28.0f, ry + 61.0f, 232.0f, 18.0f,
                       ui.ellipsize(flow, 230.0f, 11.5f, VISE_TEXT_WEIGHT_REGULAR),
                       11.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(264.0f, ry + 61.0f, 100.0f, 18.0f, "View stock >",
                       11.5f, VISE_TEXT_WEIGHT_SEMIBOLD, foc ? ui::kMint : ui::kDim, VISE_TEXT_ALIGN_RIGHT);

        if (mouse_in_clip && !rec.symbol.empty() && ui.list_clicked(18.0f, ry, 356.0f, 90.0f)) {
            selected_symbol_ = rec.symbol;
            selected_strike_idx_ = -1;
            selected_strike_price_ = 0.0;
            phone_back_screen_ = PhoneScreen::Portfolio;
            transition_phone_screen_locked(PhoneScreen::TickerDetail, 1);
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
        }
    }
    ui.pop_clip();
}

// ---------- After · 02 / Markets (Stocks | Places Toggle + Smooth Pixel Scroll) ----------
void HoodwinkOverlay::render_phone_markets(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine)
{
    draw_brand_mark(ui, 20.0f, 58.0f, 20.0f);
    ui.text_in_box(54.0f, 54.0f, 92.0f, 28.0f, "Markets", 18.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);

    // Gliding Stocks | Places segmented toggle matching Hoodwink V2 segmented pills
    const float seg_x = 152.0f;
    const float seg_y = 53.0f;
    const float seg_w = 144.0f;
    const float seg_h = 28.0f;
    ui.rect(seg_x, seg_y, seg_w, seg_h, ui::kPlate, 9.0f);
    if (show_focus_ring() && focus_idx_ == -1) {
        ui.focus_ring(seg_x - 2.0f, seg_y - 2.0f, seg_w + 4.0f, seg_h + 4.0f, 10.0f);
    }
    const float pill_w = 68.0f;
    const float pill_tx = phone_markets_places_mode_ ? (seg_x + 73.0f) : (seg_x + 3.0f);
    if (!markets_mode_pill_init_ || !ui.is_live_mouse) {
        markets_mode_pill_x_ = pill_tx;
        markets_mode_pill_init_ = true;
    } else {
        markets_mode_pill_x_ = ui::anim::damp(markets_mode_pill_x_, pill_tx, 18.0f, last_dt_);
    }
    ui.rect(markets_mode_pill_x_, seg_y + 3.0f, pill_w, 22.0f, ui::kWhite, 7.0f);
    ui.text_in_box(seg_x + 3.0f, seg_y + 3.0f, pill_w, 22.0f, "Stocks", 11.5f, VISE_TEXT_WEIGHT_BOLD,
                   phone_markets_places_mode_ ? ui::kMist : ui::kNight, VISE_TEXT_ALIGN_CENTER);
    ui.text_in_box(seg_x + 73.0f, seg_y + 3.0f, pill_w, 22.0f, "Places", 11.5f, VISE_TEXT_WEIGHT_BOLD,
                   phone_markets_places_mode_ ? ui::kNight : ui::kMist, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(seg_x, seg_y, seg_w * 0.5f, seg_h)) {
        if (phone_markets_places_mode_) {
            phone_markets_places_mode_ = false;
            focus_idx_ = 0;
            push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.35f);
        }
    }
    if (ui.clicked(seg_x + seg_w * 0.5f, seg_y, seg_w * 0.5f, seg_h)) {
        if (!phone_markets_places_mode_) {
            phone_markets_places_mode_ = true;
            phone_places_scroll_ = 0;
            phone_places_scroll_px_ = 0.0f;
            focus_idx_ = 0;
            push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.35f);
        }
    }

    const bool unread = has_unread_feed_locked(snap);
    if (ui.hovered(306.0f, 48.0f, 34.0f, 38.0f))
        ui.rect(308.0f, 50.0f, 30.0f, 34.0f, ui::kRaised, 9.0f);
    ui.icon_bell(311.0f, 56.0f, ui::kWhite, unread);
    if (ui.clicked(306.0f, 48.0f, 34.0f, 38.0f)) {
        transition_phone_screen_locked(PhoneScreen::Feed, 1);
        return;
    }

    if (ui.hovered(342.0f, 48.0f, 34.0f, 38.0f))
        ui.rect(344.0f, 50.0f, 30.0f, 34.0f, ui::kRaised, 9.0f);
    ui.icon_close(347.0f, 56.0f, ui::kMist);
    if (ui.clicked(342.0f, 48.0f, 34.0f, 38.0f)) {
        mode_ = OverlayMode::Hidden;
        opened_from_native_phone_ = false;
        return;
    }

    if (phone_markets_places_mode_) {
        render_phone_places_body(ui, snap, engine);
        return;
    }

    // Dynamic catalog sector carousel (Crypto & ETFs up front + all catalog sectors, synced to active filter!)
    std::vector<std::string> all_sectors;
    for (const char* priority : {"Crypto", "ETFs"}) {
        for (const auto& s : snap.sectors) {
            if (s == priority) {
                all_sectors.push_back(s);
                break;
            }
        }
    }
    for (const auto& s : snap.sectors) {
        if (s != "Crypto" && s != "ETFs")
            all_sectors.push_back(s);
    }
    if (all_sectors.empty())
        all_sectors = {"Crypto", "ETFs", "Fuel", "Banking"};
    const int32_t n_sec = static_cast<int32_t>(all_sectors.size());
    if (sector_chip_offset_ < 0 || sector_chip_offset_ >= n_sec)
        sector_chip_offset_ = 0;

    // Left "<" sector pager button (x=20..36)
    const bool prev_hov = ui.hovered(20.0f, 98.0f, 16.0f, 76.0f);
    ui.rect(20.0f, 98.0f, 16.0f, 76.0f, prev_hov ? ui::kHover : ui::kPlate, 7.0f);
    ui.text_in_box(20.0f, 98.0f, 16.0f, 76.0f, "<", 13.0f, VISE_TEXT_WEIGHT_BOLD, ui::kMint, VISE_TEXT_ALIGN_CENTER);
    if (n_sec > 3 && ui.clicked(18.0f, 98.0f, 20.0f, 76.0f)) {
        sector_chip_offset_ = (sector_chip_offset_ - 1 + n_sec) % n_sec;
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
    }

    // 3 visible sector cards (x=40, 146, 252; w=100 each)
    for (int i = 0; i < 3 && i < n_sec; ++i) {
        const std::string& sec_name = all_sectors[static_cast<size_t>((sector_chip_offset_ + i) % n_sec)];
        const float cx = 40.0f + static_cast<float>(i) * 106.0f;
        const float cy = 98.0f;
        double sum_pct = 0.0;
        int cnt = 0;
        const UiTickerView* rep = nullptr;
        for (const auto& t : snap.tickers) {
            if (t.sector == sec_name) {
                sum_pct += t.change_pct;
                ++cnt;
                if (!rep) rep = &t;
            }
        }
        const double avg_pct = cnt > 0 ? (sum_pct / static_cast<double>(cnt)) : 0.0;
        const bool selected = (sector_filter_ == sec_name);
        const bool hov = ui.hovered(cx, cy, 100.0f, 76.0f);

        ui.rect(cx, cy, 100.0f, 76.0f, (selected || hov) ? ui::kRaised : ui::kPlate, 11.0f);
        if (selected)
            ui.rect_outline(cx, cy, 100.0f, 76.0f, ui::kMint.with_alpha(0.75f), 11.0f, 1.5f);

        ui.text_in_box(cx + 8.0f, cy + 8.0f, 84.0f, 16.0f, ui.ellipsize(sec_name, 82.0f, 11.5f, VISE_TEXT_WEIGHT_REGULAR),
                       11.5f, VISE_TEXT_WEIGHT_REGULAR, selected ? ui::kWhite : ui::kMist, VISE_TEXT_ALIGN_LEFT);
        const ui::Color sc = avg_pct >= -0.005 ? ui::kMint : ui::kCoral;
        ui.text_in_box(cx + 8.0f, cy + 26.0f, 84.0f, 20.0f, ui::fmt_pct(avg_pct, true), 14.0f, VISE_TEXT_WEIGHT_SEMIBOLD, sc, VISE_TEXT_ALIGN_LEFT);
        if (rep)
            draw_sparkline(ui, rep->sparkline, cx + 8.0f, cy + 52.0f, 84.0f, 15.0f, avg_pct >= 0.0, false);

        if (ui.clicked(cx, cy, 100.0f, 76.0f)) {
            sector_filter_ = selected ? "" : sec_name;
            markets_scroll_ = 0;
            markets_scroll_px_ = 0.0f;
            focus_idx_ = 0;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
        }
    }

    // Right ">" sector pager button (x=356..372)
    const bool next_hov = ui.hovered(356.0f, 98.0f, 16.0f, 76.0f);
    ui.rect(356.0f, 98.0f, 16.0f, 76.0f, next_hov ? ui::kHover : ui::kPlate, 7.0f);
    ui.text_in_box(356.0f, 98.0f, 16.0f, 76.0f, ">", 13.0f, VISE_TEXT_WEIGHT_BOLD, ui::kMint, VISE_TEXT_ALIGN_CENTER);
    if (n_sec > 3 && ui.clicked(354.0f, 98.0f, 20.0f, 76.0f)) {
        sector_chip_offset_ = (sector_chip_offset_ + 1) % n_sec;
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
    }

    // 4 Quick filter chips: All | Watchlist | Disrupted | Crypto (all reachable via gamepad L/R!)
    static constexpr const char* kQuickLbls[4] = {"All", "Watch", "Hot", "Crypto"};
    static constexpr const char* kQuickKeys[4] = {"", "__WATCHLIST__", "__DISRUPTED__", "Crypto"};
    for (int qi = 0; qi < 4; ++qi) {
        const float qx = 20.0f + static_cast<float>(qi) * 89.33f;
        const bool qact = (sector_filter_ == kQuickKeys[qi]);
        ui.rect(qx, 180.0f, 84.0f, 24.0f, qact ? ui::kWhite : ui::kPlate, 7.0f);
        ui.text_in_box(qx, 180.0f, 84.0f, 24.0f, kQuickLbls[qi], 11.5f, VISE_TEXT_WEIGHT_SEMIBOLD,
                       qact ? ui::kNight : ui::kMist, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(qx, 180.0f, 84.0f, 24.0f)) {
            sector_filter_ = kQuickKeys[qi];
            if (sector_filter_ == "Crypto")
                sector_chip_offset_ = 0;
            markets_scroll_ = 0;
            markets_scroll_px_ = 0.0f;
            focus_idx_ = 0;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
        }
    }

    const auto list = filtered_markets(snap);
    constexpr int32_t kVisibleRows = 8;
    const int32_t max_scroll = std::max<int32_t>(0, static_cast<int32_t>(list.size()) - kVisibleRows);
    markets_scroll_ = std::clamp(markets_scroll_, 0, max_scroll);

    const std::string heading = sector_filter_.empty() ? "All companies"
                                : (sector_filter_ == "__WATCHLIST__" ? "Pinned watchlist"
                                   : (sector_filter_ == "__DISRUPTED__" ? "Disrupted & rebounds"
                                      : (sector_filter_ + " companies")));
    ui.text_in_box(20.0f, 212.0f, 136.0f, 24.0f, ui.ellipsize(heading, 134.0f, 15.5f, VISE_TEXT_WEIGHT_BOLD),
                   15.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);

    // 1-Tap Sort cycler (Default -> Gainers -> Losers -> High IV -> Disrupted)
    static constexpr const char* kSortLbls[5] = {"Sort", "Gainers", "Losers", "High IV", "Hit"};
    const bool sort_active = (markets_sort_mode_ != 0);
    const bool sort_hov = ui.hovered(160.0f, 212.0f, 66.0f, 24.0f);
    ui.rect(160.0f, 212.0f, 66.0f, 24.0f, sort_active ? ui::kPine : (sort_hov ? ui::kHover : ui::kPlate), 7.0f);
    ui.text_in_box(160.0f, 212.0f, 66.0f, 24.0f, kSortLbls[std::clamp(markets_sort_mode_, 0, 4)],
                   11.0f, VISE_TEXT_WEIGHT_SEMIBOLD, sort_active ? ui::kMint : ui::kMist, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(158.0f, 210.0f, 70.0f, 28.0f)) {
        markets_sort_mode_ = (markets_sort_mode_ + 1) % 5;
        markets_scroll_ = 0;
        markets_scroll_px_ = 0.0f;
        focus_idx_ = 0;
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
    }

    const std::string range_str = list.empty()
                                      ? "0 / 0"
                                      : (std::to_string(markets_scroll_ + 1) + "-" +
                                         std::to_string(std::min<int32_t>(static_cast<int32_t>(list.size()), markets_scroll_ + kVisibleRows)) +
                                         " / " + std::to_string(list.size()));
    ui.text_in_box(228.0f, 214.0f, 82.0f, 20.0f, range_str, 12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_RIGHT);
    draw_scroll_controls(ui, 316.0f, 212.0f, markets_scroll_, max_scroll, 3);

    if (list.empty()) {
        ui.rect(20.0f, 256.0f, 352.0f, 68.0f, ui::kPlate, 14.0f);
        ui.text_in_box(32.0f, 256.0f, 328.0f, 68.0f, "No companies match this sector filter.", 13.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_CENTER);
        return;
    }

    const float list_top = 246.0f;
    const float list_h = 496.0f;
    update_list_drag(ui, 1, 16.0f, list_top, 356.0f, list_h, 58.0f, markets_scroll_, max_scroll);
    draw_scrollbar_interactive(ui, 381.0f, 250.0f, 464.0f, kVisibleRows,
                               static_cast<int32_t>(list.size()), markets_scroll_, max_scroll);

    const bool mouse_in_clip = (ui.local_my() >= list_top && ui.local_my() <= list_top + list_h);
    ui.push_clip(14.0f, list_top, 364.0f, list_h);
    for (int32_t i = 0; i < static_cast<int32_t>(list.size()); ++i) {
        const float ry = 248.0f + static_cast<float>(i) * 58.0f - markets_scroll_px_;
        if (ry + 56.0f < list_top || ry > list_top + list_h)
            continue;

        const UiTickerView* t = list[static_cast<size_t>(i)];
        const bool foc = show_focus_ring() && focus_idx_ == i;
        const bool hov = mouse_in_clip && ui.hovered(16.0f, ry, 358.0f, 56.0f);
        float flash = 0.0f;
        if (auto fit = ticker_flash_.find(t->symbol); fit != ticker_flash_.end())
            flash = fit->second;

        if (hov || foc)
            ui.rect(16.0f, ry, 358.0f, 56.0f, ui::kPlate, 12.0f);
        if (std::abs(flash) > 0.02f) {
            const ui::Color fc = (flash > 0.0f) ? ui::kMint : ui::kCoral;
            ui.rect(16.0f, ry, 358.0f, 56.0f, fc.with_alpha(std::abs(flash) * 0.14f), 12.0f);
        }
        if (foc)
            ui.focus_ring(16.0f, ry, 358.0f, 56.0f, 12.0f);

        draw_logo_badge(ui, t->symbol, t->accent_hex, 20.0f, ry + 10.0f, 36.0f, 10.0f);
        ui.text_in_box(68.0f, ry + 8.0f, 124.0f, 21.0f, t->symbol, 14.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(68.0f, ry + 29.0f, 132.0f, 18.0f, ui.ellipsize(t->name, 128.0f, 12.5f, VISE_TEXT_WEIGHT_REGULAR), 12.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);

        const bool flat = std::abs(t->change_pct) < 0.01;
        draw_sparkline(ui, t->sparkline, 210.0f, ry + 18.0f, 62.0f, 20.0f, t->change_pct >= 0.0, flat);
        ui.text_in_box(278.0f, ry + 8.0f, 92.0f, 21.0f, ui::fmt_money(t->price, false), 14.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_RIGHT);
        const ui::Color pc = flat ? ui::kMist : (t->change_pct > 0.0 ? ui::kMint : ui::kCoral);
        ui.text_in_box(278.0f, ry + 29.0f, 92.0f, 18.0f, ui::fmt_pct(t->change_pct, true), 12.5f, VISE_TEXT_WEIGHT_REGULAR, pc, VISE_TEXT_ALIGN_RIGHT);

        if (mouse_in_clip && ui.list_clicked(16.0f, ry, 358.0f, 56.0f)) {
            selected_symbol_ = t->symbol;
            selected_strike_idx_ = -1;
            selected_strike_price_ = 0.0;
            phone_back_screen_ = PhoneScreen::Markets;
            transition_phone_screen_locked(PhoneScreen::TickerDetail, 1);
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
        }
    }
    // Subtle bottom fade when more companies exist below viewport
    if (markets_scroll_ < max_scroll) {
        ui.rect_grad_v(14.0f, list_top + list_h - 26.0f, 364.0f, 26.0f, ui::kNight.with_alpha(0.0f), ui::kNight.with_alpha(0.92f));
    }
    ui.pop_clip();
}

void HoodwinkOverlay::render_phone_places_body(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine)
{
    // Single clean 4-chip filter bar (matching Markets -> Stocks rhythm; L/R cycles filters from any row!)
    for (int qi = 0; qi < 3; ++qi) {
        const float qx = 20.0f + static_cast<float>(qi) * 89.33f;
        const bool qact = (phone_places_filter_idx_ == qi);
        ui.rect(qx, 98.0f, 84.0f, 26.0f, qact ? ui::kWhite : ui::kPlate, 8.0f);
        ui.text_in_box(qx, 98.0f, 84.0f, 26.0f, ui::target_filter_label(qi), 11.5f, VISE_TEXT_WEIGHT_SEMIBOLD,
                       qact ? ui::kNight : ui::kMist, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(qx, 98.0f, 84.0f, 26.0f)) {
            phone_places_filter_idx_ = qi;
            phone_places_scroll_ = 0;
            phone_places_scroll_px_ = 0.0f;
            focus_idx_ = 0;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
        }
    }
    {
        const float qx = 20.0f + 3.0f * 89.33f;
        const bool cat_act = (phone_places_filter_idx_ >= 3);
        ui.rect(qx, 98.0f, 84.0f, 26.0f, cat_act ? ui::kWhite : ui::kPlate, 8.0f);
        const char* clbl = cat_act ? ui::target_filter_label(phone_places_filter_idx_) : "Type ▾";
        ui.text_in_box(qx, 98.0f, 84.0f, 26.0f, clbl, 11.5f, VISE_TEXT_WEIGHT_SEMIBOLD,
                       cat_act ? ui::kNight : ui::kMist, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(qx, 98.0f, 84.0f, 26.0f)) {
            phone_places_filter_idx_ = cat_act
                ? ((phone_places_filter_idx_ + 1 >= ui::kTargetFilterCount) ? 0 : (phone_places_filter_idx_ + 1))
                : 3;
            phone_places_scroll_ = 0;
            phone_places_scroll_px_ = 0.0f;
            focus_idx_ = 0;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
        }
    }

    const auto places = filtered_places(snap, phone_places_filter_idx_);
    const int32_t n_places = static_cast<int32_t>(places.size());
    constexpr int32_t kVisibleRows = 9;
    const int32_t max_scroll = std::max<int32_t>(0, n_places - kVisibleRows);
    phone_places_scroll_ = std::clamp(phone_places_scroll_, 0, max_scroll);

    const std::string heading = (phone_places_filter_idx_ == 0) ? "Nearby places"
                                : (phone_places_filter_idx_ == 1 ? "My Bets"
                                   : (phone_places_filter_idx_ == 2 ? "Holdings & shells"
                                      : std::string(ui::target_filter_label(phone_places_filter_idx_))));
    ui.text_in_box(20.0f, 136.0f, 200.0f, 24.0f, ui.ellipsize(heading, 198.0f, 15.5f, VISE_TEXT_WEIGHT_BOLD),
                   15.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);

    const std::string range_str = places.empty()
                                      ? "0 / 0"
                                      : (std::to_string(phone_places_scroll_ + 1) + "-" +
                                         std::to_string(std::min<int32_t>(n_places, phone_places_scroll_ + kVisibleRows)) +
                                         " / " + std::to_string(n_places));
    ui.text_in_box(224.0f, 138.0f, 86.0f, 20.0f, range_str, 12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_RIGHT);
    draw_scroll_controls(ui, 316.0f, 136.0f, phone_places_scroll_, max_scroll, 3);

    if (places.empty()) {
        ui.rect(20.0f, 178.0f, 352.0f, 76.0f, ui::kPlate, 14.0f);
        const std::string empty_msg = (phone_places_filter_idx_ == 1)
            ? "No holdings or watchlisted stocks have mapped places yet."
            : "No routable places match this filter.";
        ui.text_wrapped(34.0f, 198.0f, 324.0f, 18.0f, 2, empty_msg, 12.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist);
        return;
    }

    const float list_top = 170.0f;
    const float list_h = 572.0f;
    update_list_drag(ui, 8, 16.0f, list_top, 356.0f, list_h, 58.0f, phone_places_scroll_, max_scroll);
    draw_scrollbar_interactive(ui, 381.0f, list_top + 4.0f, list_h - 14.0f, kVisibleRows,
                               n_places, phone_places_scroll_, max_scroll);

    const bool mouse_in_clip = (ui.local_my() >= list_top && ui.local_my() <= list_top + list_h);
    ui.push_clip(14.0f, list_top, 364.0f, list_h);
    for (int32_t i = 0; i < n_places; ++i) {
        const float ry = list_top + 2.0f + static_cast<float>(i) * 58.0f - phone_places_scroll_px_;
        if (ry + 56.0f < list_top || ry > list_top + list_h)
            continue;

        const UiPoiView* p = places[static_cast<size_t>(i)];
        const UiTickerView* tv = find_ticker(snap, p->ticker);
        const bool foc = show_focus_ring() && focus_idx_ == i;
        const bool hov = mouse_in_clip && ui.hovered(16.0f, ry, 358.0f, 56.0f);
        const bool routed = (!active_routed_poi_id_.empty() && active_routed_poi_id_ == p->id);

        if (hov || foc)
            ui.rect(16.0f, ry, 358.0f, 56.0f, ui::kPlate, 12.0f);
        if (foc)
            ui.focus_ring(16.0f, ry, 358.0f, 56.0f, 12.0f);

        // Logo badge (click badge to inspect stock; click row to set GPS!)
        draw_logo_badge(ui, p->ticker, tv ? tv->accent_hex : "#45EBB0", 20.0f, ry + 10.0f, 36.0f, 10.0f);

        // Strict 2-line left hierarchy: Place title + crisp ticker pill & company name (no bullet!)
        ui.text_in_box(66.0f, ry + 8.0f, 216.0f, 21.0f,
                       ui.ellipsize(p->label, 214.0f, 13.5f, VISE_TEXT_WEIGHT_SEMIBOLD),
                       13.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        const float tpw = ui.draw_ticker_pill(66.0f, ry + 30.0f, p->ticker,
                                              tv ? tv->accent_hex : "#45EBB0", 16.5f, 9.8f);
        if (tv) {
            const float nx = 66.0f + tpw + 7.0f;
            const float nw_max = std::max(40.0f, 282.0f - nx);
            ui.text_in_box(nx, ry + 29.0f, nw_max, 18.0f,
                           ui.ellipsize(tv->name, nw_max - 2.0f, 12.0f, VISE_TEXT_WEIGHT_REGULAR),
                           12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
        }

        // Clean right column mirroring Stocks (Distance top-right, subtle % or Routed bottom-right; zero GPS boxes!)
        if (routed || hov || foc) {
            ui.icon_pin(294.0f, ry + 18.0f, ui::kMint);
        }
        ui.text_in_box(302.0f, ry + 8.0f, 66.0f, 21.0f, ui::fmt_distance_m(p->distance_m),
                       13.5f, VISE_TEXT_WEIGHT_SEMIBOLD, routed ? ui::kMint : ui::kWhite, VISE_TEXT_ALIGN_RIGHT);
        if (routed) {
            ui.text_in_box(286.0f, ry + 29.0f, 82.0f, 18.0f, "Routed",
                           11.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kMint, VISE_TEXT_ALIGN_RIGHT);
        } else if (tv) {
            const bool flat = std::abs(tv->change_pct) < 0.01;
            const ui::Color pc = flat ? ui::kMist : (tv->change_pct > 0.0 ? ui::kMint : ui::kCoral);
            ui.text_in_box(286.0f, ry + 29.0f, 82.0f, 18.0f, ui::fmt_pct(tv->change_pct, true),
                           12.0f, VISE_TEXT_WEIGHT_REGULAR, pc, VISE_TEXT_ALIGN_RIGHT);
        }

        if (mouse_in_clip && ui.list_clicked(16.0f, ry, 44.0f, 56.0f)) {
            selected_symbol_ = p->ticker;
            selected_strike_idx_ = -1;
            selected_strike_price_ = 0.0;
            phone_back_screen_ = PhoneScreen::Markets;
            transition_phone_screen_locked(PhoneScreen::TickerDetail, 1);
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
        } else if (mouse_in_clip && ui.list_clicked(60.0f, ry, 314.0f, 56.0f)) {
            route_to_poi_locked(engine, *p);
        }
    }
    if (phone_places_scroll_ < max_scroll) {
        ui.rect_grad_v(14.0f, list_top + list_h - 24.0f, 364.0f, 24.0f, ui::kNight.with_alpha(0.0f), ui::kNight.with_alpha(0.92f));
    }
    ui.pop_clip();
}

// ---------- After · 03 / RON · Chart & intel ----------
void HoodwinkOverlay::render_phone_ticker(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine)
{
    const UiTickerView* t = find_ticker(snap, selected_symbol_);
    if (!t)
        return;

    if (ui.hovered(12.0f, 48.0f, 40.0f, 42.0f))
        ui.rect(14.0f, 51.0f, 34.0f, 36.0f, ui::kRaised, 10.0f);
    ui.icon_back(21.0f, 57.0f, ui::kWhite);
    if (ui.clicked(12.0f, 48.0f, 40.0f, 42.0f)) {
        transition_phone_screen_locked(phone_back_screen_, -1);
        return;
    }

    // Brand wordmark header when available (e.g. 🔥RON / FLEECA / flyUS), falling back to badge + symbol
    const float hdr_wm_w = draw_wordmark(ui, t->symbol, 52.0f, 49.0f, 21.0f, 156.0f, 1.0f);
    if (hdr_wm_w > 0.5f) {
        ui.text_in_box(52.0f, 72.0f, 184.0f, 18.0f,
                       ui.ellipsize(t->name, 180.0f, 12.0f, VISE_TEXT_WEIGHT_REGULAR),
                       12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
    } else {
        draw_logo_badge(ui, t->symbol, t->accent_hex, 52.0f, 52.0f, 36.0f, 10.0f);
        ui.text_in_box(96.0f, 50.0f, 134.0f, 20.0f, t->symbol, 14.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(96.0f, 70.0f, 144.0f, 18.0f, ui.ellipsize(t->name, 140.0f, 12.0f, VISE_TEXT_WEIGHT_REGULAR), 12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
    }

    // Watchlist Star toggle (gamepad focus_idx_ == 4)
    const bool star_foc = show_focus_ring() && focus_idx_ == 4;
    const bool star_hov = ui.hovered(242.0f, 52.0f, 32.0f, 34.0f);
    ui.rect(242.0f, 52.0f, 32.0f, 34.0f, (star_hov || star_foc) ? ui::kHover : ui::kPlate, 9.0f);
    if (star_foc) ui.focus_ring(241.0f, 51.0f, 34.0f, 36.0f, 10.0f);
    ui.icon_star(258.0f, 69.0f, 7.5f, t->watchlisted ? ui::kAmber : ui::kMist, t->watchlisted);
    if (ui.clicked(242.0f, 52.0f, 32.0f, 34.0f)) {
        engine.enqueue_command(CmdToggleWatchlist{t->symbol});
        toast_text_ = t->watchlisted ? ("Removed $" + t->symbol + " from watchlist")
                                     : ("Pinned $" + t->symbol + " to watchlist");
        toast_is_error_ = false;
        toast_total_sec_ = 2.4f;
        toast_remaining_sec_ = 2.4f;
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
    }

    // Targets / GPS button (opens multi-site Targets Sheet when ticker/ETF has mapped facilities)
    const bool gps_foc = show_focus_ring() && focus_idx_ == 3;
    const bool gps_hov = ui.hovered(278.0f, 52.0f, 60.0f, 34.0f);
    const auto ticker_sites = pois_for_symbol(snap, t->symbol);
    if (!ticker_sites.empty() || t->has_poi) {
        ui.rect(278.0f, 52.0f, 60.0f, 34.0f, (gps_hov || gps_foc) ? ui::kPine : ui::kPlate, 9.0f);
        if (gps_foc) ui.focus_ring(277.0f, 51.0f, 62.0f, 36.0f, 10.0f);
        else if (gps_hov) ui.rect_outline(278.0f, 52.0f, 60.0f, 34.0f, ui::kMint.with_alpha(0.55f), 9.0f, 1.0f);
        ui.icon_pin(293.0f, 69.0f, ui::kMint);
        const std::string gps_lbl = (ticker_sites.size() > 1)
                                        ? std::to_string(ticker_sites.size())
                                        : "GPS";
        ui.text_in_box(301.0f, 52.0f, 34.0f, 34.0f, gps_lbl, 12.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(278.0f, 52.0f, 60.0f, 34.0f)) {
            if (!ticker_sites.empty()) {
                phone_targets_sheet_open_ = true;
                targets_sheet_focus_idx_ = 0;
                targets_sheet_scroll_ = 0;
                targets_sheet_scroll_px_ = 0.0f;
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
            } else {
                engine.enqueue_command(CmdSetTargetWaypoint{t->symbol});
                toast_text_ = "GPS routed to nearest $" + t->symbol + " target";
                toast_is_error_ = false;
                toast_total_sec_ = 2.8f;
                toast_remaining_sec_ = 2.8f;
                push_feedback_cue_locked(UiFeedbackCueKind::FillSuccess, 0.5f);
            }
        }
    } else {
        ui.rect(278.0f, 52.0f, 60.0f, 34.0f, (gps_hov || gps_foc) ? ui::kHover : ui::kPlate, 9.0f);
        if (gps_foc) ui.focus_ring(277.0f, 51.0f, 62.0f, 36.0f, 10.0f);
        ui.text_in_box(278.0f, 52.0f, 60.0f, 34.0f, "Fleet", 11.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kMist, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(278.0f, 52.0f, 60.0f, 34.0f)) {
            toast_text_ = "$" + t->symbol + " is a mobile fleet target — watch highways";
            toast_is_error_ = false;
            toast_total_sec_ = 2.8f;
            toast_remaining_sec_ = 2.8f;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
        }
    }

    // Close X
    if (ui.hovered(342.0f, 50.0f, 34.0f, 38.0f))
        ui.rect(344.0f, 52.0f, 30.0f, 34.0f, ui::kRaised, 9.0f);
    ui.icon_close(347.0f, 58.0f, ui::kMist);
    if (ui.clicked(342.0f, 50.0f, 34.0f, 38.0f)) {
        mode_ = OverlayMode::Hidden;
        opened_from_native_phone_ = false;
        return;
    }

    // Active Catalyst Phase badge
    std::string tag_str;
    ui::Color tag_bg = ui::kRaised;
    ui::Color tag_fg = ui::kMist;
    ui::describe_catalyst_badge(*t, tag_str, tag_bg, tag_fg);
    const bool active_crash = (t->active_catalyst.phase == ShockPhase::Breaking ||
                               t->active_catalyst.phase == ShockPhase::Delivering ||
                               (t->is_disrupted && t->change_pct < -3.0));
    const bool active_rebound = (t->active_catalyst.phase == ShockPhase::Rebounding ||
                                 (t->rebound_opportunity && !active_crash));

    const std::vector<double> series = ui::chart_series_for_timeframe(*t, timeframe_idx_, false);
    const bool flat = std::abs(t->change_pct) < 0.01;
    double scrub_val = t->price;
    float scrub_t = 1.0f;
    bool is_scrubbing = false;
    const std::string hit_lbl = !t->active_catalyst.label.empty()
                                    ? t->active_catalyst.label
                                    : (active_rebound ? "Rebound" : "Catalyst");
    if (chart_candle_mode_) {
        const auto& cvec = (timeframe_idx_ == 0) ? t->candles_1h
                           : (timeframe_idx_ == 1 ? t->candles_1d
                              : (timeframe_idx_ == 2 ? t->candles_1w : t->candles_1m));
        draw_candlestick_chart(ui, cvec.empty() ? t->candles_1h : cvec, 20.0f, 168.0f, 352.0f, 140.0f);
    } else {
        draw_area_chart(ui, series, t->session_open, 20.0f, 168.0f, 352.0f, 140.0f,
                        t->change_pct >= 0.0, flat,
                        t->active_catalyst.phase != ShockPhase::None || t->is_disrupted || t->rebound_opportunity,
                        hit_lbl, true, &scrub_val, &scrub_t, &is_scrubbing, timeframe_idx_);
    }

    const double shown_px = is_scrubbing ? scrub_val : t->price;
    const double base_px = (timeframe_idx_ == 1 && t->session_open > 1e-6)
                               ? t->session_open
                               : (!series.empty() ? series.front() : t->price);
    const double delta = shown_px - base_px;
    const double delta_pct = base_px > 1e-6 ? (delta / base_px) * 100.0 : t->change_pct;
    const bool s_flat = std::abs(delta_pct) < 0.01;
    const ui::Color dc = s_flat ? ui::kMist : (delta >= 0.0 ? ui::kMint : ui::kCoral);
    const std::string sub_delta = ui::fmt_money(delta, !s_flat) + " (" + ui::fmt_pct(delta_pct, !s_flat) + ") " +
                                  ui::timeframe_delta_suffix(timeframe_idx_);

    float tk_flash = 0.0f;
    if (auto fit = ticker_flash_.find(t->symbol); fit != ticker_flash_.end())
        tk_flash = fit->second;
    const ui::Color px_col = (std::abs(tk_flash) > 0.05f)
                                 ? ui::anim::lerp_color(ui::kWhite, tk_flash > 0.0f ? ui::kMint : ui::kCoral, std::abs(tk_flash) * 0.65f)
                                 : ui::kWhite;
    ui.text_in_box(20.0f, 98.0f, 226.0f, 42.0f, ui::fmt_money(shown_px, false), 34.0f, VISE_TEXT_WEIGHT_BOLD, px_col, VISE_TEXT_ALIGN_LEFT);

    // FIB SCRUTINIZED badge takes visual precedence when ticker is under FIB audit; otherwise Catalyst badge
    const bool scrutinized = is_ticker_scrutinized(snap, t->symbol);
    const std::string badge_text = scrutinized ? "FIB AUDIT" : tag_str;
    const ui::Color badge_bg = scrutinized ? ui::kRust : tag_bg;
    const ui::Color badge_fg = scrutinized ? ui::kCoral : tag_fg;
    float tag_tw = 0.0f, tag_th = 0.0f;
    ui.measure_text(badge_text, 12.0f, VISE_TEXT_WEIGHT_SEMIBOLD, tag_tw, tag_th);
    const float tag_pw = std::clamp(tag_tw + 18.0f, 64.0f, 124.0f);
    ui.rect(372.0f - tag_pw, 106.0f, tag_pw, 26.0f, badge_bg, 8.0f);
    ui.text_in_box(372.0f - tag_pw, 106.0f, tag_pw, 26.0f, badge_text, 12.0f, VISE_TEXT_WEIGHT_SEMIBOLD, badge_fg, VISE_TEXT_ALIGN_CENTER);

    ui.text_in_box(20.0f, 142.0f, 212.0f, 20.0f, ui.ellipsize(sub_delta, 210.0f, 13.5f, VISE_TEXT_WEIGHT_SEMIBOLD),
                   13.5f, VISE_TEXT_WEIGHT_SEMIBOLD, dc, VISE_TEXT_ALIGN_LEFT);

    // 1-Tap Passive Price Alert (-5% dip alert) toggle pill
    uint64_t existing_alert_id = 0;
    for (const auto& po : snap.pending_orders) {
        if (po.symbol == t->symbol &&
            (po.kind == PendingOrderKind::PriceAlertBelow || po.kind == PendingOrderKind::PriceAlertAbove)) {
            existing_alert_id = po.id;
            break;
        }
    }
    const bool al_on = (existing_alert_id != 0);
    ui.rect(236.0f, 141.0f, 74.0f, 22.0f, al_on ? ui::kAmberBg : ui::kRaised, 7.0f);
    ui.text_in_box(236.0f, 141.0f, 74.0f, 22.0f, al_on ? "Alert ON" : "Alert -5%",
                   10.5f, VISE_TEXT_WEIGHT_SEMIBOLD, al_on ? ui::kAmber : ui::kMist, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(234.0f, 139.0f, 78.0f, 26.0f)) {
        if (al_on) {
            engine.enqueue_command(CmdCancelPendingOrder{existing_alert_id});
            toast_text_ = "Cleared price alert on $" + t->symbol;
        } else {
            const double trig = std::max(0.50, std::round(t->price * 0.95 * 100.0) / 100.0);
            engine.enqueue_command(CmdPlacePendingOrder{PendingOrderKind::PriceAlertBelow, t->symbol, 0, 0, trig, 0});
            toast_text_ = "Price alert set: $" + t->symbol + " <= " + ui::fmt_money(trig, false);
        }
        toast_is_error_ = false;
        toast_total_sec_ = 2.6f;
        toast_remaining_sec_ = 2.6f;
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
    }

    // Compact Area / OHLC candlestick toggle pill
    ui.rect(314.0f, 141.0f, 58.0f, 22.0f, chart_candle_mode_ ? ui::kBlueBg : ui::kRaised, 7.0f);
    ui.text_in_box(314.0f, 141.0f, 58.0f, 22.0f, chart_candle_mode_ ? "OHLC" : "Line",
                   11.0f, VISE_TEXT_WEIGHT_SEMIBOLD, chart_candle_mode_ ? ui::kBlue : ui::kMist, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(312.0f, 139.0f, 62.0f, 26.0f)) {
        chart_candle_mode_ = !chart_candle_mode_;
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
    }

    const char* ax_l = "Open";
    const char* ax_m = "Mid";
    const char* ax_r = "Now";
    ui::timeframe_axis_labels(timeframe_idx_, ax_l, ax_m, ax_r);
    ui.text_in_box(20.0f, 310.0f, 60.0f, 16.0f, ax_l, 12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kDim, VISE_TEXT_ALIGN_LEFT);
    ui.text_in_box(166.0f, 310.0f, 60.0f, 16.0f, ax_m, 12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kDim, VISE_TEXT_ALIGN_CENTER);
    ui.text_in_box(312.0f, 310.0f, 60.0f, 16.0f, ax_r, 12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kDim, VISE_TEXT_ALIGN_RIGHT);

    // Gliding timeframe selector
    ui.rect(20.0f, 330.0f, 352.0f, 34.0f, ui::kPlate, 11.0f);
    static constexpr const char* kRanges[5] = {"1H", "1D", "1W", "1M", "ALL"};
    const float rw = 65.6f;
    const float tf_tx = 24.0f + static_cast<float>(timeframe_idx_) * (rw + 4.0f);
    if (!tf_pill_init_ || !ui.is_live_mouse) {
        tf_pill_x_ = tf_tx;
        tf_pill_init_ = true;
    } else {
        tf_pill_x_ = ui::anim::damp(tf_pill_x_, tf_tx, 18.0f, last_dt_);
    }
    ui.rect(tf_pill_x_, 333.0f, rw, 28.0f, ui::kWhite, 8.0f);
    for (int i = 0; i < 5; ++i) {
        const float rx = 24.0f + static_cast<float>(i) * (rw + 4.0f);
        const bool active = (timeframe_idx_ == i);
        ui.text_in_box(rx, 333.0f, rw, 28.0f, kRanges[i], 12.5f, VISE_TEXT_WEIGHT_SEMIBOLD,
                       active ? ui::kNight : ui::kMist, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(rx, 330.0f, rw, 34.0f)) {
            timeframe_idx_ = i;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
        }
    }

    // News Brief Event Card (finalized V2 editorial layout + GTA VI game-cam thumbnail + FIB heat)
    ui.rect(20.0f, 374.0f, 352.0f, 138.0f, ui::kPlate, 16.0f);

    // Resolve latest relevant headline, operational dek, timestamp, and event photo key
    const bool active_rumor = (t->active_catalyst.phase == ShockPhase::Rumor);
    std::string news_headline = !t->active_catalyst.label.empty()
                                    ? t->active_catalyst.label
                                    : (!t->catalyst_hint.empty() ? t->catalyst_hint : (t->name + " steady"));
    std::string age_str = "IV " + std::to_string(static_cast<int>(std::round(t->current_iv * 100.0))) + "%";
    const FeedPost* latest_post = nullptr;
    if (active_rumor) {
        const int secs = std::max(1, static_cast<int>(std::ceil(t->active_catalyst.delay_remaining_sec)));
        news_headline = "RUMOR: " + news_headline;
        age_str = "Breaks ~" + std::to_string(secs) + "s";
    } else {
        const auto ordered = ui::order_feed_for_display(snap.feed);
        for (const auto* fp : ordered) {
            if (fp->primary_symbol == t->symbol &&
                (fp->category == FeedCategory::Breaking ||
                 fp->category == FeedCategory::Recovery ||
                 fp->category == FeedCategory::RivalMove ||
                 fp->category == FeedCategory::SupplyChain)) {
                latest_post = fp;
                news_headline = fp->headline;
                age_str = ui::fmt_rel_age(snap.game_minutes, fp->game_minutes);
                break;
            }
        }
    }

    // Strip trailing market commentary (" — $RON -15% while...") so News Brief headline stays punchy & non-redundant
    for (std::string_view sep : {" \xE2\x80\x94 ", " -- ", " while "}) {
        if (const size_t pos = news_headline.find(sep); pos != std::string::npos && pos >= 8u) {
            news_headline.resize(pos);
            break;
        }
    }

    const ScheduledCatalyst* upcoming = nullptr;
    for (const auto& sc : snap.upcoming_catalysts) {
        if (sc.symbol == t->symbol && sc.trigger_game_minutes > snap.game_minutes) {
            upcoming = &sc;
            break;
        }
    }

    const bool has_live_shock_kind =
        (t->active_catalyst.phase != ShockPhase::None && t->active_catalyst.phase != ShockPhase::Rebounding);
    const bool show_disruption_dek =
        active_crash ||
        (t->is_disrupted && t->change_pct < -2.0) ||
        (t->active_catalyst.phase != ShockPhase::None && t->change_pct < -2.0);
    const int hp_pct = std::clamp(static_cast<int>(std::round(t->operational_health * 100.0)), 0, 100);
    std::string dek_str;
    if (active_rumor) {
        dek_str = (t->active_catalyst.expected_move_pct < 0.0)
                      ? "Bearish chatter — IV rising ahead of break"
                      : "Bullish chatter — IV rising ahead of break";
    } else if (show_disruption_dek) {
        const CatalystKind dek_kind =
            has_live_shock_kind ? t->active_catalyst.kind : CatalystKind::Explosion;
        switch (dek_kind) {
        case CatalystKind::Explosion:
        case CatalystKind::Fire:
        case CatalystKind::DebugInjected:
            if (t->sector == "Energy" || t->sector == "Fuel")
                dek_str = "Fuel deliveries halted";
            else if (t->sector == "Finance" || t->sector == "Banking")
                dek_str = "Branch under lockdown";
            else if (t->sector == "Logistics" || t->sector == "Freight")
                dek_str = "Fleet route disrupted";
            else if (t->sector == "Aviation" || t->sector == "Travel" || t->sector == "Transport")
                dek_str = "Flights disrupted";
            else
                dek_str = "Operations disrupted";
            break;
        case CatalystKind::Robbery:
            dek_str = "Police seal the branch";
            break;
        case CatalystKind::Shootout:
            dek_str = (t->sector == "Crypto") ? "Turf shootout disrupts crew" : "Armed shootout disrupts ops";
            break;
        case CatalystKind::VehicleWreck:
        case CatalystKind::VehicleHijack:
            dek_str = "Fleet route disrupted";
            break;
        case CatalystKind::SevereWeather:
            dek_str = "Storm delays active";
            break;
        case CatalystKind::PursuitChaos:
            dek_str = "VCPD lockdown active";
            break;
        default:
            dek_str = "Ops health " + std::to_string(hp_pct) + "%";
            break;
        }
    } else if (active_rebound) {
        dek_str = "Recovery underway";
    } else if (upcoming != nullptr) {
        const double hrs = std::max(0.1, (upcoming->trigger_game_minutes - snap.game_minutes) / 60.0);
        char cbuf[48]{};
        std::snprintf(cbuf, sizeof(cbuf), "%s in %.0fH", upcoming->is_earnings ? "Earnings" : "Event", std::ceil(hrs));
        dek_str = cbuf;
    } else if (t->weekly_dividend_yield_pct > 0.01) {
        char dbuf[48]{};
        std::snprintf(dbuf, sizeof(dbuf), "%s %.2f%%/wk", t->is_turf_yield ? "Turf yield" : "Dividend", t->weekly_dividend_yield_pct);
        dek_str = dbuf;
    } else {
        dek_str = "Fair value " + ui::fmt_money(t->fair_value, false);
    }

    // Resolve GTA VI game-cam thumbnail key (tier 1: ticker+event -> tier 2: poi_kind -> tier 3: catalyst -> default)
    CatalystKind thumb_kind = CatalystKind::AmbientNews;
    if (has_live_shock_kind) {
        thumb_kind = t->active_catalyst.kind;
    } else if (show_disruption_dek) {
        thumb_kind = (t->sector == "Finance" || t->sector == "Banking")
                         ? CatalystKind::Robbery
                         : CatalystKind::Explosion;
    } else if (latest_post != nullptr) {
        if (latest_post->category == FeedCategory::Breaking) {
            thumb_kind = (t->change_pct >= 0.0) ? CatalystKind::Patronage : CatalystKind::Explosion;
        } else if (latest_post->category == FeedCategory::Recovery || latest_post->category == FeedCategory::RivalMove) {
            thumb_kind = CatalystKind::Patronage;
        } else if (latest_post->category == FeedCategory::SupplyChain) {
            thumb_kind = CatalystKind::VehicleWreck;
        }
    } else if (t->change_pct >= 2.0) {
        thumb_kind = CatalystKind::Patronage;
    }
    const std::string poi_kind = (snap.nearby_poi.valid && snap.nearby_poi.symbol == t->symbol)
                                     ? snap.nearby_poi.kind
                                     : std::string{};
    const bool positive_move = (!show_disruption_dek && t->change_pct >= 0.5);
    const std::string thumb_key = event_thumbs_.resolve_key(
        t->symbol, thumb_kind, poi_kind, snap.game_minutes, positive_move);

    // Left editorial column: 2-line bold headline with inline brand wordmark/logo + clean dek & timestamp (12px gap, no bullet)
    draw_inline_brand_headline(ui, 34.0f, 389.0f, 214.0f, 22.0f, 2,
                               news_headline, t->symbol, t->name, 17.0f, 0xF5F6F8u);

    float dek_w = 0.0f, dek_h = 0.0f;
    float age_w = 0.0f, age_h = 0.0f;
    ui.measure_text(age_str, 12.0f, VISE_TEXT_WEIGHT_REGULAR, age_w, age_h);
    const float max_dek_w = std::max(72.0f, 214.0f - age_w - 12.0f);
    const std::string dek_fit = ui.ellipsize(dek_str, max_dek_w, 12.0f, VISE_TEXT_WEIGHT_REGULAR);
    ui.measure_text(dek_fit, 12.0f, VISE_TEXT_WEIGHT_REGULAR, dek_w, dek_h);
    ui.text_in_box(34.0f, 446.0f, dek_w + 4.0f, 18.0f, dek_fit, 12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::rgb_hex(0xCDD0D6), VISE_TEXT_ALIGN_LEFT);
    ui.text_in_box(34.0f + dek_w + 12.0f, 446.0f, age_w + 6.0f, 18.0f, age_str, 12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kDim, VISE_TEXT_ALIGN_LEFT);

    // Right 96x88 GTA VI game-cam thumbnail (pre-baked rounded corners + subtle glass rim)
    const bool drew_thumb = logos_.draw_logo(
        ui.draw, thumb_key, ui.sx(260.0f), ui.sy(386.0f), ui.sv(96.0f), ui.sv(88.0f), ui.eff_alpha(1.0f));
    if (!drew_thumb) {
        ui.rect(260.0f, 386.0f, 96.0f, 88.0f, ui::kRaised, 10.0f);
        draw_logo_badge(ui, t->symbol, t->accent_hex, 290.0f, 412.0f, 36.0f, 10.0f);
    }

    // Bottom FIB heat meter with shield icon
    draw_fib_meter(ui, snap.fib_heat, 34.0f, 484.0f, 322.0f, 4.0f, 9.5f, 2.5f, 12.0f);

    // Rival & Downstream Supply-Chain rows
    float link_y = 524.0f;
    if (!t->rivals.empty()) {
        const auto& riv = t->rivals.front();
        const auto* rtk = find_ticker(snap, riv.symbol);
        const bool foc = show_focus_ring() && focus_idx_ == 2;
        const bool hov = ui.hovered(20.0f, link_y, 352.0f, 56.0f);
        ui.rect(20.0f, link_y, 352.0f, 56.0f, (hov || foc) ? ui::kRaised : ui::kPlate, 14.0f);
        if (foc) ui.focus_ring(20.0f, link_y, 352.0f, 56.0f, 14.0f);
        draw_logo_badge(ui, riv.symbol, rtk ? rtk->accent_hex : std::string{}, 34.0f, link_y + 13.0f, 30.0f, 8.0f);
        ui.text_in_box(74.0f, link_y + 8.0f, 148.0f, 20.0f, rtk ? rtk->name : riv.symbol, 14.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(74.0f, link_y + 29.0f, 148.0f, 17.0f, t->sector + " rival", 12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(224.0f, link_y + 8.0f, 106.0f, 20.0f, ui::fmt_money(riv.price, false), 14.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_RIGHT);
        const ui::Color rc = riv.change_pct >= 0.0 ? ui::kMint : ui::kCoral;
        ui.text_in_box(224.0f, link_y + 29.0f, 106.0f, 17.0f, ui::fmt_pct(riv.change_pct, true), 12.0f, VISE_TEXT_WEIGHT_REGULAR, rc, VISE_TEXT_ALIGN_RIGHT);
        ui.icon_chevron_right(336.0f, link_y + 16.0f, ui::kMist);
        if (ui.clicked(20.0f, link_y, 352.0f, 56.0f)) {
            selected_symbol_ = riv.symbol;
            selected_strike_idx_ = -1;
            selected_strike_price_ = 0.0;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
        }
        link_y += 66.0f;
    }

    if (!t->downstream.empty()) {
        ui.text_in_box(20.0f, link_y + 2.0f, 92.0f, 24.0f, "Downstream", 12.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kMist, VISE_TEXT_ALIGN_LEFT);
        float dx = 114.0f;
        for (size_t di = 0; di < std::min<size_t>(2, t->downstream.size()); ++di) {
            const auto& ds = t->downstream[di];
            const std::string chip = ds.symbol + "  " + ui::fmt_pct(ds.change_pct, true);
            float cw = 0.0f, ch = 0.0f;
            ui.measure_text(chip, 11.5f, VISE_TEXT_WEIGHT_SEMIBOLD, cw, ch);
            const float bw = std::clamp(cw + 16.0f, 84.0f, 124.0f);
            if (dx + bw > 372.0f) break;
            const bool dhov = ui.hovered(dx, link_y, bw, 26.0f);
            ui.rect(dx, link_y, bw, 26.0f, dhov ? ui::kHover : ui::kRaised, 7.0f);
            ui.text_in_box(dx, link_y, bw, 26.0f, chip, 11.5f, VISE_TEXT_WEIGHT_SEMIBOLD,
                           ds.change_pct >= 0.0 ? ui::kMint : ui::kCoral, VISE_TEXT_ALIGN_CENTER);
            if (ui.clicked(dx, link_y, bw, 26.0f)) {
                selected_symbol_ = ds.symbol;
                selected_strike_idx_ = -1;
                selected_strike_price_ = 0.0;
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
            }
            dx += bw + 6.0f;
        }
    }

    const float action_y = 634.0f;
    const bool bs_foc = show_focus_ring() && focus_idx_ == 1;
    const bool bs_hov = ui.hovered(20.0f, action_y, 170.0f, 48.0f);
    ui.rect(20.0f, action_y, 170.0f, 48.0f, (bs_hov || bs_foc) ? ui::kHover : ui::kRaised, 12.0f);
    if (bs_foc) ui.focus_ring(20.0f, action_y, 170.0f, 48.0f, 12.0f);
    ui.text_in_box(20.0f, action_y, 170.0f, 48.0f, "Buy shares", 14.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(20.0f, action_y, 170.0f, 48.0f)) {
        shares_sell_mode_ = false;
        transition_phone_screen_locked(PhoneScreen::SharesTicket, 1);
        focus_idx_ = 2;
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
    }

    const bool opt_foc = show_focus_ring() && focus_idx_ == 0;
    const bool opt_hov = ui.hovered(202.0f, action_y, 170.0f, 48.0f);
    ui.rect(202.0f, action_y, 170.0f, 48.0f, opt_hov ? ui::rgb_hex(0xE0E3E8) : ui::kWhite, 12.0f);
    if (opt_foc) ui.focus_ring(200.0f, action_y - 2.0f, 174.0f, 52.0f, 13.0f);
    ui.text_in_box(202.0f, action_y, 170.0f, 48.0f, "Trade options", 14.5f, VISE_TEXT_WEIGHT_BOLD, ui::kNight, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(202.0f, action_y, 170.0f, 48.0f)) {
        options_back_screen_ = PhoneScreen::TickerDetail;
        transition_phone_screen_locked(PhoneScreen::OptionsChain, 1);
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
    }
}

// ---------- Shares Buy/Sell Ticket ----------
void HoodwinkOverlay::render_phone_shares(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine)
{
    const UiTickerView* t = find_ticker(snap, selected_symbol_);
    if (!t) return;

    if (ui.hovered(12.0f, 48.0f, 44.0f, 44.0f))
        ui.rect(14.0f, 52.0f, 36.0f, 36.0f, ui::kRaised, 10.0f);
    ui.icon_back(22.0f, 58.0f, ui::kWhite);
    if (ui.clicked(12.0f, 48.0f, 44.0f, 44.0f)) {
        transition_phone_screen_locked(PhoneScreen::TickerDetail, -1);
        return;
    }

    ui.text_in_box(68.0f, 56.0f, 252.0f, 28.0f, t->symbol + " shares", 18.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);

    if (ui.hovered(342.0f, 50.0f, 34.0f, 38.0f))
        ui.rect(344.0f, 52.0f, 30.0f, 34.0f, ui::kRaised, 9.0f);
    ui.icon_close(347.0f, 58.0f, ui::kMist);
    if (ui.clicked(342.0f, 50.0f, 34.0f, 38.0f)) {
        mode_ = OverlayMode::Hidden;
        opened_from_native_phone_ = false;
        return;
    }

    draw_logo_badge(ui, t->symbol, t->accent_hex, 20.0f, 108.0f, 36.0f, 10.0f);
    ui.text_in_box(68.0f, 106.0f, 200.0f, 21.0f, t->name, 14.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
    int32_t held_qty = 0;
    for (const auto& sp : snap.share_positions) {
        if (sp.symbol == t->symbol)
            held_qty = sp.unlocked_quantity;
    }
    const std::string sub = ui::fmt_money(t->price, false) + " spot" + (held_qty > 0 ? ("  ·  " + std::to_string(held_qty) + " owned") : "");
    ui.text_in_box(68.0f, 127.0f, 280.0f, 18.0f, sub, 12.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);

    // Gliding Buy/Sell toggle thumb
    ui.rect(20.0f, 160.0f, 352.0f, 52.0f, ui::kPlate, 12.0f);
    if (show_focus_ring() && focus_idx_ == 0) ui.focus_ring(20.0f, 160.0f, 352.0f, 52.0f, 12.0f);
    const float sh_target = shares_sell_mode_ ? 196.0f : 24.0f;
    if (!shares_pill_init_ || !ui.is_live_mouse) {
        shares_pill_x_ = sh_target;
        shares_pill_init_ = true;
    } else {
        shares_pill_x_ = ui::anim::damp(shares_pill_x_, sh_target, 18.0f, last_dt_);
    }
    ui.rect(shares_pill_x_, 164.0f, 172.0f, 44.0f, ui::kWhite, 8.0f);
    ui.text_in_box(24.0f, 164.0f, 172.0f, 44.0f, "Buy", 14.0f, VISE_TEXT_WEIGHT_BOLD, shares_sell_mode_ ? ui::kMist : ui::kNight, VISE_TEXT_ALIGN_CENTER);
    ui.text_in_box(196.0f, 164.0f, 172.0f, 44.0f, "Sell", 14.0f, VISE_TEXT_WEIGHT_BOLD, shares_sell_mode_ ? ui::kNight : ui::kMist, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(24.0f, 164.0f, 172.0f, 44.0f)) shares_sell_mode_ = false;
    if (ui.clicked(196.0f, 164.0f, 172.0f, 44.0f)) shares_sell_mode_ = true;

    const int32_t max_sh = compute_max_shares(snap, *t, shares_sell_mode_);
    const int32_t eff_qty = shares_sell_mode_ ? std::min(share_quantity_, std::max(1, held_qty)) : share_quantity_;
    const bool limit_buy = !shares_sell_mode_ && shares_limit_mode_;
    const double exec_px = limit_buy ? share_limit_price(t->price) : t->price;
    const double est_total = exec_px * static_cast<double>(eff_qty);
    ui.text_in_box(20.0f, 222.0f, 210.0f, 18.0f, shares_sell_mode_ ? "Estimated proceeds" : "Estimated total", 12.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kMist, VISE_TEXT_ALIGN_LEFT);
    const std::string max_note = shares_sell_mode_
                                     ? ("Max " + std::to_string(held_qty) + " owned")
                                     : ("Max " + ui::fmt_commas_fixed(static_cast<double>(max_sh), 0) + " affordable");
    ui.text_in_box(210.0f, 222.0f, 162.0f, 18.0f, max_note, 11.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kMint, VISE_TEXT_ALIGN_RIGHT);
    ui.text_in_box(20.0f, 240.0f, 352.0f, 40.0f, ui::fmt_money(est_total, false), 34.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);

    // Interactive Quantity Card: Hold-to-Accelerate - / +  +  Onboarding-style Draggable Slider  +  % Presets!
    const bool qty_foc = show_focus_ring() && focus_idx_ == 1;
    ui.rect(20.0f, 288.0f, 352.0f, 114.0f, ui::kPlate, 14.0f);
    if (qty_foc) ui.focus_ring(19.0f, 287.0f, 354.0f, 116.0f, 15.0f);

    // Row 1: Holdable [-]   N shares   Holdable [+]
    const bool sh_m_hov = ui.hovered(30.0f, 297.0f, 34.0f, 28.0f);
    ui.rect(30.0f, 297.0f, 34.0f, 28.0f, sh_m_hov ? ui::kHover : ui::kRaised, 8.0f);
    ui.text_in_box(30.0f, 297.0f, 34.0f, 28.0f, "-", 15.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
    if (const int32_t dm = hold_stepper_delta(ui, 105, 26.0f, 294.0f, 42.0f, 34.0f, max_sh); dm > 0) {
        share_quantity_ = std::max(1, share_quantity_ - dm);
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.22f);
    }

    const std::string sh_qty_lbl = ui::fmt_commas_fixed(static_cast<double>(eff_qty), 0) +
                                   (eff_qty == 1 ? " share" : " shares");
    ui.text_in_box(70.0f, 297.0f, 252.0f, 28.0f, sh_qty_lbl, 15.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);

    const bool sh_p_hov = ui.hovered(328.0f, 297.0f, 34.0f, 28.0f);
    ui.rect(328.0f, 297.0f, 34.0f, 28.0f, sh_p_hov ? ui::kHover : ui::kRaised, 8.0f);
    ui.text_in_box(328.0f, 297.0f, 34.0f, 28.0f, "+", 15.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
    if (const int32_t dp = hold_stepper_delta(ui, 106, 324.0f, 294.0f, 42.0f, 34.0f, max_sh); dp > 0) {
        share_quantity_ = std::min(max_sh, share_quantity_ + dp);
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.22f);
    }

    // Row 2: Onboarding-style Draggable Slider (1 .. max_sh)
    const uint32_t sh_accent = shares_sell_mode_ ? 0xFF6F79u : 0x45EBB0u;
    if (draw_qty_slider(ui, 201, 32.0f, 338.0f, 328.0f, share_quantity_, 1, max_sh, sh_accent, qty_foc)) {
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.15f);
    }

    // Row 3: Dynamic Wealth-Aware Quick Presets (10%, 25%, 50%, MAX)
    const int32_t preset_vals[4] = {
        std::max(1, max_sh / 10),
        std::max(1, max_sh / 4),
        std::max(1, max_sh / 2),
        max_sh
    };
    static constexpr const char* kPresetLbl[4] = {"10%", "25%", "50%", "MAX"};
    for (int i = 0; i < 4; ++i) {
        const float cx = 30.0f + static_cast<float>(i) * 85.0f;
        const bool sel = (eff_qty == preset_vals[i]);
        const bool chov = ui.hovered(cx, 360.0f, 77.0f, 32.0f);
        ui.rect(cx, 360.0f, 77.0f, 32.0f, sel ? ui::kWhite : (chov ? ui::kHover : ui::kRaised), 8.0f);
        ui.text_in_box(cx, 360.0f, 77.0f, 32.0f, kPresetLbl[i], 12.5f, VISE_TEXT_WEIGHT_BOLD,
                       sel ? ui::kNight : (i == 3 ? ui::kMint : ui::kWhite), VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(cx, 360.0f, 77.0f, 32.0f)) {
            share_quantity_ = preset_vals[i];
            qty_slider_knob_scale_ = 1.20f;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
        }
    }

    ui.rect(20.0f, 412.0f, 352.0f, 168.0f, ui::kPlate, 16.0f);
    auto row = [&](float y, const char* l, const std::string& r) {
        ui.text_in_box(36.0f, y, 160.0f, 20.0f, l, 13.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(196.0f, y, 160.0f, 20.0f, r, 13.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_RIGHT);
    };
    if (!shares_sell_mode_) {
        ui.text_in_box(36.0f, 424.0f, 120.0f, 22.0f, "Order type", 13.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
        ui.rect(202.0f, 422.0f, 74.0f, 24.0f, !shares_limit_mode_ ? ui::kWhite : ui::kRaised, 7.0f);
        ui.text_in_box(202.0f, 422.0f, 74.0f, 24.0f, "Market", 11.5f, VISE_TEXT_WEIGHT_BOLD, !shares_limit_mode_ ? ui::kNight : ui::kMist, VISE_TEXT_ALIGN_CENTER);
        ui.rect(280.0f, 422.0f, 76.0f, 24.0f, shares_limit_mode_ ? ui::kMint : ui::kRaised, 7.0f);
        ui.text_in_box(280.0f, 422.0f, 76.0f, 24.0f, "Limit -5%", 11.5f, VISE_TEXT_WEIGHT_BOLD, shares_limit_mode_ ? ui::kNight : ui::kMist, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(200.0f, 420.0f, 78.0f, 28.0f)) { shares_limit_mode_ = false; push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f); }
        if (ui.clicked(278.0f, 420.0f, 80.0f, 28.0f)) { shares_limit_mode_ = true; push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f); }
    } else {
        row(424.0f, "Order type", "Market sell");
    }
    row(454.0f, "Quantity", ui::fmt_commas_fixed(static_cast<double>(eff_qty), 0) + " shares");
    row(482.0f, limit_buy ? "Limit trigger (-5%)" : "Market price", ui::fmt_money(exec_px, false));
    ui.rect(36.0f, 508.0f, 320.0f, 1.0f, ui::kLine, 0.0f);
    row(518.0f, "BuckMe balance", ui::fmt_money(snap.cash_available, false));
    const double after_bal = shares_sell_mode_ ? (snap.cash_available + est_total) : (snap.cash_available - est_total);
    row(546.0f, shares_sell_mode_ ? "After sale" : (limit_buy ? "After fill at limit" : "After purchase"), ui::fmt_money(after_bal, false));

    const bool can_submit = shares_sell_mode_ ? (held_qty > 0) : (snap.cash_available + 1e-6 >= est_total);
    const ui::Color cta_bg = can_submit ? (shares_sell_mode_ ? ui::kCoral : (limit_buy ? ui::kMint : ui::kWhite)) : ui::kRaised;
    const ui::Color cta_fg = can_submit ? ui::kNight : ui::kDim;
    ui.rect(20.0f, 640.0f, 352.0f, 48.0f, cta_bg, 12.0f);
    if (show_focus_ring() && focus_idx_ == 2) ui.focus_ring(18.0f, 638.0f, 356.0f, 52.0f, 13.0f);
    const std::string cta_lbl = shares_sell_mode_ ? "Confirm share sale"
                                                  : (limit_buy ? ("Place Limit Buy @ " + ui::fmt_money(exec_px, false)) : "Confirm share purchase");
    ui.text_in_box(20.0f, 640.0f, 352.0f, 48.0f, cta_lbl, 14.5f, VISE_TEXT_WEIGHT_BOLD, cta_fg, VISE_TEXT_ALIGN_CENTER);
    if (can_submit && ui.clicked(20.0f, 640.0f, 352.0f, 48.0f))
        submit_share_order(engine, snap, *t);
}

// ---------- After · 05 / Order Filled (Async Submitting -> Animated Fill / Rejected) ----------
void HoodwinkOverlay::render_phone_filled(LayoutCtx& ui, const UiSnapshot& snap)
{
    if (ui.hovered(12.0f, 48.0f, 44.0f, 44.0f))
        ui.rect(14.0f, 52.0f, 36.0f, 36.0f, ui::kRaised, 10.0f);
    ui.icon_back(22.0f, 58.0f, ui::kWhite);
    if (ui.clicked(12.0f, 48.0f, 44.0f, 44.0f)) {
        transition_phone_screen_locked(PhoneScreen::TickerDetail, -1);
        return;
    }

    const char* hdr_txt = order_submitting_ ? "Submitting..." : (last_receipt_.is_error ? "Order rejected" : "Order filled");
    ui.text_in_box(68.0f, 56.0f, 232.0f, 28.0f, hdr_txt, 18.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
    ui.icon_bell(311.0f, 58.0f, ui::kWhite, has_unread_feed_locked(snap));
    if (ui.clicked(306.0f, 50.0f, 34.0f, 38.0f)) {
        transition_phone_screen_locked(PhoneScreen::Feed, 1);
        return;
    }
    ui.icon_close(347.0f, 58.0f, ui::kMist);
    if (ui.clicked(342.0f, 50.0f, 34.0f, 38.0f)) {
        mode_ = OverlayMode::Hidden;
        opened_from_native_phone_ = false;
        return;
    }

    if (order_submitting_) {
        const float pulse = 0.5f + 0.5f * std::sin(anim_time_sec_ * 7.5f);
        ui.circle(196.0f, 168.0f, 34.0f + pulse * 6.0f, ui::kAmber.with_alpha(0.16f));
        ui.circle(196.0f, 168.0f, 28.0f, ui::kAmberBg);
        ui.rect_outline(168.0f, 140.0f, 56.0f, 56.0f, ui::kAmber.with_alpha(0.55f + 0.45f * pulse), 28.0f, 2.0f);
        const int dots = (static_cast<int>(anim_time_sec_ * 3.5f) % 3) + 1;
        std::string sub_title = "Submitting via BuckMe";
        sub_title.append(static_cast<size_t>(dots), '.');
        ui.text_in_box(20.0f, 216.0f, 352.0f, 36.0f, sub_title, 22.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
        ui.text_in_box(20.0f, 252.0f, 352.0f, 24.0f, last_receipt_.company_name, 14.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_CENTER);
    } else {
        const float anim_e = ui::anim::ease_out_cubic(receipt_anim_t_);
        const ui::Color circ_bg = last_receipt_.is_error ? ui::kRust : ui::kPine;
        const ui::Color circ_fg = last_receipt_.is_error ? ui::kCoral : ui::kMint;

        // Expanding ripple ring
        if (receipt_anim_t_ < 0.98f) {
            const float rip_r = 28.0f + 32.0f * anim_e;
            ui.rect_outline(196.0f - rip_r, 168.0f - rip_r, rip_r * 2.0f, rip_r * 2.0f,
                            circ_fg.with_alpha((1.0f - anim_e) * 0.65f), rip_r, 2.0f);
        }
        ui.circle(196.0f, 168.0f, 28.0f, circ_bg);
        if (last_receipt_.is_error) {
            ui.rect_outline(168.0f, 140.0f, 56.0f, 56.0f, ui::kCoral.with_alpha(0.70f), 28.0f, 1.5f);
            ui.icon_close(184.0f, 156.0f, circ_fg);
        } else {
            ui.icon_check_progress(196.0f, 168.0f, circ_fg, anim_e);
        }

        const std::string title = last_receipt_.title.empty() ? "Purchase complete" : last_receipt_.title;
        ui.text_in_box(20.0f, 216.0f, 352.0f, 36.0f, title, 25.0f, VISE_TEXT_WEIGHT_BOLD,
                       last_receipt_.is_error ? ui::kCoral : ui::kWhite, VISE_TEXT_ALIGN_CENTER);
        ui.text_in_box(20.0f, 252.0f, 352.0f, 24.0f, last_receipt_.company_name, 14.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_CENTER);
    }

    ui.rect(20.0f, 304.0f, 352.0f, 179.0f, ui::kPlate, 16.0f);
    if (last_receipt_.is_error)
        ui.rect_outline(20.0f, 304.0f, 352.0f, 179.0f, ui::kCoral.with_alpha(0.55f), 16.0f, 1.25f);
    auto row = [&](float y, const std::string& l, const std::string& r) {
        ui.text_in_box(36.0f, y, 160.0f, 20.0f, l, 13.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(196.0f, y, 160.0f, 20.0f, r, 13.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_RIGHT);
    };
    row(324.0f, "Instrument", last_receipt_.instrument);
    row(359.0f, "Quantity", last_receipt_.quantity);
    row(394.0f, order_submitting_ ? "Est. price" : "Filled at", last_receipt_.fill_price);
    ui.rect(36.0f, 425.0f, 320.0f, 1.0f, ui::kLine, 0.0f);
    row(438.0f, last_receipt_.total_label.empty() ? "Paid" : last_receipt_.total_label, last_receipt_.total_value);

    const std::string sym = last_receipt_.symbol.empty() ? selected_symbol_ : last_receipt_.symbol;
    const bool back_foc = show_focus_ring() && (last_receipt_.is_error || focus_idx_ == 0);
    ui.rect(20.0f, 510.0f, 352.0f, 48.0f, ui::kWhite, 12.0f);
    if (back_foc) ui.focus_ring(18.0f, 508.0f, 356.0f, 52.0f, 13.0f);
    ui.text_in_box(20.0f, 510.0f, 352.0f, 48.0f, "Back to " + sym, 15.0f, VISE_TEXT_WEIGHT_BOLD, ui::kNight, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(20.0f, 510.0f, 352.0f, 48.0f)) {
        transition_phone_screen_locked(PhoneScreen::TickerDetail, -1);
        return;
    }

    float note_y = 574.0f;
    if (!last_receipt_.is_error) {
        const bool tr_foc = show_focus_ring() && focus_idx_ == 1;
        const bool tr_hov = ui.hovered(20.0f, 568.0f, 352.0f, 44.0f);
        ui.rect(20.0f, 568.0f, 352.0f, 44.0f, (tr_hov || tr_foc) ? ui::kHover : ui::kRaised, 12.0f);
        if (tr_foc) ui.focus_ring(19.0f, 567.0f, 354.0f, 46.0f, 13.0f);
        ui.text_in_box(20.0f, 568.0f, 352.0f, 44.0f, "View active trades & history", 14.0f, VISE_TEXT_WEIGHT_BOLD, ui::kMint, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(20.0f, 568.0f, 352.0f, 44.0f)) {
            portfolio_subtab_ = 0;
            transition_phone_screen_locked(PhoneScreen::Portfolio, 1);
            push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.35f);
            return;
        }
        note_y = 624.0f;
    }

    if (!last_receipt_.footer_note.empty()) {
        ui.text_wrapped(20.0f, note_y, 352.0f, 20.0f, 2, last_receipt_.footer_note, 13.0f, VISE_TEXT_WEIGHT_REGULAR,
                        last_receipt_.is_error ? ui::kCoral : ui::kMist);
    }
}

// ---------- After · 08 / Options Chain (Greeks Toggle, ITM/OTM, Writer BE, Ticker Switcher) ----------
void HoodwinkOverlay::render_phone_options(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine)
{
    const UiTickerView* t = find_ticker(snap, selected_symbol_);
    if (!t) return;

    if (ui.hovered(12.0f, 48.0f, 40.0f, 42.0f))
        ui.rect(14.0f, 51.0f, 34.0f, 36.0f, ui::kRaised, 10.0f);
    ui.icon_back(21.0f, 57.0f, ui::kWhite);
    if (ui.clicked(12.0f, 48.0f, 40.0f, 42.0f)) {
        const PhoneScreen dst = (options_back_screen_ == PhoneScreen::OptionsChain)
                                    ? PhoneScreen::TickerDetail
                                    : options_back_screen_;
        transition_phone_screen_locked(dst, -1);
        return;
    }

    // Quick ticker switcher pill < SYM >
    auto cycle_ticker = [&](int delta) {
        if (snap.tickers.empty()) return;
        int cur = 0;
        for (int i = 0; i < static_cast<int>(snap.tickers.size()); ++i)
            if (snap.tickers[static_cast<size_t>(i)].symbol == t->symbol) cur = i;
        const int n = static_cast<int>(snap.tickers.size());
        const int nxt = (cur + delta + n) % n;
        selected_symbol_ = snap.tickers[static_cast<size_t>(nxt)].symbol;
        selected_strike_idx_ = -1;
        selected_strike_price_ = 0.0;
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
    };

    // Header focus highlight when controller navigates up to ticker/Greeks row
    const bool hdr_foc = show_focus_ring() && options_focus_zone_ == 0;
    if (hdr_foc) {
        ui.focus_ring(52.0f, 51.0f, 253.0f, 34.0f, 9.0f);
    }

    const bool prev_hov = ui.hovered(54.0f, 54.0f, 24.0f, 28.0f);
    ui.rect(54.0f, 54.0f, 24.0f, 28.0f, prev_hov ? ui::kHover : ui::kPlate, 7.0f);
    ui.text_in_box(54.0f, 54.0f, 24.0f, 28.0f, "<", 13.0f, VISE_TEXT_WEIGHT_BOLD, hdr_foc ? ui::kMint : ui::kMist, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(54.0f, 54.0f, 24.0f, 28.0f)) { cycle_ticker(-1); return; }

    ui.text_in_box(80.0f, 54.0f, 132.0f, 28.0f, t->symbol + " options", 16.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);

    const bool next_hov = ui.hovered(214.0f, 54.0f, 24.0f, 28.0f);
    ui.rect(214.0f, 54.0f, 24.0f, 28.0f, next_hov ? ui::kHover : ui::kPlate, 7.0f);
    ui.text_in_box(214.0f, 54.0f, 24.0f, 28.0f, ">", 13.0f, VISE_TEXT_WEIGHT_BOLD, hdr_foc ? ui::kMint : ui::kMist, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(214.0f, 54.0f, 24.0f, 28.0f)) { cycle_ticker(+1); return; }

    // Greeks toggle button
    const bool gr_hov = ui.hovered(244.0f, 54.0f, 58.0f, 28.0f);
    ui.rect(244.0f, 54.0f, 58.0f, 28.0f, show_greeks_ ? ui::kBlueBg : (gr_hov ? ui::kHover : ui::kPlate), 8.0f);
    if (show_greeks_) ui.rect_outline(244.0f, 54.0f, 58.0f, 28.0f, ui::kBlue.with_alpha(0.65f), 8.0f, 1.0f);
    ui.text_in_box(244.0f, 54.0f, 58.0f, 28.0f, "Greeks", 11.5f, VISE_TEXT_WEIGHT_SEMIBOLD,
                   show_greeks_ ? ui::kBlue : ui::kMist, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(244.0f, 54.0f, 58.0f, 28.0f)) {
        show_greeks_ = !show_greeks_;
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
    }

    ui.icon_bell(311.0f, 58.0f, ui::kWhite, has_unread_feed_locked(snap));
    if (ui.clicked(306.0f, 50.0f, 34.0f, 38.0f)) {
        transition_phone_screen_locked(PhoneScreen::Feed, 1);
        return;
    }
    ui.icon_close(347.0f, 58.0f, ui::kMist);
    if (ui.clicked(342.0f, 50.0f, 34.0f, 38.0f)) {
        mode_ = OverlayMode::Hidden;
        opened_from_native_phone_ = false;
        return;
    }

    double exp_h = 24.0;
    if (!snap.expiry_hours.empty()) {
        expiry_idx_ = std::clamp(expiry_idx_, 0, static_cast<int32_t>(snap.expiry_hours.size()) - 1);
        exp_h = snap.expiry_hours[static_cast<size_t>(expiry_idx_)];
    }

    const OptionKind kind = (option_strategy_ == OptionStrategy::BuyCall ||
                             option_strategy_ == OptionStrategy::SellCoveredCall)
                                ? OptionKind::Call : OptionKind::Put;
    const bool is_writing = (option_strategy_ == OptionStrategy::SellCoveredCall ||
                             option_strategy_ == OptionStrategy::SellCashSecuredPut);
    const UiOptionChainView& chain = cached_option_chain_locked(engine, snap.revision, t->symbol, kind, exp_h, 3);

    draw_logo_badge(ui, t->symbol, t->accent_hex, 20.0f, 95.0f, 34.0f, 9.0f);
    ui.text_in_box(62.0f, 93.0f, 160.0f, 19.0f, ui.ellipsize(t->name, 158.0f, 13.5f, VISE_TEXT_WEIGHT_SEMIBOLD), 13.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
    ui.text_in_box(62.0f, 113.0f, 116.0f, 17.0f, ui::fmt_money(t->price, false) + " spot", 12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);

    // Styled clickable Expiry pill button (also X on gamepad)
    const bool exp_hov = ui.hovered(226.0f, 98.0f, 74.0f, 28.0f);
    ui.rect(226.0f, 98.0f, 74.0f, 28.0f, exp_hov ? ui::kHover : ui::kRaised, 8.0f);
    ui.rect_outline(226.0f, 98.0f, 74.0f, 28.0f, ui::kLine, 8.0f, 1.0f);
    const std::string exp_lbl = show_focus_ring() ? ("X " + ui::fmt_expiry(exp_h)) : (ui::fmt_expiry(exp_h) + " exp");
    ui.text_in_box(226.0f, 98.0f, 74.0f, 28.0f, exp_lbl, 12.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
    if (!snap.expiry_hours.empty() && ui.clicked(226.0f, 95.0f, 74.0f, 34.0f)) {
        expiry_idx_ = (expiry_idx_ + 1) % static_cast<int32_t>(snap.expiry_hours.size());
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
    }

    const int iv_pct = static_cast<int>(std::round(t->current_iv * 100.0));
    const ui::Color iv_bg = t->iv_elevated ? ui::kAmberBg : ui::kBlueBg;
    const ui::Color iv_fg = t->iv_elevated ? ui::kAmber : ui::kBlue;
    ui.rect(306.0f, 98.0f, 66.0f, 28.0f, iv_bg, 8.0f);
    ui.text_in_box(306.0f, 98.0f, 66.0f, 28.0f, "IV " + std::to_string(iv_pct) + "%", 12.0f, VISE_TEXT_WEIGHT_SEMIBOLD, iv_fg, VISE_TEXT_ALIGN_CENTER);

    // Gliding strategy selector (y = 136..176)
    const bool strat_foc = show_focus_ring() && options_focus_zone_ == 1;
    ui.rect(20.0f, 136.0f, 352.0f, 40.0f, ui::kPlate, 11.0f);
    if (strat_foc) ui.focus_ring(19.0f, 135.0f, 354.0f, 42.0f, 12.0f);
    if (snap.phase2_writing_enabled) {
        static constexpr const char* kStratLabels[4] = {"Buy call", "Buy put", "Sell CC", "Sell CSP"};
        const float sw = 84.0f;
        const int si = std::clamp(static_cast<int>(option_strategy_), 0, 3);
        const float st_tx = 24.0f + static_cast<float>(si) * (sw + 2.66f);
        if (!strat_pill_init_ || !ui.is_live_mouse) {
            strat_pill_x_ = st_tx;
            strat_pill_init_ = true;
        } else {
            strat_pill_x_ = ui::anim::damp(strat_pill_x_, st_tx, 18.0f, last_dt_);
        }
        ui.rect(strat_pill_x_, 140.0f, sw, 32.0f, ui::kWhite, 8.0f);
        for (int i = 0; i < 4; ++i) {
            const float sx = 24.0f + static_cast<float>(i) * (sw + 2.66f);
            const bool active = (si == i);
            ui.text_in_box(sx, 140.0f, sw, 32.0f, kStratLabels[i], 12.0f, VISE_TEXT_WEIGHT_BOLD,
                           active ? ui::kNight : ui::kMist, VISE_TEXT_ALIGN_CENTER);
            if (ui.clicked(sx, 136.0f, sw, 40.0f)) {
                option_strategy_ = static_cast<OptionStrategy>(i);
                selected_strike_idx_ = -1;
                selected_strike_price_ = 0.0;
                push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.35f);
            }
        }
    } else {
        const bool is_put = (kind == OptionKind::Put);
        const float st_tx = is_put ? 196.0f : 24.0f;
        if (!strat_pill_init_ || !ui.is_live_mouse) {
            strat_pill_x_ = st_tx;
            strat_pill_init_ = true;
        } else {
            strat_pill_x_ = ui::anim::damp(strat_pill_x_, st_tx, 18.0f, last_dt_);
        }
        ui.rect(strat_pill_x_, 140.0f, 172.0f, 32.0f, ui::kWhite, 8.0f);
        ui.text_in_box(24.0f, 140.0f, 172.0f, 32.0f, "Buy call", 13.5f, VISE_TEXT_WEIGHT_BOLD, is_put ? ui::kMist : ui::kNight, VISE_TEXT_ALIGN_CENTER);
        ui.text_in_box(196.0f, 140.0f, 172.0f, 32.0f, "Buy put", 13.5f, VISE_TEXT_WEIGHT_BOLD, is_put ? ui::kNight : ui::kMist, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(24.0f, 136.0f, 172.0f, 40.0f)) {
            option_strategy_ = OptionStrategy::BuyCall;
            selected_strike_idx_ = -1;
            selected_strike_price_ = 0.0;
        }
        if (ui.clicked(196.0f, 136.0f, 172.0f, 40.0f)) {
            option_strategy_ = OptionStrategy::BuyPut;
            selected_strike_idx_ = -1;
            selected_strike_price_ = 0.0;
        }
    }

    // Plain-English Strategy Explainer Strip (teaches beginners in 1 glance!)
    const ui::Color exp_bg = (option_strategy_ == OptionStrategy::BuyPut) ? ui::kRust
                             : (option_strategy_ == OptionStrategy::BuyCall ? ui::kPine : ui::kBlueBg);
    const ui::Color exp_fg = (option_strategy_ == OptionStrategy::BuyPut) ? ui::kCoral
                             : (option_strategy_ == OptionStrategy::BuyCall ? ui::kMint : ui::kBlue);
    ui.rect(20.0f, 182.0f, 352.0f, 24.0f, exp_bg, 7.0f);
    ui.text_in_box(26.0f, 182.0f, 340.0f, 24.0f,
                   ui::strategy_plain_hint(option_strategy_, t->symbol),
                   11.5f, VISE_TEXT_WEIGHT_SEMIBOLD, exp_fg, VISE_TEXT_ALIGN_CENTER);

    ui.text_in_box(28.0f, 212.0f, 96.0f, 16.0f, "Strike", 11.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kMist, VISE_TEXT_ALIGN_LEFT);
    ui.text_in_box(126.0f, 212.0f, 128.0f, 16.0f, "Breakeven", 11.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kMist, VISE_TEXT_ALIGN_CENTER);
    ui.text_in_box(254.0f, 212.0f, 108.0f, 16.0f, is_writing ? "Credit / ct" : "Cost / ct", 11.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kMist, VISE_TEXT_ALIGN_RIGHT);

    const int32_t n_strikes = static_cast<int32_t>(chain.strikes.size());
    if (n_strikes == 0) return;

    const int32_t count = std::min<int32_t>(6, n_strikes);
    const int32_t start_i = (n_strikes > 6) ? (n_strikes - 6) / 2 : 0;

    selected_strike_idx_ = resolve_strike_index(chain);
    const auto& cur_sel = chain.strikes[static_cast<size_t>(selected_strike_idx_)];
    if (selected_strike_price_ <= 0.01)
        selected_strike_price_ = cur_sel.strike;

    const bool bearish_accent = (option_strategy_ == OptionStrategy::BuyPut);
    const ui::Color sel_bg = bearish_accent ? ui::kRust : ui::kPine;
    const ui::Color sel_fg = bearish_accent ? ui::kCoral : ui::kMint;

    const float row_h = show_greeks_ ? 36.0f : 40.0f;
    float y = 232.0f;
    bool spot_drawn = false;
    for (int32_t i = start_i; i < start_i + count; ++i) {
        const auto& q = chain.strikes[static_cast<size_t>(i)];
        if (!spot_drawn && q.strike > chain.spot_price) {
            ui.rect(20.0f, y + 9.0f, 108.0f, 1.0f, ui::kLine, 0.0f);
            ui.text_in_box(130.0f, y, 132.0f, 18.0f, t->symbol + " " + ui::fmt_money(chain.spot_price, false),
                           11.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kBlue, VISE_TEXT_ALIGN_CENTER);
            ui.rect(264.0f, y + 9.0f, 108.0f, 1.0f, ui::kLine, 0.0f);
            y += 19.0f;
            spot_drawn = true;
        }

        const bool sel = (i == selected_strike_idx_);
        const bool hov = ui.hovered(20.0f, y, 352.0f, row_h);
        if (sel) {
            ui.rect(20.0f, y, 352.0f, row_h, sel_bg, 10.0f);
            if (show_focus_ring() && options_focus_zone_ == 2) ui.focus_ring(20.0f, y, 352.0f, row_h, 10.0f);
        } else if (hov) {
            ui.rect(20.0f, y, 352.0f, row_h, ui::kPlate, 10.0f);
        }

        const double contract_px = is_writing ? q.contract_bid : q.contract_ask;
        const double shown_be = is_writing ? q.writer_breakeven : q.breakeven;
        const double pct_be = (chain.spot_price > 1e-4)
                                  ? ((shown_be - chain.spot_price) / chain.spot_price) * 100.0
                                  : 0.0;

        ui.text_in_box(28.0f, y, 60.0f, row_h, ui::fmt_strike(q.strike), 13.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);

        // Compact ITM / OTM badge
        const ui::Color m_bg = q.in_the_money ? ui::kPine : ui::kRaised;
        const ui::Color m_fg = q.in_the_money ? ui::kMint : ui::kDim;
        ui.rect(88.0f, y + (row_h - 18.0f) * 0.5f, 34.0f, 18.0f, m_bg, 5.0f);
        ui.text_in_box(88.0f, y + (row_h - 18.0f) * 0.5f, 34.0f, 18.0f, q.in_the_money ? "ITM" : "OTM",
                       11.0f, VISE_TEXT_WEIGHT_BOLD, m_fg, VISE_TEXT_ALIGN_CENTER);

        const std::string be_txt = ui::fmt_money(shown_be, false) + " (" + ui::fmt_pct_1dec(pct_be, true) + ")";
        ui.text_in_box(126.0f, y, 132.0f, row_h,
                       ui.ellipsize(be_txt, 130.0f, 11.5f, VISE_TEXT_WEIGHT_REGULAR),
                       11.5f, VISE_TEXT_WEIGHT_REGULAR, sel ? ui::kWhite : ui::kMist, VISE_TEXT_ALIGN_CENTER);
        ui.text_in_box(258.0f, y, 104.0f, row_h, ui::fmt_money(contract_px, false), 13.5f, VISE_TEXT_WEIGHT_SEMIBOLD,
                       sel ? sel_fg : ui::kWhite, VISE_TEXT_ALIGN_RIGHT);

        if (ui.clicked(20.0f, y, 352.0f, row_h)) {
            selected_strike_idx_ = i;
            selected_strike_price_ = q.strike;
            options_focus_zone_ = 2;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
        }
        y += row_h;
    }

    const auto& sq = chain.strikes[static_cast<size_t>(selected_strike_idx_)];

    // Optional inline Greeks strip for selected strike (always below strike list, above divider at 522!)
    if (show_greeks_) {
        const float gy = std::max(478.0f, y + 6.0f);
        ui.rect(20.0f, gy, 352.0f, 32.0f, ui::kPlate, 9.0f);
        const double gvals[4] = {sq.greeks.delta, sq.greeks.gamma, sq.greeks.theta, sq.greeks.vega};
        static constexpr const char* kGNames[4] = {"Δ", "Γ", "Θ", "ν"};
        const float gw = 88.0f;
        for (int gi = 0; gi < 4; ++gi) {
            const float gx = 20.0f + static_cast<float>(gi) * gw;
            const std::string gtxt = std::string(kGNames[gi]) + " " + ui::fmt_greek(gvals[gi], gi == 1 ? 3 : 2);
            ui.text_in_box(gx, gy, gw, 32.0f, gtxt, 11.5f, VISE_TEXT_WEIGHT_SEMIBOLD,
                           (gi == 2 && gvals[gi] < 0.0) ? ui::kCoral : ui::kBlue, VISE_TEXT_ALIGN_CENTER);
        }
    }

    ui.rect(20.0f, 522.0f, 352.0f, 1.0f, ui::kLine, 0.0f);

    const double per_ct = is_writing ? sq.contract_bid : sq.contract_ask;
    const int32_t max_cts = compute_max_option_contracts(snap, *t, sq, option_strategy_);
    const double total_usd = per_ct * static_cast<double>(order_contracts_);
    const int mult = static_cast<int>(std::round(infer_option_multiplier(sq)));
    const double sq_be = is_writing ? sq.writer_breakeven : sq.breakeven;

    std::string leg_lbl = ui::fmt_strike(sq.strike) + " ";
    if (option_strategy_ == OptionStrategy::BuyCall)
        leg_lbl += "call · wins > " + ui::fmt_money(sq_be, false);
    else if (option_strategy_ == OptionStrategy::BuyPut)
        leg_lbl += "put · wins < " + ui::fmt_money(sq_be, false);
    else if (option_strategy_ == OptionStrategy::SellCoveredCall)
        leg_lbl += "CC · keep <= " + ui::fmt_strike(sq.strike);
    else
        leg_lbl += "CSP · keep >= " + ui::fmt_strike(sq.strike);
    ui.text_in_box(20.0f, 528.0f, 230.0f, 20.0f,
                   ui.ellipsize(leg_lbl, 228.0f, 13.0f, VISE_TEXT_WEIGHT_SEMIBOLD),
                   13.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);

    ui.text_in_box(252.0f, 528.0f, 120.0f, 20.0f, ui::fmt_money(total_usd, is_writing), 14.5f, VISE_TEXT_WEIGHT_BOLD,
                   is_writing ? ui::kMint : ui::kWhite, VISE_TEXT_ALIGN_RIGHT);

    // Hold-to-Accelerate [-]  N cts · M sh  [+]  [MAX]
    const bool om_hov = ui.hovered(20.0f, 553.0f, 26.0f, 24.0f);
    ui.rect(20.0f, 553.0f, 26.0f, 24.0f, om_hov ? ui::kHover : ui::kRaised, 6.0f);
    ui.text_in_box(20.0f, 553.0f, 26.0f, 24.0f, "-", 14.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
    if (const int32_t dm = hold_stepper_delta(ui, 101, 16.0f, 549.0f, 34.0f, 32.0f, max_cts); dm > 0) {
        order_contracts_ = std::max(1, order_contracts_ - dm);
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.2f);
    }

    const std::string ct_str = ui::fmt_commas_fixed(static_cast<double>(order_contracts_), 0) +
                               (order_contracts_ == 1 ? " ct · " : " cts · ") +
                               ui::fmt_commas_fixed(static_cast<double>(static_cast<int64_t>(mult) * order_contracts_), 0) + " sh";
    ui.text_in_box(50.0f, 554.0f, 168.0f, 22.0f,
                   ui.ellipsize(ct_str, 166.0f, 12.0f, VISE_TEXT_WEIGHT_SEMIBOLD),
                   12.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);

    const bool op_hov = ui.hovered(220.0f, 553.0f, 26.0f, 24.0f);
    ui.rect(220.0f, 553.0f, 26.0f, 24.0f, op_hov ? ui::kHover : ui::kRaised, 6.0f);
    ui.text_in_box(220.0f, 553.0f, 26.0f, 24.0f, "+", 14.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
    if (const int32_t dp = hold_stepper_delta(ui, 102, 216.0f, 549.0f, 34.0f, 32.0f, max_cts); dp > 0) {
        order_contracts_ = std::min(max_cts, order_contracts_ + dp);
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.2f);
    }

    const bool at_max = (order_contracts_ >= max_cts);
    const bool mx_hov = ui.hovered(252.0f, 553.0f, 44.0f, 24.0f);
    ui.rect(252.0f, 553.0f, 44.0f, 24.0f, at_max ? ui::kPine : (mx_hov ? ui::kHover : ui::kRaised), 6.0f);
    ui.text_in_box(252.0f, 553.0f, 44.0f, 24.0f, "MAX", 11.0f, VISE_TEXT_WEIGHT_BOLD,
                   at_max ? ui::kMint : ui::kMist, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(250.0f, 550.0f, 48.0f, 30.0f)) {
        order_contracts_ = max_cts;
        qty_slider_knob_scale_ = 1.24f;
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
    }

    ui.text_in_box(300.0f, 554.0f, 72.0f, 22.0f, is_writing ? "Credit" : "Total cost",
                   11.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_RIGHT);

    // Onboarding-style Draggable Contract Slider (1 .. max_cts based on BuckMe wealth!)
    const uint32_t opt_accent = bearish_accent ? 0xFF6F79u : 0x45EBB0u;
    if (draw_qty_slider(ui, 202, 24.0f, 591.0f, 344.0f, order_contracts_, 1, max_cts,
                        opt_accent, show_focus_ring() && options_focus_zone_ == 2)) {
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.15f);
    }
    ui.text_in_box(22.0f, 603.0f, 64.0f, 15.0f, "1 ct", 11.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kDim, VISE_TEXT_ALIGN_LEFT);
    const std::string cap_lbl = "Hold L/R or drag · Max " + ui::fmt_commas_fixed(static_cast<double>(max_cts), 0) + " cts";
    ui.text_in_box(84.0f, 603.0f, 224.0f, 15.0f,
                   ui.ellipsize(cap_lbl, 222.0f, 11.0f, VISE_TEXT_WEIGHT_REGULAR),
                   11.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kDim, VISE_TEXT_ALIGN_CENTER);
    ui.text_in_box(310.0f, 603.0f, 62.0f, 15.0f, ui::fmt_commas_fixed(static_cast<double>(max_cts), 0),
                   11.0f, VISE_TEXT_WEIGHT_SEMIBOLD, at_max ? ui::kMint : ui::kMist, VISE_TEXT_ALIGN_RIGHT);

    const ui::Color cta_col = bearish_accent ? ui::kCoral : ui::kMint;
    std::string cta_txt = "Review put order";
    if (option_strategy_ == OptionStrategy::BuyCall) cta_txt = "Review call order";
    else if (option_strategy_ == OptionStrategy::SellCoveredCall) cta_txt = "Review covered call";
    else if (option_strategy_ == OptionStrategy::SellCashSecuredPut) cta_txt = "Review cash-secured put";

    if (!is_writing) {
        // Primary Review CTA (232px) + 1-tap Straddle button (114px) = 352px exact fit!
        ui.rect(20.0f, 626.0f, 232.0f, 48.0f, cta_col, 12.0f);
        ui.text_in_box(20.0f, 626.0f, 232.0f, 48.0f, cta_txt, 14.5f, VISE_TEXT_WEIGHT_BOLD, ui::kNight, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(20.0f, 626.0f, 232.0f, 48.0f)) {
            selected_strike_price_ = sq.strike;
            review_quoted_contract_ = per_ct;
            quote_updated_flash_ = 0.0f;
            transition_phone_screen_locked(PhoneScreen::ReviewOption, 1);
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
        }

        const bool str_hov = ui.hovered(258.0f, 626.0f, 114.0f, 48.0f);
        ui.rect(258.0f, 626.0f, 114.0f, 48.0f, str_hov ? ui::kHover : ui::kRaised, 12.0f);
        ui.rect_outline(258.0f, 626.0f, 114.0f, 48.0f, ui::kAmber, 12.0f, 1.5f);
        ui.text_in_box(258.0f, 631.0f, 114.0f, 20.0f, "Straddle", 13.5f, VISE_TEXT_WEIGHT_BOLD, ui::kAmber, VISE_TEXT_ALIGN_CENTER);
        ui.text_in_box(258.0f, 650.0f, 114.0f, 16.0f, "Call + Put", 10.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(258.0f, 626.0f, 114.0f, 48.0f)) {
            OrderReceipt rc;
            rc.symbol = t->symbol;
            rc.company_name = t->name;
            rc.title = "Straddle opened";
            rc.instrument = t->symbol + " " + ui::fmt_strike(sq.strike) + " Call + Put";
            rc.quantity = std::to_string(order_contracts_) + (order_contracts_ == 1 ? " straddle" : " straddles");
            rc.fill_price = "~" + ui::fmt_money(per_ct * 2.0, false) + " est";
            rc.total_label = "Est. total";
            rc.total_value = ui::fmt_money(total_usd * 2.0, false);
            rc.footer_note = "Settled via BuckMe · Profits on big move either direction.";
            execute_and_record(engine, CmdBuyStraddle{t->symbol, sq.strike, exp_h, order_contracts_, 0}, std::move(rc));
        }
    } else {
        ui.rect(20.0f, 626.0f, 352.0f, 48.0f, cta_col, 12.0f);
        ui.text_in_box(20.0f, 626.0f, 352.0f, 48.0f, cta_txt, 15.0f, VISE_TEXT_WEIGHT_BOLD, ui::kNight, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(20.0f, 626.0f, 352.0f, 48.0f)) {
            selected_strike_price_ = sq.strike;
            review_quoted_contract_ = per_ct;
            quote_updated_flash_ = 0.0f;
            transition_phone_screen_locked(PhoneScreen::ReviewOption, 1);
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
        }
    }
}

// ---------- After · 09 / Review Option (Locked Strike + Quote Updated Flash) ----------
void HoodwinkOverlay::render_phone_review(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine)
{
    const UiTickerView* t = find_ticker(snap, selected_symbol_);
    if (!t) return;

    if (ui.hovered(12.0f, 48.0f, 44.0f, 44.0f))
        ui.rect(14.0f, 52.0f, 36.0f, 36.0f, ui::kRaised, 10.0f);
    ui.icon_back(22.0f, 58.0f, ui::kWhite);
    if (ui.clicked(12.0f, 48.0f, 44.0f, 44.0f)) {
        transition_phone_screen_locked(PhoneScreen::OptionsChain, -1);
        return;
    }

    ui.text_in_box(68.0f, 56.0f, 232.0f, 28.0f, "Review order", 18.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
    ui.icon_bell(311.0f, 58.0f, ui::kWhite, has_unread_feed_locked(snap));
    if (ui.clicked(306.0f, 50.0f, 34.0f, 38.0f)) {
        transition_phone_screen_locked(PhoneScreen::Feed, 1);
        return;
    }
    ui.icon_close(347.0f, 58.0f, ui::kMist);
    if (ui.clicked(342.0f, 50.0f, 34.0f, 38.0f)) {
        mode_ = OverlayMode::Hidden;
        opened_from_native_phone_ = false;
        return;
    }

    double exp_h = 24.0;
    if (!snap.expiry_hours.empty()) {
        expiry_idx_ = std::clamp(expiry_idx_, 0, static_cast<int32_t>(snap.expiry_hours.size()) - 1);
        exp_h = snap.expiry_hours[static_cast<size_t>(expiry_idx_)];
    }
    const OptionKind kind = (option_strategy_ == OptionStrategy::BuyCall ||
                             option_strategy_ == OptionStrategy::SellCoveredCall)
                                ? OptionKind::Call : OptionKind::Put;
    const bool is_writing = (option_strategy_ == OptionStrategy::SellCoveredCall ||
                             option_strategy_ == OptionStrategy::SellCashSecuredPut);
    const UiOptionChainView& chain = cached_option_chain_locked(engine, snap.revision, t->symbol, kind, exp_h, 3);
    if (chain.strikes.empty()) return;

    selected_strike_idx_ = resolve_strike_index(chain);
    const auto& q = chain.strikes[static_cast<size_t>(selected_strike_idx_)];
    const int32_t max_cts_clamp = compute_max_option_contracts(snap, *t, q, option_strategy_);
    order_contracts_ = std::clamp(order_contracts_, 1, max_cts_clamp);
    const double per_ct = is_writing ? q.contract_bid : q.contract_ask;
    const double mult = infer_option_multiplier(q);
    const double total = per_ct * static_cast<double>(order_contracts_);
    const double csp_lock = (option_strategy_ == OptionStrategy::SellCashSecuredPut)
                                ? (q.strike * mult * static_cast<double>(order_contracts_))
                                : 0.0;
    const double shown_be = is_writing ? q.writer_breakeven : q.breakeven;

    // Detect live quote drift > 2% while reviewing
    if (review_quoted_contract_ > 0.01 &&
        std::abs(per_ct - review_quoted_contract_) / review_quoted_contract_ > 0.02) {
        review_quoted_contract_ = per_ct;
        quote_updated_flash_ = 2.6f;
    }

    draw_logo_badge(ui, t->symbol, t->accent_hex, 20.0f, 110.0f, 36.0f, 10.0f);
    ui.text_in_box(68.0f, 108.0f, 260.0f, 21.0f, t->name, 14.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
    std::string action_sub;
    if (option_strategy_ == OptionStrategy::BuyCall) action_sub = "Buy " + ui::fmt_strike(q.strike) + " call";
    else if (option_strategy_ == OptionStrategy::BuyPut) action_sub = "Buy " + ui::fmt_strike(q.strike) + " put";
    else if (option_strategy_ == OptionStrategy::SellCoveredCall) action_sub = "Sell " + ui::fmt_strike(q.strike) + " covered call";
    else action_sub = "Sell " + ui::fmt_strike(q.strike) + " cash-secured put";
    ui.text_in_box(68.0f, 129.0f, 260.0f, 18.0f, action_sub, 12.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);

    ui.text_in_box(20.0f, 168.0f, 210.0f, 18.0f, is_writing ? "Estimated credit" : "Estimated total", 12.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kMist, VISE_TEXT_ALIGN_LEFT);
    if (quote_updated_flash_ > 0.05f) {
        const float qa = std::min(1.0f, quote_updated_flash_);
        ui.rect(252.0f, 165.0f, 120.0f, 22.0f, ui::kAmberBg.with_alpha(qa), 7.0f);
        ui.text_in_box(252.0f, 165.0f, 120.0f, 22.0f, "Quote updated", 11.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kAmber.with_alpha(qa), VISE_TEXT_ALIGN_CENTER);
    }

    ui.text_in_box(20.0f, 184.0f, 352.0f, 42.0f, ui::fmt_money(total, is_writing), 34.0f, VISE_TEXT_WEIGHT_BOLD,
                   is_writing ? ui::kMint : ui::kWhite, VISE_TEXT_ALIGN_LEFT);

    // Beginner-friendly plain-English "How this trade wins" callout
    const ui::Color win_bg = (option_strategy_ == OptionStrategy::BuyPut) ? ui::kRust
                             : (option_strategy_ == OptionStrategy::BuyCall ? ui::kPine : ui::kBlueBg);
    const ui::Color win_fg = (option_strategy_ == OptionStrategy::BuyPut) ? ui::kCoral
                             : (option_strategy_ == OptionStrategy::BuyCall ? ui::kMint : ui::kBlue);
    std::string win_summary;
    if (option_strategy_ == OptionStrategy::BuyCall)
        win_summary = "Makes money if " + t->symbol + " rises above " + ui::fmt_money(shown_be, false) + " in " + ui::fmt_expiry(exp_h) + ".";
    else if (option_strategy_ == OptionStrategy::BuyPut)
        win_summary = "Makes money if " + t->symbol + " drops below " + ui::fmt_money(shown_be, false) + " in " + ui::fmt_expiry(exp_h) + ".";
    else if (option_strategy_ == OptionStrategy::SellCoveredCall)
        win_summary = "Keep " + ui::fmt_money(total, false) + " if " + t->symbol + " stays <= " + ui::fmt_strike(q.strike) + " at expiry.";
    else
        win_summary = "Keep " + ui::fmt_money(total, false) + " if " + t->symbol + " stays >= " + ui::fmt_strike(q.strike) + " at expiry.";
    ui.rect(20.0f, 232.0f, 352.0f, 38.0f, win_bg, 10.0f);
    ui.text_in_box(30.0f, 232.0f, 332.0f, 38.0f,
                   ui.ellipsize(win_summary, 328.0f, 12.0f, VISE_TEXT_WEIGHT_SEMIBOLD),
                   12.0f, VISE_TEXT_WEIGHT_SEMIBOLD, win_fg, VISE_TEXT_ALIGN_CENTER);

    const int32_t max_cts = compute_max_option_contracts(snap, *t, q, option_strategy_);
    ui.rect(20.0f, 276.0f, 352.0f, 208.0f, ui::kPlate, 15.0f);
    auto row = [&](float y, const char* l, const std::string& r) {
        ui.text_in_box(36.0f, y, 155.0f, 19.0f, l, 13.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(191.0f, y, 165.0f, 19.0f, r, 13.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_RIGHT);
    };
    // Quantity row with hold-to-accelerate - / + and MAX pill (plus L/R & X on gamepad)
    ui.text_in_box(36.0f, 290.0f, 108.0f, 22.0f, show_focus_ring() ? "Qty (Hold L/R)" : "Quantity",
                   12.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
    ui.rect(156.0f, 289.0f, 24.0f, 24.0f, ui::kRaised, 6.0f);
    ui.text_in_box(156.0f, 289.0f, 24.0f, 24.0f, "-", 13.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
    if (const int32_t dm = hold_stepper_delta(ui, 103, 152.0f, 285.0f, 32.0f, 32.0f, max_cts); dm > 0) {
        order_contracts_ = std::max(1, order_contracts_ - dm);
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.2f);
    }
    ui.text_in_box(182.0f, 290.0f, 96.0f, 22.0f,
                   ui::fmt_commas_fixed(static_cast<double>(order_contracts_), 0) + (order_contracts_ == 1 ? " ct" : " cts"),
                   13.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
    ui.rect(280.0f, 289.0f, 24.0f, 24.0f, ui::kRaised, 6.0f);
    ui.text_in_box(280.0f, 289.0f, 24.0f, 24.0f, "+", 13.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
    if (const int32_t dp = hold_stepper_delta(ui, 104, 276.0f, 285.0f, 32.0f, 32.0f, max_cts); dp > 0) {
        order_contracts_ = std::min(max_cts, order_contracts_ + dp);
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.2f);
    }
    const bool rev_at_max = (order_contracts_ >= max_cts);
    ui.rect(310.0f, 289.0f, 46.0f, 24.0f, rev_at_max ? ui::kPine : ui::kRaised, 6.0f);
    ui.text_in_box(310.0f, 289.0f, 46.0f, 24.0f, "MAX", 11.0f, VISE_TEXT_WEIGHT_BOLD,
                   rev_at_max ? ui::kMint : ui::kMist, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(308.0f, 286.0f, 50.0f, 30.0f)) {
        order_contracts_ = max_cts;
        qty_slider_knob_scale_ = 1.24f;
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
    }

    // Inline Draggable Slider right below Quantity!
    const uint32_t rev_accent = (option_strategy_ == OptionStrategy::BuyPut) ? 0xFF6F79u : 0x45EBB0u;
    if (draw_qty_slider(ui, 203, 36.0f, 324.0f, 320.0f, order_contracts_, 1, max_cts, rev_accent, false)) {
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.15f);
    }

    row(346.0f, "Cost per contract", ui::fmt_money(per_ct, false));
    row(372.0f, "Spot / Breakeven", ui::fmt_money(t->price, false) + " / " + ui::fmt_money(shown_be, false));
    row(398.0f, "Time until expiry", ui::fmt_expiry(exp_h) + " (cash out early anytime)");
    ui.rect(36.0f, 424.0f, 320.0f, 1.0f, ui::kLine, 0.0f);
    row(434.0f, is_writing ? "Cash credited now" : "Total cost (max loss)", ui::fmt_money(total, is_writing));

    ui.rect(20.0f, 492.0f, 352.0f, 74.0f, ui::kPlate, 15.0f);
    row(506.0f, "BuckMe balance", ui::fmt_money(snap.cash_available, false));
    const double after_bal = is_writing ? (snap.cash_available + total - csp_lock) : (snap.cash_available - total);
    row(534.0f, csp_lock > 0.0 ? "After collateral" : (is_writing ? "After credit" : "After purchase"),
        ui::fmt_money(after_bal, false));

    // Live P&L Payoff Diagram (replaces static paragraph with visual breakeven + profit slope!)
    draw_payoff_mini_chart(ui, t->price, q.strike, shown_be, per_ct, order_contracts_, mult,
                           option_strategy_, 20.0f, 570.0f, 352.0f, 64.0f);

    // Affordability / collateral guard
    bool can_confirm = true;
    std::string block_reason;
    if (option_strategy_ == OptionStrategy::SellCoveredCall) {
        int32_t unlocked_sh = 0;
        for (const auto& sp : snap.share_positions)
            if (sp.symbol == t->symbol) unlocked_sh = sp.unlocked_quantity;
        const int64_t need_sh = static_cast<int64_t>(order_contracts_) * static_cast<int64_t>(std::round(mult));
        if (unlocked_sh < need_sh) {
            can_confirm = false;
            block_reason = "Need " + std::to_string(need_sh) + " unlocked shares";
        }
    } else if (option_strategy_ == OptionStrategy::SellCashSecuredPut) {
        const double net_escrow = std::max(0.0, csp_lock - total);
        if (snap.cash_available + 1e-6 < net_escrow) {
            can_confirm = false;
            block_reason = "Insufficient BuckMe collateral";
        }
    } else if (snap.cash_available + 1e-6 < total) {
        can_confirm = false;
        block_reason = "Insufficient BuckMe funds";
    }

    const bool bearish_cta = (option_strategy_ == OptionStrategy::BuyPut);
    const ui::Color cta_bg = can_confirm ? (bearish_cta ? ui::kCoral : ui::kMint) : ui::kRaised;
    std::string cta_lbl = "Confirm put purchase";
    if (!can_confirm) cta_lbl = block_reason;
    else if (option_strategy_ == OptionStrategy::BuyCall) cta_lbl = "Confirm call purchase";
    else if (option_strategy_ == OptionStrategy::SellCoveredCall) cta_lbl = "Confirm covered call";
    else if (option_strategy_ == OptionStrategy::SellCashSecuredPut) cta_lbl = "Confirm cash-secured put";

    ui.rect(20.0f, 640.0f, 352.0f, 48.0f, cta_bg, 12.0f);
    if (show_focus_ring()) ui.focus_ring(18.0f, 638.0f, 356.0f, 52.0f, 13.0f);
    ui.text_in_box(20.0f, 640.0f, 352.0f, 48.0f, cta_lbl, 14.5f, VISE_TEXT_WEIGHT_BOLD,
                   can_confirm ? ui::kNight : ui::kDim, VISE_TEXT_ALIGN_CENTER);
    if (can_confirm && ui.clicked(20.0f, 640.0f, 352.0f, 48.0f)) {
        submit_option_order(engine, snap, *t, chain);
    }
}

// ---------- After · 06 / Feed (Smooth Scroll + Unread Watermark + Badges + SMS Schedule Pill) ----------
void HoodwinkOverlay::render_phone_feed(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine)
{
    // Clear unread dot when user opens Feed
    for (const auto& fp : snap.feed) {
        if (fp.id > last_seen_feed_id_)
            last_seen_feed_id_ = fp.id;
    }
    feed_watermark_init_ = true;

    draw_brand_mark(ui, 20.0f, 58.0f, 20.0f);
    ui.text_in_box(58.0f, 54.0f, 96.0f, 28.0f, "Feed", 18.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);

    // Periodic SMS digest schedule toggle pill (Off / 5m / 15m / 30m / 1h / 2h / 4h)
    const bool sms_on = (snap.sms_digest_interval_minutes > 0);
    const std::string sms_lbl = show_focus_ring()
                                    ? ("X · " + fmt_sms_pill_label(snap.sms_digest_interval_minutes))
                                    : fmt_sms_pill_label(snap.sms_digest_interval_minutes);
    const float sms_x = 148.0f;
    const float sms_y = 54.0f;
    const float sms_w = 118.0f;
    const float sms_h = 28.0f;
    const bool sms_hov = ui.hovered(sms_x, sms_y, sms_w, sms_h);
    ui.rect(sms_x, sms_y, sms_w, sms_h,
            sms_on ? (sms_hov ? ui::rgb_hex(0x163229) : ui::kPine)
                   : (sms_hov ? ui::kHover : ui::kPlate),
            8.0f);
    ui.rect_outline(sms_x, sms_y, sms_w, sms_h,
                    sms_on ? ui::kMint.with_alpha(0.45f) : ui::kLine, 8.0f, 1.0f);
    ui.text_in_box(sms_x, sms_y, sms_w, sms_h, sms_lbl, 12.0f, VISE_TEXT_WEIGHT_SEMIBOLD,
                   sms_on ? ui::kMint : ui::kMist, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(sms_x, sms_y - 2.0f, sms_w, sms_h + 4.0f)) {
        const int32_t next_min = next_sms_digest_interval(snap.sms_digest_interval_minutes);
        engine.enqueue_command(CmdSetSmsDigestInterval{next_min});
        toast_text_ = fmt_sms_toast_label(next_min);
        toast_is_error_ = false;
        toast_total_sec_ = 2.6f;
        toast_remaining_sec_ = 2.6f;
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
    }

    // Settings button pill on Feed header (gives full in-app access to all Hoodwink toggles!)
    const bool set_hov = ui.hovered(274.0f, 54.0f, 64.0f, 28.0f);
    ui.rect(274.0f, 54.0f, 64.0f, 28.0f, set_hov ? ui::kHover : ui::kPlate, 8.0f);
    ui.rect_outline(274.0f, 54.0f, 64.0f, 28.0f, ui::kLine, 8.0f, 1.0f);
    ui.text_in_box(274.0f, 54.0f, 64.0f, 28.0f, "Prefs", 11.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(274.0f, 52.0f, 64.0f, 32.0f)) {
        phone_settings_open_ = true;
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
        return;
    }

    // Category filter bar (All | Breaking | FIB | Flow | Rebound)
    static constexpr const char* kFeedCats[5] = {"All", "Breaking", "FIB", "Flow", "Rebound"};
    for (int ci = 0; ci < 5; ++ci) {
        const float cx = 20.0f + static_cast<float>(ci) * 71.2f;
        const bool active = (feed_category_filter_ == ci);
        ui.rect(cx, 92.0f, 66.0f, 24.0f, active ? ui::kWhite : ui::kPlate, 7.0f);
        ui.text_in_box(cx, 92.0f, 66.0f, 24.0f, kFeedCats[ci], 11.0f, VISE_TEXT_WEIGHT_SEMIBOLD,
                       active ? ui::kNight : ui::kMist, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(cx, 92.0f, 66.0f, 24.0f)) {
            feed_category_filter_ = ci;
            feed_scroll_ = 0;
            feed_scroll_px_ = 0.0f;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
        }
    }

    const auto ordered = filtered_feed(snap, feed_category_filter_);
    constexpr int32_t kVisFeed = 4;
    const int32_t max_sc = std::max<int32_t>(0, static_cast<int32_t>(ordered.size()) - kVisFeed);
    feed_scroll_ = std::clamp(feed_scroll_, 0, max_sc);

    if (ui.hovered(342.0f, 50.0f, 34.0f, 38.0f))
        ui.rect(344.0f, 52.0f, 30.0f, 34.0f, ui::kRaised, 9.0f);
    ui.icon_close(347.0f, 58.0f, ui::kMist);
    if (ui.clicked(342.0f, 50.0f, 34.0f, 38.0f)) {
        mode_ = OverlayMode::Hidden;
        opened_from_native_phone_ = false;
        return;
    }

    if (ordered.empty()) {
        ui.rect(20.0f, 130.0f, 352.0f, 76.0f, ui::kPlate, 14.0f);
        ui.text_in_box(32.0f, 130.0f, 328.0f, 76.0f, "No posts match this filter yet.",
                       13.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_CENTER);
        return;
    }

    // Upcoming scheduled catalysts calendar strip (Earnings / Events) when viewing All Feed
    float feed_top = 122.0f;
    if (feed_category_filter_ == 0 && !snap.upcoming_catalysts.empty()) {
        std::vector<const ScheduledCatalyst*> due;
        for (const auto& sc : snap.upcoming_catalysts) {
            if (sc.trigger_game_minutes > snap.game_minutes)
                due.push_back(&sc);
        }
        if (!due.empty()) {
            ui.rect(20.0f, 124.0f, 352.0f, 44.0f, ui::kPlate, 10.0f);
            ui.rect_outline(20.0f, 124.0f, 352.0f, 44.0f, ui::kAmber.with_alpha(0.35f), 10.0f, 1.0f);
            ui.text_in_box(30.0f, 127.0f, 110.0f, 14.0f, "UPCOMING", 9.5f, VISE_TEXT_WEIGHT_BOLD, ui::kAmber, VISE_TEXT_ALIGN_LEFT);
            const size_t n_show = std::min<size_t>(due.size(), 3u);
            const float cw = 332.0f / static_cast<float>(n_show);
            for (size_t ci = 0; ci < n_show; ++ci) {
                const auto* sc = due[ci];
                const double hrs = std::max(0.1, (sc->trigger_game_minutes - snap.game_minutes) / 60.0);
                char ebuf[40]{};
                std::snprintf(ebuf, sizeof(ebuf), "$%s %.0fH", sc->symbol.c_str(), std::ceil(hrs));
                const float ex = 30.0f + static_cast<float>(ci) * cw;
                const bool ehov = ui.hovered(ex, 141.0f, cw - 6.0f, 22.0f);
                ui.rect(ex, 141.0f, cw - 6.0f, 22.0f, ehov ? ui::kHover : ui::kAmberBg, 6.0f);
                ui.text_in_box(ex, 141.0f, cw - 6.0f, 22.0f, ebuf, 11.0f, VISE_TEXT_WEIGHT_BOLD, ui::kAmber, VISE_TEXT_ALIGN_CENTER);
                if (ui.clicked(ex, 141.0f, cw - 6.0f, 22.0f)) {
                    selected_symbol_ = sc->symbol;
                    selected_strike_idx_ = -1;
                    selected_strike_price_ = 0.0;
                    phone_back_screen_ = PhoneScreen::Feed;
                    transition_phone_screen_locked(PhoneScreen::TickerDetail, 1);
                    push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
                    return;
                }
            }
            feed_top = 174.0f;
        }
    }

    const float list_top = feed_top;
    const float list_h = 742.0f - feed_top;
    update_list_drag(ui, 2, 16.0f, list_top, 356.0f, list_h, 140.0f, feed_scroll_, max_sc);
    draw_scrollbar_interactive(ui, 381.0f, list_top + 4.0f, list_h - 16.0f, kVisFeed,
                               static_cast<int32_t>(ordered.size()), feed_scroll_, max_sc);

    const bool mouse_in_clip = (ui.local_my() >= list_top && ui.local_my() <= list_top + list_h);
    ui.push_clip(12.0f, list_top, 366.0f, list_h);
    for (int32_t i = 0; i < static_cast<int32_t>(ordered.size()); ++i) {
        const float y = list_top + 4.0f + static_cast<float>(i) * 140.0f - feed_scroll_px_;
        if (y + 132.0f < list_top || y > list_top + list_h)
            continue;

        const auto& post = *ordered[static_cast<size_t>(i)];
        const ui::Color cc = ui::feed_category_color(post.category);
        const bool foc = show_focus_ring() && focus_idx_ == i;
        const bool hov = mouse_in_clip && ui.hovered(16.0f, y, 358.0f, 132.0f);
        if (hov || foc)
            ui.rect(14.0f, y, 360.0f, 130.0f, ui::kPlate, 12.0f);
        if (foc)
            ui.focus_ring(14.0f, y, 360.0f, 130.0f, 12.0f);

        bool drew_badge = false;
        if (post.category == FeedCategory::FibWatch) {
            drew_badge = logos_.draw_logo(ui.draw, "FIB_BADGE", ui.sx(18.0f), ui.sy(y + 6.0f), ui.sv(18.0f), ui.sv(18.0f), ui.eff_alpha(1.0f));
        } else if (post.category == FeedCategory::Breaking) {
            drew_badge = logos_.draw_logo(ui.draw, "WEAZEL_BADGE", ui.sx(18.0f), ui.sy(y + 6.0f), ui.sv(18.0f), ui.sv(18.0f), ui.eff_alpha(1.0f));
        }
        if (!drew_badge) {
            ui.circle(23.5f, y + 15.5f, 3.5f, cc);
        }
        const std::string author_disp = post.author_handle.empty()
                                            ? post.author_name
                                            : (post.author_name + "  " + post.author_handle);
        ui.text_in_box(drew_badge ? 41.0f : 35.0f, y + 6.0f, 270.0f, 20.0f,
                       ui.ellipsize(author_disp, 268.0f, 13.5f, VISE_TEXT_WEIGHT_BOLD),
                       13.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(314.0f, y + 7.0f, 54.0f, 18.0f, ui::fmt_rel_age(snap.game_minutes, post.game_minutes), 12.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_RIGHT);

        const bool show_feed_thumb =
            (post.category == FeedCategory::Breaking ||
             post.category == FeedCategory::Recovery ||
             post.category == FeedCategory::FibWatch ||
             post.category == FeedCategory::RivalMove ||
             post.category == FeedCategory::SupplyChain);
        bool drew_feed_thumb = false;
        if (show_feed_thumb) {
            const std::string fthumb = event_thumbs_.resolve_for_feed(
                post.category, post.primary_symbol, post.observed_pct_move, post.game_minutes);
            drew_feed_thumb = logos_.draw_logo(
                ui.draw, fthumb, ui.sx(298.0f), ui.sy(y + 34.0f), ui.sv(68.0f), ui.sv(62.0f), ui.eff_alpha(1.0f));
        }

        ui.text_wrapped(20.0f, y + 34.0f, drew_feed_thumb ? 268.0f : 348.0f, 19.0f, 2, post.headline, 13.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist);
        ui.text_in_box(20.0f, y + 88.0f, 68.0f, 18.0f, ui::feed_label_short(post.category), 12.5f, VISE_TEXT_WEIGHT_SEMIBOLD, cc, VISE_TEXT_ALIGN_LEFT);

        std::string pill_left;
        std::string pill_right;
        ui::Color pill_fg = cc;
        if (post.category == FeedCategory::FibWatch) {
            pill_left = "FIB heat";
            pill_right = std::to_string(static_cast<int>(std::round(snap.fib_heat))) + "%";
            pill_fg = ui::kAmber;
        } else if (!post.primary_symbol.empty()) {
            pill_left = post.primary_symbol;
            double mv = post.observed_pct_move;
            if (std::abs(mv) > 0.0001 && std::abs(mv) <= 1.0)
                mv *= 100.0;
            else if (std::abs(mv) < 0.0001) {
                if (const auto* tk = find_ticker(snap, post.primary_symbol))
                    mv = tk->change_pct;
            }
            pill_right = ui::fmt_pct(mv, true);
            pill_fg = (std::abs(mv) < 0.01) ? ui::kMist : (mv > 0.0 ? ui::kMint : ui::kCoral);
        }
        if (!pill_left.empty()) {
            const bool is_ticker_pill = (post.category != FeedCategory::FibWatch && !post.primary_symbol.empty());
            const bool has_pill_logo = is_ticker_pill && logos_.has_image(post.primary_symbol);
            const std::string full_pill = pill_left + "  " + pill_right;
            float pw = 0.0f, ph = 0.0f;
            ui.measure_text(full_pill, 12.5f, VISE_TEXT_WEIGHT_SEMIBOLD, pw, ph);
            const float logo_pad = has_pill_logo ? 20.0f : 0.0f;
            const float bw = std::max(88.0f, pw + 20.0f + logo_pad);
            ui.rect(92.0f, y + 83.0f, bw, 28.0f, ui::kRaised, 8.0f);
            if (has_pill_logo) {
                (void)logos_.draw_logo(ui.draw, post.primary_symbol,
                                       ui.sx(99.0f), ui.sy(y + 89.5f), ui.sv(15.0f), ui.sv(15.0f), ui.eff_alpha(1.0f));
                ui.text_in_box(118.0f, y + 83.0f, bw - 28.0f, 28.0f, full_pill, 12.5f, VISE_TEXT_WEIGHT_SEMIBOLD, pill_fg, VISE_TEXT_ALIGN_LEFT);
            } else {
                ui.text_in_box(92.0f, y + 83.0f, bw, 28.0f, full_pill, 12.5f, VISE_TEXT_WEIGHT_SEMIBOLD, pill_fg, VISE_TEXT_ALIGN_CENTER);
            }
        }

        ui.rect(20.0f, y + 131.0f, 348.0f, 1.0f, ui::kLine, 0.0f);

        if (mouse_in_clip && !post.primary_symbol.empty() && ui.list_clicked(16.0f, y, 358.0f, 130.0f)) {
            selected_symbol_ = post.primary_symbol;
            selected_strike_idx_ = -1;
            selected_strike_price_ = 0.0;
            phone_back_screen_ = PhoneScreen::Feed;
            transition_phone_screen_locked(PhoneScreen::TickerDetail, 1);
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
        }
    }
    ui.pop_clip();
}

// ---------- Phone Position Detail Sheet (Plain-English Tracker + Close / Cash Out!) ----------
void HoodwinkOverlay::render_phone_position_detail(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine)
{
    const PhoneScreen back_dst = (phone_back_screen_ == PhoneScreen::Portfolio)
                                     ? PhoneScreen::Portfolio
                                     : PhoneScreen::Home;
    if (ui.hovered(12.0f, 48.0f, 44.0f, 44.0f))
        ui.rect(14.0f, 52.0f, 36.0f, 36.0f, ui::kRaised, 10.0f);
    ui.icon_back(22.0f, 58.0f, ui::kWhite);
    if (ui.clicked(12.0f, 48.0f, 44.0f, 44.0f)) {
        transition_phone_screen_locked(back_dst, -1);
        return;
    }

    ui.text_in_box(64.0f, 56.0f, 240.0f, 28.0f, "Position detail", 18.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);

    if (ui.hovered(342.0f, 50.0f, 34.0f, 38.0f))
        ui.rect(344.0f, 52.0f, 30.0f, 34.0f, ui::kRaised, 9.0f);
    ui.icon_close(347.0f, 58.0f, ui::kMist);
    if (ui.clicked(342.0f, 50.0f, 34.0f, 38.0f)) {
        mode_ = OverlayMode::Hidden;
        opened_from_native_phone_ = false;
        return;
    }

    // Locate requested option or share position (fallback cleanly to first available position for preview/tests)
    const UiOptionPositionView* opt_pos = nullptr;
    const UiSharePositionView* sh_pos = nullptr;

    if (!selected_position_is_share_) {
        for (const auto& op : snap.option_positions) {
            if (op.id == selected_position_id_) { opt_pos = &op; break; }
        }
        if (!opt_pos && !snap.option_positions.empty())
            opt_pos = &snap.option_positions.front();
    }
    if (!opt_pos) {
        for (const auto& sp : snap.share_positions) {
            if (sp.symbol == selected_position_symbol_) { sh_pos = &sp; break; }
        }
        if (!sh_pos && !snap.share_positions.empty())
            sh_pos = &snap.share_positions.front();
    }

    if (!opt_pos && !sh_pos) {
        ui.rect(20.0f, 130.0f, 352.0f, 88.0f, ui::kPlate, 16.0f);
        ui.text_in_box(32.0f, 130.0f, 328.0f, 88.0f, "Position already closed.", 14.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kMist, VISE_TEXT_ALIGN_CENTER);
        ui.rect(20.0f, 240.0f, 352.0f, 46.0f, ui::kWhite, 12.0f);
        if (show_focus_ring()) ui.focus_ring(18.0f, 238.0f, 356.0f, 50.0f, 13.0f);
        ui.text_in_box(20.0f, 240.0f, 352.0f, 46.0f, back_dst == PhoneScreen::Portfolio ? "Back to Trades" : "Back to Home",
                       14.5f, VISE_TEXT_WEIGHT_BOLD, ui::kNight, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(20.0f, 240.0f, 352.0f, 46.0f)) {
            transition_phone_screen_locked(back_dst, -1);
        }
        return;
    }

    if (opt_pos) {
        const auto* tk = find_ticker(snap, opt_pos->symbol);
        const double spot = tk ? tk->price : opt_pos->strike;
        const auto exp = ui::explain_option_position(*opt_pos, spot);
        const bool is_short = is_short_option(opt_pos->side);
        const double mark_ct = is_short ? opt_pos->current_contract_ask : opt_pos->current_contract_bid;

        draw_logo_badge(ui, opt_pos->symbol, tk ? tk->accent_hex : "#45EBB0", 20.0f, 94.0f, 38.0f, 10.0f);
        const std::string title = opt_pos->symbol + " " + ui::fmt_strike(opt_pos->strike) + " " +
                                  ui::option_side_short_title(opt_pos->kind, opt_pos->side);
        ui.text_in_box(68.0f, 92.0f, 224.0f, 21.0f, title, 15.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(68.0f, 114.0f, 224.0f, 18.0f,
                       std::to_string(opt_pos->contracts) + (opt_pos->contracts == 1 ? " contract · " : " contracts · ") +
                       ui::fmt_expiry(opt_pos->hours_remaining) + " left",
                       12.0f, VISE_TEXT_WEIGHT_REGULAR, opt_pos->expiring_soon ? ui::kAmber : ui::kMist, VISE_TEXT_ALIGN_LEFT);

        // ITM / OTM pill
        ui.rect(318.0f, 98.0f, 54.0f, 24.0f, opt_pos->in_the_money ? ui::kPine : ui::kRaised, 7.0f);
        ui.text_in_box(318.0f, 98.0f, 54.0f, 24.0f, opt_pos->in_the_money ? "ITM" : "OTM",
                       11.5f, VISE_TEXT_WEIGHT_BOLD, opt_pos->in_the_money ? ui::kMint : ui::kMist, VISE_TEXT_ALIGN_CENTER);

        // Hero Market Value & P&L
        ui.text_in_box(20.0f, 140.0f, 240.0f, 38.0f, ui::fmt_money(opt_pos->market_value, false), 30.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        const ui::Color pnl_col = opt_pos->unrealized_pnl >= 0.0 ? ui::kMint : ui::kCoral;
        const std::string pnl_str = ui::fmt_money(opt_pos->unrealized_pnl, true) + " (" + ui::fmt_pct_1dec(opt_pos->unrealized_pnl_pct, true) + ") P&L";
        ui.text_in_box(20.0f, 179.0f, 352.0f, 20.0f, pnl_str, 14.0f, VISE_TEXT_WEIGHT_SEMIBOLD, pnl_col, VISE_TEXT_ALIGN_LEFT);

        float cur_y = 206.0f;
        if (opt_pos->expiring_soon || opt_pos->assignment_risk) {
            const std::string warn = opt_pos->assignment_risk
                                         ? "Assignment risk — short contract near/in the money"
                                         : "Expiring soon — under 2h left until settlement";
            ui.rect(20.0f, cur_y, 352.0f, 26.0f, ui::kAmberBg, 8.0f);
            ui.text_in_box(28.0f, cur_y, 336.0f, 26.0f, warn, 11.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kAmber, VISE_TEXT_ALIGN_CENTER);
            cur_y += 32.0f;
        }

        // Beginner-Friendly "How you make money" Visual Tracker Card (84px)
        ui.rect(20.0f, cur_y, 352.0f, 84.0f, ui::kPlate, 13.0f);
        ui.rect_outline(20.0f, cur_y, 352.0f, 84.0f, exp.favorable ? ui::kMint.with_alpha(0.32f) : ui::kLine, 13.0f, 1.0f);
        ui.text_in_box(32.0f, cur_y + 9.0f, 222.0f, 19.0f,
                       ui.ellipsize(exp.goal_short, 220.0f, 12.5f, VISE_TEXT_WEIGHT_BOLD),
                       12.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        ui.rect(256.0f, cur_y + 7.0f, 106.0f, 22.0f, exp.status_bg, 6.0f);
        ui.text_in_box(256.0f, cur_y + 7.0f, 106.0f, 22.0f, exp.status_badge,
                       11.0f, VISE_TEXT_WEIGHT_BOLD, exp.status_fg, VISE_TEXT_ALIGN_CENTER);

        // Progress bar (center vertical tick = breakeven/strike threshold)
        const float tr_x = 32.0f;
        const float tr_y = cur_y + 37.0f;
        const float tr_w = 328.0f;
        ui.rect(tr_x, tr_y, tr_w, 7.0f, ui::kBarOff, 3.5f);
        const ui::Color bar_c = exp.favorable ? ui::kMint : (opt_pos->kind == OptionKind::Put ? ui::kCoral : ui::kBlue);
        ui.rect(tr_x, tr_y, std::max(7.0f, tr_w * exp.progress_01), 7.0f, bar_c, 3.5f);
        ui.rect(tr_x + tr_w * 0.5f - 1.0f, tr_y - 2.0f, 2.0f, 11.0f, ui::kWhite, 1.0f);

        ui.text_wrapped(32.0f, cur_y + 51.0f, 328.0f, 15.0f, 2, exp.detail_line,
                        11.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist);
        cur_y += 92.0f;

        // Clear Contract Details Card (176px)
        ui.rect(20.0f, cur_y, 352.0f, 176.0f, ui::kPlate, 14.0f);
        auto row = [&](float y, const char* l, const std::string& r, ui::Color rc = ui::kWhite) {
            ui.text_in_box(34.0f, y, 165.0f, 18.0f, l, 12.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
            ui.text_in_box(199.0f, y, 159.0f, 18.0f, r, 12.5f, VISE_TEXT_WEIGHT_SEMIBOLD, rc, VISE_TEXT_ALIGN_RIGHT);
        };
        row(cur_y + 12.0f, "Spot / Breakeven", ui::fmt_money(spot, false) + " / " + ui::fmt_money(opt_pos->breakeven, false));
        row(cur_y + 38.0f, is_short ? "Credit received / ct" : "Paid / contract", ui::fmt_money(opt_pos->avg_entry_contract_cost, false));
        row(cur_y + 64.0f, is_short ? "Buy-back price / ct" : "Cash-out bid / ct", ui::fmt_money(mark_ct, false));
        row(cur_y + 90.0f, "Real / Time value",
            ui::fmt_money_whole(opt_pos->intrinsic_value) + " / " + ui::fmt_money_whole(opt_pos->extrinsic_value));
        row(cur_y + 116.0f, "Live volatility (IV)", std::to_string(static_cast<int>(std::round(opt_pos->live_iv * 100.0))) + "%", ui::kBlue);
        ui.rect(34.0f, cur_y + 140.0f, 324.0f, 1.0f, ui::kLine, 0.0f);
        if (opt_pos->locked_cash_collateral > 1.0)
            row(cur_y + 148.0f, "Locked collateral", ui::fmt_money(opt_pos->locked_cash_collateral, false), ui::kAmber);
        else
            row(cur_y + 148.0f, "Original cost", ui::fmt_money(opt_pos->cost_basis, false));
        cur_y += 184.0f;

        // Compact Greeks readout bar (44px) — guaranteed above row1_y=616 even with warning!
        ui.rect(20.0f, cur_y, 352.0f, 44.0f, ui::kPlate, 11.0f);
        const double gvals[4] = {opt_pos->greeks.delta, opt_pos->greeks.gamma, opt_pos->greeks.theta, opt_pos->greeks.vega};
        static constexpr const char* kGLbl[4] = {"Delta Δ", "Gamma Γ", "Theta Θ", "Vega ν"};
        const float gw = 88.0f;
        for (int gi = 0; gi < 4; ++gi) {
            const float gx = 20.0f + static_cast<float>(gi) * gw;
            ui.text_in_box(gx, cur_y + 4.0f, gw, 15.0f, kGLbl[gi], 11.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_CENTER);
            ui.text_in_box(gx, cur_y + 20.0f, gw, 19.0f, ui::fmt_greek(gvals[gi], gi == 1 ? 3 : 2),
                           12.5f, VISE_TEXT_WEIGHT_SEMIBOLD, (gi == 2 && gvals[gi] < 0.0) ? ui::kCoral : ui::kWhite, VISE_TEXT_ALIGN_CENTER);
        }

        // Quick Auto TP (+25%/ct) | Auto SL (-25%/ct) | Roll +24H — shows active state, 1-tap cancel, & full gamepad focus!
        const float ord_y = 582.0f;
        const double tp_trig = is_short ? std::max(0.05, mark_ct * 0.75) : (mark_ct * 1.25);
        const double sl_trig = is_short ? (mark_ct * 1.25) : std::max(0.05, mark_ct * 0.75);
        uint64_t active_tp_id = 0, active_sl_id = 0;
        double active_tp_px = tp_trig, active_sl_px = sl_trig;
        for (const auto& po : snap.pending_orders) {
            if (po.option_position_id != opt_pos->id) continue;
            if (po.kind == PendingOrderKind::OptionTakeProfit) { active_tp_id = po.id; active_tp_px = po.trigger_price; }
            if (po.kind == PendingOrderKind::OptionStopLoss) { active_sl_id = po.id; active_sl_px = po.trigger_price; }
        }

        const bool tp_foc = show_focus_ring() && focus_idx_ == 3;
        const bool sl_foc = show_focus_ring() && focus_idx_ == 4;
        const bool rl_foc = show_focus_ring() && focus_idx_ == 5;

        const std::string tp_lbl = (active_tp_id != 0 ? "TP " : "+TP ") + ui::fmt_money_whole(active_tp_px) + "/ct";
        ui.rect(20.0f, ord_y, 114.0f, 28.0f, (ui.hovered(20.0f, ord_y, 114.0f, 28.0f) || tp_foc) ? ui::kHover : ui::kPine, 8.0f);
        if (active_tp_id != 0) ui.rect_outline(20.0f, ord_y, 114.0f, 28.0f, ui::kMint, 8.0f, 1.2f);
        if (tp_foc) ui.focus_ring(19.0f, ord_y - 1.0f, 116.0f, 30.0f, 9.0f);
        ui.text_in_box(20.0f, ord_y, 114.0f, 28.0f, tp_lbl, 11.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kMint, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(20.0f, ord_y, 114.0f, 28.0f)) {
            if (active_tp_id != 0) {
                engine.enqueue_command(CmdCancelPendingOrder{active_tp_id});
                toast_text_ = "Cancelled Auto TP order";
            } else {
                engine.enqueue_command(CmdPlacePendingOrder{
                    PendingOrderKind::OptionTakeProfit, opt_pos->symbol, opt_pos->id, 0, tp_trig, 0});
                toast_text_ = "Take-Profit set @ " + ui::fmt_money(tp_trig, false) + "/ct";
            }
            toast_is_error_ = false;
            toast_total_sec_ = 2.6f;
            toast_remaining_sec_ = 2.6f;
            push_feedback_cue_locked(UiFeedbackCueKind::FillSuccess, 0.45f);
        }

        const std::string sl_lbl = (active_sl_id != 0 ? "SL " : "+SL ") + ui::fmt_money_whole(active_sl_px) + "/ct";
        ui.rect(140.0f, ord_y, 114.0f, 28.0f, (ui.hovered(140.0f, ord_y, 114.0f, 28.0f) || sl_foc) ? ui::kHover : ui::kRust, 8.0f);
        if (active_sl_id != 0) ui.rect_outline(140.0f, ord_y, 114.0f, 28.0f, ui::kCoral, 8.0f, 1.2f);
        if (sl_foc) ui.focus_ring(139.0f, ord_y - 1.0f, 116.0f, 30.0f, 9.0f);
        ui.text_in_box(140.0f, ord_y, 114.0f, 28.0f, sl_lbl, 11.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kCoral, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(140.0f, ord_y, 114.0f, 28.0f)) {
            if (active_sl_id != 0) {
                engine.enqueue_command(CmdCancelPendingOrder{active_sl_id});
                toast_text_ = "Cancelled Auto SL order";
            } else {
                engine.enqueue_command(CmdPlacePendingOrder{
                    PendingOrderKind::OptionStopLoss, opt_pos->symbol, opt_pos->id, 0, sl_trig, 0});
                toast_text_ = "Stop-Loss set @ " + ui::fmt_money(sl_trig, false) + "/ct";
            }
            toast_is_error_ = false;
            toast_total_sec_ = 2.6f;
            toast_remaining_sec_ = 2.6f;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.45f);
        }

        const bool roll_hi = (opt_pos->expiring_soon || opt_pos->assignment_risk);
        ui.rect(260.0f, ord_y, 112.0f, 28.0f, (ui.hovered(260.0f, ord_y, 112.0f, 28.0f) || rl_foc) ? ui::kHover : (roll_hi ? ui::kAmberBg : ui::kBlueBg), 8.0f);
        if (roll_hi) ui.rect_outline(260.0f, ord_y, 112.0f, 28.0f, ui::kAmber.with_alpha(0.7f), 8.0f, 1.0f);
        if (rl_foc) ui.focus_ring(259.0f, ord_y - 1.0f, 114.0f, 30.0f, 9.0f);
        ui.text_in_box(260.0f, ord_y, 112.0f, 28.0f, "Roll +24H", 11.0f, VISE_TEXT_WEIGHT_BOLD, roll_hi ? ui::kAmber : ui::kBlue, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(260.0f, ord_y, 112.0f, 28.0f)) {
            const double roll_exp = std::max(24.0, opt_pos->hours_remaining + 24.0);
            engine.enqueue_command(CmdRollOption{opt_pos->id, opt_pos->strike, roll_exp, 0});
            toast_text_ = "Rolling " + opt_pos->symbol + " " + ui::fmt_strike(opt_pos->strike) + " out +24H";
            toast_is_error_ = false;
            toast_total_sec_ = 2.8f;
            toast_remaining_sec_ = 2.8f;
            push_feedback_cue_locked(UiFeedbackCueKind::FillSuccess, 0.5f);
        }

        // Bottom CTAs: View Chart (1) + Close Half (2, if >= 2 cts) + Primary Close All (0)
        const float row1_y = 616.0f;
        const bool has_half = (opt_pos->contracts >= 2);
        const float vc_w = has_half ? 170.0f : 352.0f;

        const bool vc_foc = show_focus_ring() && focus_idx_ == 1;
        const bool vc_hov = ui.hovered(20.0f, row1_y, vc_w, 42.0f);
        ui.rect(20.0f, row1_y, vc_w, 42.0f, (vc_hov || vc_foc) ? ui::kHover : ui::kRaised, 11.0f);
        if (vc_foc) ui.focus_ring(19.0f, row1_y - 1.0f, vc_w + 2.0f, 44.0f, 12.0f);
        ui.text_in_box(20.0f, row1_y, vc_w, 42.0f, "View chart", 13.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(20.0f, row1_y, vc_w, 42.0f)) {
            selected_symbol_ = opt_pos->symbol;
            phone_back_screen_ = PhoneScreen::PositionDetail;
            transition_phone_screen_locked(PhoneScreen::TickerDetail, 1);
            return;
        }

        auto dispatch_close = [&](int32_t close_cts) {
            const int32_t eff_cts = (close_cts <= 0) ? opt_pos->contracts : close_cts;
            OrderReceipt rc;
            rc.symbol = opt_pos->symbol;
            rc.company_name = tk ? tk->name : opt_pos->symbol;
            rc.title = is_short ? "Bought to close" : "Sold to close";
            rc.instrument = title;
            rc.quantity = std::to_string(eff_cts) + (eff_cts == 1 ? " contract" : " contracts");
            rc.fill_price = ui::fmt_money(mark_ct, false);
            rc.total_label = is_short ? "Cost to close" : "Proceeds";
            rc.total_value = ui::fmt_money(mark_ct * static_cast<double>(eff_cts), !is_short);
            rc.footer_note = "Settled via BuckMe.";
            execute_and_record(engine, CmdCloseOption{opt_pos->id, close_cts}, std::move(rc));
        };

        if (has_half) {
            const int32_t half_cts = std::max(1, opt_pos->contracts / 2);
            const bool ch_foc = show_focus_ring() && focus_idx_ == 2;
            const bool ch_hov = ui.hovered(202.0f, row1_y, 170.0f, 42.0f);
            ui.rect(202.0f, row1_y, 170.0f, 42.0f, (ch_hov || ch_foc) ? ui::kHover : ui::kRaised, 11.0f);
            if (ch_foc) ui.focus_ring(201.0f, row1_y - 1.0f, 172.0f, 44.0f, 12.0f);
            ui.text_in_box(202.0f, row1_y, 170.0f, 42.0f,
                           "Close " + std::to_string(half_cts) + (half_cts == 1 ? " ct" : " cts"),
                           13.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
            if (ui.clicked(202.0f, row1_y, 170.0f, 42.0f)) {
                dispatch_close(half_cts);
                return;
            }
        }

        const float cta_y = 668.0f;
        const ui::Color cta_bg = (opt_pos->unrealized_pnl >= 0.0) ? ui::kMint : ui::kCoral;
        const double est_settle = mark_ct * static_cast<double>(opt_pos->contracts);
        const std::string cta_lbl = is_short
                                        ? ("Buy back all (" + ui::fmt_money_whole(est_settle) + ")")
                                        : ("Cash out all (" + ui::fmt_money_whole(est_settle) + ")");
        ui.rect(20.0f, cta_y, 352.0f, 48.0f, cta_bg, 12.0f);
        if (show_focus_ring() && focus_idx_ == 0) ui.focus_ring(18.0f, cta_y - 2.0f, 356.0f, 52.0f, 13.0f);
        ui.text_in_box(20.0f, cta_y, 352.0f, 48.0f, cta_lbl, 15.0f, VISE_TEXT_WEIGHT_BOLD, ui::kNight, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(20.0f, cta_y, 352.0f, 48.0f)) {
            dispatch_close(0);
            return;
        }
    } else if (sh_pos) {
        const auto* tk = find_ticker(snap, sh_pos->symbol);
        draw_logo_badge(ui, sh_pos->symbol, tk ? tk->accent_hex : "#7CAEFF", 20.0f, 102.0f, 40.0f, 11.0f);
        ui.text_in_box(72.0f, 100.0f, 220.0f, 22.0f, sh_pos->symbol + " shares", 16.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(72.0f, 123.0f, 240.0f, 18.0f, tk ? tk->name : sh_pos->symbol, 12.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);

        ui.text_in_box(20.0f, 158.0f, 352.0f, 44.0f, ui::fmt_money(sh_pos->market_value, false), 34.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        const ui::Color pnl_col = sh_pos->unrealized_pnl >= 0.0 ? ui::kMint : ui::kCoral;
        const std::string pnl_str = ui::fmt_money(sh_pos->unrealized_pnl, true) + " (" + ui::fmt_pct(sh_pos->unrealized_pnl_pct, true) + ")";
        ui.text_in_box(20.0f, 204.0f, 352.0f, 22.0f, pnl_str, 14.5f, VISE_TEXT_WEIGHT_SEMIBOLD, pnl_col, VISE_TEXT_ALIGN_LEFT);

        ui.rect(20.0f, 242.0f, 352.0f, 188.0f, ui::kPlate, 16.0f);
        auto row = [&](float y, const char* l, const std::string& r) {
            ui.text_in_box(36.0f, y, 170.0f, 20.0f, l, 13.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
            ui.text_in_box(206.0f, y, 150.0f, 20.0f, r, 13.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_RIGHT);
        };
        row(262.0f, "Total shares", std::to_string(sh_pos->quantity));
        row(294.0f, "Unlocked / sellable", std::to_string(sh_pos->unlocked_quantity));
        row(326.0f, "Locked for CC", std::to_string(sh_pos->locked_for_calls));
        row(358.0f, "Avg cost", ui::fmt_money(sh_pos->avg_cost, false));
        row(390.0f, "Spot price", ui::fmt_money(sh_pos->current_price, false));

        const bool vc_foc = show_focus_ring() && focus_idx_ == 1;
        ui.rect(20.0f, 616.0f, 352.0f, 42.0f, (vc_foc || ui.hovered(20.0f, 616.0f, 352.0f, 42.0f)) ? ui::kHover : ui::kRaised, 11.0f);
        if (vc_foc) ui.focus_ring(19.0f, 615.0f, 354.0f, 44.0f, 12.0f);
        ui.text_in_box(20.0f, 616.0f, 352.0f, 42.0f, "View chart", 14.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(20.0f, 616.0f, 352.0f, 42.0f)) {
            selected_symbol_ = sh_pos->symbol;
            phone_back_screen_ = PhoneScreen::PositionDetail;
            transition_phone_screen_locked(PhoneScreen::TickerDetail, 1);
            return;
        }

        const bool can_sell = (sh_pos->unlocked_quantity > 0);
        const bool sell_foc = show_focus_ring() && focus_idx_ == 0;
        ui.rect(20.0f, 668.0f, 352.0f, 48.0f, can_sell ? ui::kCoral : ui::kRaised, 12.0f);
        if (sell_foc) ui.focus_ring(18.0f, 666.0f, 356.0f, 52.0f, 13.0f);
        ui.text_in_box(20.0f, 668.0f, 352.0f, 48.0f,
                       can_sell ? ("Sell all " + std::to_string(sh_pos->unlocked_quantity) + " shares") : "Shares locked for Covered Calls",
                       14.5f, VISE_TEXT_WEIGHT_BOLD, can_sell ? ui::kNight : ui::kDim, VISE_TEXT_ALIGN_CENTER);
        if (can_sell && ui.clicked(20.0f, 668.0f, 352.0f, 48.0f)) {
            OrderReceipt rc;
            rc.symbol = sh_pos->symbol;
            rc.company_name = tk ? tk->name : sh_pos->symbol;
            rc.title = "Sale complete";
            rc.instrument = sh_pos->symbol + " shares";
            rc.quantity = std::to_string(sh_pos->unlocked_quantity) + " shares";
            rc.fill_price = ui::fmt_money(sh_pos->current_price, false);
            rc.total_label = "Proceeds";
            rc.total_value = ui::fmt_money(sh_pos->current_price * static_cast<double>(sh_pos->unlocked_quantity), false);
            rc.footer_note = "Settled via BuckMe.";
            execute_and_record(engine, CmdSellShares{sh_pos->symbol, sh_pos->unlocked_quantity}, std::move(rc));
        }
    }
}

// ---------- Interactive 5-Step Onboarding (New FigCraft OB 01..05 + Apple Easings) ----------
void HoodwinkOverlay::render_phone_onboarding(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine)
{
    onboard_step_ = std::clamp(onboard_step_, 0, 4);
    onboard_sim_phase_ = std::clamp(onboard_sim_phase_, 0, 2);
    onboard_opt_mode_ = std::clamp(onboard_opt_mode_, 0, 2);
    onboard_heat_preset_ = std::clamp(onboard_heat_preset_, 0, 2);

    auto go_step = [&](int32_t next) {
        next = std::clamp(next, 0, 4);
        if (next != onboard_step_) {
            onboard_step_dir_ = (next > onboard_step_) ? 1 : -1;
            onboard_step_ = next;
            onboard_step_enter_t_ = 0.0f;
            if (next == 1) onboard_sim_t_ = 0.0f;
            if (next == 2) onboard_burst_t_ = 0.0f;
            if (next == 3) onboard_heat_stars_t_ = 0.0f;
        }
    };

    // Staggered Apple-eased entrance helper
    const float enter_p = ui::anim::apple_snappy(onboard_step_enter_t_);
    const float slide_dx = (1.0f - enter_p) * static_cast<float>(onboard_step_dir_) * 26.0f;
    const float base_alpha = ui.alpha_mul;

    auto draw_small_hw_badge = [&](float x, float y, float sz) {
        ui.rect(x, y, sz, sz, ui::rgb_hex(0x0D241E), 5.0f);
        ui.rect_outline(x, y, sz, sz, ui::kMint.with_alpha(0.35f), 5.0f, 1.0f);
        draw_brand_mark(ui, x + 2.5f, y + sz * 0.23f, sz * 0.54f);
    };

    auto draw_buckme_circle = [&](float cx, float cy, float size) {
        const char* bkey = buckme_tier_key(std::max(snap.total_equity, snap.cash_available));
        if (!logos_.draw_logo(ui.draw, bkey, ui.sx(cx - size * 0.5f), ui.sy(cy - size * 0.5f),
                              ui.sv(size), ui.sv(size), ui.eff_alpha(1.0f))) {
            ui.circle(cx, cy, size * 0.5f, ui::rgb_hex(0x7C2AE8));
            ui.text_in_box(cx - size * 0.5f, cy - size * 0.5f, size, size, "b",
                           size * 0.56f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
        }
    };

    // Crisp vector icons matching the new OB 01 / OB 04 screens (bold strokes for DX12 clarity)
    auto draw_globe_icon = [&](float cx, float cy, ui::Color c) {
        ui.circle(cx, cy, 10.5f, c.with_alpha(0.10f));
        ui.rect_outline(cx - 10.5f, cy - 10.5f, 21.0f, 21.0f, c, 10.5f, 1.85f);
        ui.rect_outline(cx - 4.8f, cy - 10.5f, 9.6f, 21.0f, c, 4.8f, 1.55f);
        ui.line(cx - 9.5f, cy, cx + 9.5f, cy, c, 1.55f);
    };
    auto draw_trend_icon = [&](float cx, float cy, ui::Color c) {
        ui.line(cx - 9.5f, cy + 5.0f, cx - 2.0f, cy - 1.5f, c, 2.1f);
        ui.line(cx - 2.0f, cy - 1.5f, cx + 2.5f, cy + 2.5f, c, 2.1f);
        ui.line(cx + 2.5f, cy + 2.5f, cx + 9.5f, cy - 5.5f, c, 2.1f);
        ui.line(cx + 4.0f, cy - 5.5f, cx + 9.5f, cy - 5.5f, c, 2.1f);
        ui.line(cx + 9.5f, cy - 5.5f, cx + 9.5f, cy, c, 2.1f);
    };
    auto draw_trend_down_icon = [&](float cx, float cy, ui::Color c) {
        ui.line(cx - 9.5f, cy - 5.0f, cx - 2.0f, cy + 1.5f, c, 2.1f);
        ui.line(cx - 2.0f, cy + 1.5f, cx + 2.5f, cy - 2.0f, c, 2.1f);
        ui.line(cx + 2.5f, cy - 2.0f, cx + 9.5f, cy + 5.5f, c, 2.1f);
        ui.line(cx + 4.0f, cy + 5.5f, cx + 9.5f, cy + 5.5f, c, 2.1f);
        ui.line(cx + 9.5f, cy + 5.5f, cx + 9.5f, cy, c, 2.1f);
    };
    auto draw_shield_icon = [&](float cx, float cy, ui::Color c) {
        ui.line(cx, cy - 10.0f, cx + 8.0f, cy - 6.2f, c, 1.9f);
        ui.line(cx, cy - 10.0f, cx - 8.0f, cy - 6.2f, c, 1.9f);
        ui.line(cx - 8.0f, cy - 6.2f, cx - 7.0f, cy + 2.2f, c, 1.9f);
        ui.line(cx + 8.0f, cy - 6.2f, cx + 7.0f, cy + 2.2f, c, 1.9f);
        ui.line(cx - 7.0f, cy + 2.2f, cx, cy + 9.8f, c, 1.9f);
        ui.line(cx + 7.0f, cy + 2.2f, cx, cy + 9.8f, c, 1.9f);
        ui.line(cx, cy - 3.5f, cx, cy + 1.8f, c, 1.9f);
        ui.circle(cx, cy + 5.0f, 1.25f, c);
    };
    auto draw_bolt_icon = [&](float cx, float cy, ui::Color c) {
        const float xs[6] = {cx + 2.2f, cx - 6.5f, cx, cx - 2.2f, cx + 6.5f, cx};
        const float ys[6] = {cy - 10.5f, cy + 1.2f, cy + 1.2f, cy + 10.5f, cy - 1.6f, cy - 1.6f};
        ui.fill_polygon(xs, ys, 6, c);
    };
    auto draw_wheel_icon = [&](float cx, float cy, ui::Color c) {
        ui.rect_outline(cx - 9.0f, cy - 9.0f, 18.0f, 18.0f, c, 9.0f, 1.9f);
        ui.rect(cx - 11.0f, cy - 2.2f, 22.0f, 4.4f, ui::kNight, 0.0f);
        ui.line(cx - 9.0f, cy - 1.5f, cx - 5.8f, cy - 4.8f, c, 1.85f);
        ui.line(cx - 9.0f, cy - 1.5f, cx - 12.0f, cy - 4.5f, c, 1.85f);
        ui.line(cx + 9.0f, cy + 1.5f, cx + 5.8f, cy + 4.8f, c, 1.85f);
        ui.line(cx + 9.0f, cy + 1.5f, cx + 12.0f, cy + 4.5f, c, 1.85f);
    };
    auto draw_eye_icon = [&](float cx, float cy, ui::Color c) {
        ui.rect_outline(cx - 11.0f, cy - 6.8f, 22.0f, 13.6f, c, 6.8f, 1.85f);
        ui.circle(cx, cy, 3.6f, c);
        ui.circle(cx, cy, 1.5f, ui::kNight);
    };
    auto draw_check_mark = [&](float cx, float cy, float sz, ui::Color c, float th = 2.1f) {
        ui.line(cx - sz * 0.45f, cy + sz * 0.05f, cx - sz * 0.12f, cy + sz * 0.38f, c, th);
        ui.line(cx - sz * 0.12f, cy + sz * 0.38f, cx + sz * 0.48f, cy - sz * 0.32f, c, th);
    };

    // Helper: mathematically exact vertex projection matching draw_area_chart()
    auto chart_point_pos = [&](const std::vector<double>& pts, double baseline, size_t idx,
                               float cx, float cy, float cw, float ch,
                               float& out_x, float& out_y) {
        double mn = baseline > 0.0 ? baseline : pts.front();
        double mx = mn;
        for (double v : pts) {
            mn = std::min(mn, v);
            mx = std::max(mx, v);
        }
        double span = mx - mn;
        if (span < std::max(0.05, std::abs(mx) * 0.008)) {
            const double pad = std::max(0.25, std::abs(mx) * 0.02);
            mn -= pad;
            mx += pad;
            span = mx - mn;
        } else {
            mn -= span * 0.14;
            mx += span * 0.14;
            span = mx - mn;
        }
        const float pad_top = 12.0f;
        const float pad_bot = 8.0f;
        const float usable_h = std::max(10.0f, ch - pad_top - pad_bot);
        const float curve_w = std::max(8.0f, cw - 7.0f);
        const float step_x = curve_w / static_cast<float>(pts.size() - 1);
        const size_t clamped = std::min(idx, pts.size() - 1);
        const double norm = std::clamp((pts[clamped] - mn) / span, 0.0, 1.0);
        out_x = cx + step_x * static_cast<float>(clamped);
        out_y = cy + pad_top + usable_h * static_cast<float>(1.0 - norm);
    };

    // ==================== TOP PROGRESS BAR + BACK + SKIP ====================
    if (onboard_step_ > 0) {
        if (ui.hovered(10.0f, 46.0f, 32.0f, 32.0f))
            ui.rect(12.0f, 48.0f, 28.0f, 28.0f, ui::kRaised, 8.0f);
        ui.icon_back(16.0f, 50.0f, ui::kMist);
        if (ui.clicked(10.0f, 46.0f, 32.0f, 32.0f)) {
            go_step(onboard_step_ - 1);
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
            return;
        }
    }

    const float bar_start_x = 50.0f;
    const float bar_total_w = 278.0f;
    const float seg_gap = 6.0f;
    const float seg_w = (bar_total_w - seg_gap * 4.0f) / 5.0f;
    for (int i = 0; i < 5; ++i) {
        const float sx = bar_start_x + static_cast<float>(i) * (seg_w + seg_gap);
        ui.rect(sx, 60.0f, seg_w, 4.0f, ui::rgb_hex(0x23262C), 2.0f);
        const float fill = std::clamp(onboard_prog_fill_ + 1.0f - static_cast<float>(i), 0.0f, 1.0f);
        if (fill > 0.01f) {
            const ui::Color sc = (i == onboard_step_) ? ui::kMint : ui::kMint.with_alpha(0.55f);
            ui.rect(sx, 60.0f, seg_w * fill, 4.0f, sc, 2.0f);
        }
        if (ui.clicked(sx, 48.0f, seg_w, 28.0f)) {
            go_step(i);
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
        }
    }

    const bool sk_hov = ui.hovered(332.0f, 48.0f, 46.0f, 28.0f);
    ui.text_in_box(332.0f, 48.0f, 46.0f, 28.0f, "Skip", 12.5f, VISE_TEXT_WEIGHT_SEMIBOLD,
                   sk_hov ? ui::kWhite : ui::kMist, VISE_TEXT_ALIGN_RIGHT);
    if (ui.clicked(332.0f, 46.0f, 48.0f, 32.0f)) {
        engine.enqueue_command(CmdCompleteOnboarding{onboard_hustle_, "RON"});
        transition_phone_screen_locked(PhoneScreen::Home, 1);
        return;
    }

    // Apply subtle horizontal slide + fade to step content
    const float prev_ox = ui.ox;
    ui.ox = prev_ox + ui.sv(slide_dx);
    ui.alpha_mul = base_alpha * std::clamp(0.15f + 0.85f * enter_p, 0.0f, 1.0f);

    // ==================== OB 01 / WELCOME ====================
    if (onboard_step_ == 0) {
        // Dynamically centered Brand Mark + Wordmark
        const float bm_h = 34.0f;
        float bm_aspect = 242.0f / 168.348f;
        if (const RgbaImage* img = logos_.find_image("HOODWINK"); img && img->height > 0)
            bm_aspect = static_cast<float>(img->width) / static_cast<float>(img->height);
        const float bm_w = bm_h * bm_aspect;
        float hw_tw = 0.0f, hw_th = 0.0f;
        ui.measure_text("Hoodwink", 34.0f, VISE_TEXT_WEIGHT_BOLD, hw_tw, hw_th);
        const float hdr_gap = 10.0f;
        const float hdr_start = 196.0f - (bm_w + hdr_gap + hw_tw) * 0.5f;
        draw_brand_mark(ui, hdr_start, 114.0f, bm_h);
        ui.text_in_box(hdr_start + bm_w + hdr_gap, 108.0f, hw_tw + 8.0f, 44.0f, "Hoodwink", 34.0f,
                       VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(20.0f, 158.0f, 352.0f, 20.0f, "LEONIDA MARKETS", 12.5f, VISE_TEXT_WEIGHT_SEMIBOLD,
                       ui::kMist, VISE_TEXT_ALIGN_CENTER);

        // 3-row fading parallax ticker marquee (larger crisp logos + readable labels)
        static constexpr const char* kMqRows[3][5] = {
            {"RON", "LTD", "FLC", "GRP", "BSH"},
            {"LMB", "GRP", "BSH", "DAC", "POL"},
            {"COIL", "YHT", "VAP", "BLG", "SUB"},
        };
        static constexpr double kMqPct[3][5] = {
            {-4.2, +3.6, -2.1, +1.8, -0.9},
            {-1.4, +4.8, +1.4, -3.2, +2.7},
            {+0.9, -2.6, +3.1, -1.8, +4.2},
        };
        ui.push_clip(18.0f, 192.0f, 356.0f, 130.0f);
        for (int row = 0; row < 3; ++row) {
            const float ry = 196.0f + static_cast<float>(row) * 43.0f;
            const float row_alpha = (row == 0) ? 1.0f : (row == 1 ? 0.56f : 0.22f);
            const float speed = (row == 0) ? 1.0f : (row == 1 ? -0.72f : 0.55f);
            const float step_w = 148.0f;
            const float wrap_w = step_w * 5.0f;
            float shift = std::fmod(onboard_marquee_x_ * speed, wrap_w);
            if (shift < 0.0f) shift += wrap_w;
            const float saved_a = ui.alpha_mul;
            ui.alpha_mul = saved_a * row_alpha;
            for (int rep = 0; rep < 2; ++rep) {
                for (int ci = 0; ci < 5; ++ci) {
                    const float mx = 20.0f + static_cast<float>(rep * 5 + ci) * step_w - shift - (row == 1 ? 42.0f : 0.0f);
                    if (mx + 140.0f < 10.0f || mx > 382.0f) continue;
                    const char* sym = kMqRows[row][ci];
                    const auto* tk = find_ticker(snap, sym);
                    const double pct = tk ? tk->change_pct : kMqPct[row][ci];
                    ui.rect(mx, ry, 140.0f, 36.0f, ui::rgb_hex(0x13161A), 10.0f);
                    ui.rect_outline(mx, ry, 140.0f, 36.0f, ui::kLine, 10.0f, 1.0f);
                    draw_logo_badge(ui, sym, tk ? tk->accent_hex : "#45EBB0", mx + 7.0f, ry + 7.0f, 22.0f, 11.0f);
                    ui.text_in_box(mx + 34.0f, ry, 46.0f, 36.0f, std::string("$") + sym, 12.0f,
                                   VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
                    ui.text_in_box(mx + 76.0f, ry, 57.0f, 36.0f, ui::fmt_pct(pct, true), 11.5f,
                                   VISE_TEXT_WEIGHT_BOLD, pct >= 0.0 ? ui::kMint : ui::kCoral, VISE_TEXT_ALIGN_RIGHT);
                }
            }
            ui.alpha_mul = saved_a;
        }
        // Subtle vertical vignette fade at bottom of marquee
        ui.rect_grad_v(18.0f, 260.0f, 356.0f, 62.0f, ui::kNight.with_alpha(0.0f), ui::kNight);
        ui.pop_clip();

        // Hero headline: "Turn street chaos into / [b] BuckMe." (dynamically centered!)
        ui.text_in_box(20.0f, 336.0f, 352.0f, 34.0f, "Turn street chaos into", 27.0f,
                       VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
        float bk_tw = 0.0f, bk_th = 0.0f;
        ui.measure_text("BuckMe.", 28.0f, VISE_TEXT_WEIGHT_BOLD, bk_tw, bk_th);
        const float bk_sz = 28.0f;
        const float bk_gap = 8.0f;
        const float bk_start = 196.0f - (bk_sz + bk_gap + bk_tw) * 0.5f;
        draw_buckme_circle(bk_start + bk_sz * 0.5f, 391.0f, bk_sz);
        ui.text_in_box(bk_start + bk_sz + bk_gap, 372.0f, bk_tw + 8.0f, 38.0f, "BuckMe.", 28.0f,
                       VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);

        // 3 clean icon value rows (larger crisp typography)
        struct FeatureRow {
            const char* title;
            const char* line1;
            const char* line2;
        };
        static constexpr FeatureRow kFeats[3] = {
            {"Real Impact",     "Your actions have real consequences,", "and you can take advantage of it."},
            {"Options Trading", "Profit when a company drops and",      "get paid to ride it back up."},
            {"Not Invisible",   "Make money quietly because your",      "noise and volume brings attention."},
        };
        for (int i = 0; i < 3; ++i) {
            const float fy = 432.0f + static_cast<float>(i) * 66.0f;
            const float icx = 52.0f;
            const float icy = fy + 26.0f;
            if (i == 0) draw_globe_icon(icx, icy, ui::kWhite);
            else if (i == 1) draw_trend_icon(icx, icy, ui::kWhite);
            else draw_shield_icon(icx, icy, ui::kWhite);
            ui.text_in_box(78.0f, fy, 286.0f, 20.0f, kFeats[i].title, 15.0f,
                           VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
            ui.text_in_box(78.0f, fy + 21.0f, 286.0f, 17.0f, kFeats[i].line1, 12.5f,
                           VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
            ui.text_in_box(78.0f, fy + 38.0f, 286.0f, 17.0f, kFeats[i].line2, 12.5f,
                           VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
        }

        // Dynamically centered simulation callout line
        const char* sim_note = "Simulate your first option by blowing up a tanker!";
        float sn_tw = 0.0f, sn_th = 0.0f;
        ui.measure_text(sim_note, 12.5f, VISE_TEXT_WEIGHT_REGULAR, sn_tw, sn_th);
        const float sn_start = 196.0f - (22.0f + 8.0f + sn_tw) * 0.5f;
        draw_small_hw_badge(sn_start, 650.0f, 22.0f);
        ui.text_in_box(sn_start + 30.0f, 648.0f, sn_tw + 8.0f, 26.0f, sim_note, 12.5f,
                       VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);

        // Primary CTA + subtle skip link (clean bottom bezel breathing room)
        const bool cta_hov = ui.hovered(20.0f, 706.0f, 352.0f, 52.0f);
        ui.rect(20.0f, 706.0f, 352.0f, 52.0f, cta_hov ? ui::rgb_hex(0x5FF5C0) : ui::kMint, 14.0f);
        ui.text_in_box(20.0f, 706.0f, 352.0f, 52.0f, "Show me how", 16.0f,
                       VISE_TEXT_WEIGHT_BOLD, ui::kNight, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(20.0f, 706.0f, 352.0f, 52.0f)) {
            go_step(1);
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.45f);
        }

        const bool jmp_hov = ui.hovered(50.0f, 766.0f, 292.0f, 24.0f);
        ui.text_in_box(50.0f, 766.0f, 292.0f, 24.0f, "I already know options — jump in",
                       13.0f, VISE_TEXT_WEIGHT_REGULAR, jmp_hov ? ui::kWhite : ui::kMist, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(50.0f, 766.0f, 292.0f, 24.0f)) {
            engine.enqueue_command(CmdCompleteOnboarding{onboard_hustle_, "RON"});
            transition_phone_screen_locked(PhoneScreen::Home, 1);
        }

        ui.ox = prev_ox;
        ui.alpha_mul = base_alpha;
        return;
    }

    // ==================== OB 02 / WORLD LOOP (CALM · HIT · REBOUND) ====================
    if (onboard_step_ == 1) {
        const bool is_hit = (onboard_sim_phase_ == 1);
        const bool is_reb = (onboard_sim_phase_ == 2);
        const float sp = ui::anim::apple_snappy(onboard_sim_t_);
        const float bob = std::sin(anim_time_sec_ * 4.2f) * (is_hit ? 0.0f : 1.4f);

        // Animated RON Tanker Vector Illustration (center around x=196, y=168)
        const float tcx = 196.0f;
        const float tcy = 168.0f + bob;
        // Speed lines
        for (int li = 0; li < 6; ++li) {
            const float ly = 136.0f + static_cast<float>(li) * 12.0f;
            const float loff = std::fmod(anim_time_sec_ * (is_reb ? 90.0f : 55.0f) + li * 47.0f, 180.0f);
            const float lx = 90.0f + (180.0f - loff);
            const float lw = 28.0f + (li % 3) * 18.0f;
            ui.line(std::max(54.0f, lx - lw), ly, std::min(338.0f, lx), ly,
                    ui::kLine.with_alpha(is_hit ? 0.35f : 0.75f), 2.0f);
        }

        if (is_hit) {
            // Spiky coral/amber explosion burst behind tanker (scaled by Apple snappy ease!)
            const float burst_s = 0.45f + 0.55f * sp;
            const float bx[12] = {
                tcx - 74 * burst_s, tcx - 42 * burst_s, tcx - 56 * burst_s, tcx - 20 * burst_s,
                tcx - 8 * burst_s,  tcx + 24 * burst_s, tcx + 58 * burst_s, tcx + 38 * burst_s,
                tcx + 84 * burst_s, tcx + 30 * burst_s, tcx,                tcx - 42 * burst_s,
            };
            const float by[12] = {
                tcy - 18 * burst_s, tcy - 28 * burst_s, tcy - 54 * burst_s, tcy - 34 * burst_s,
                tcy - 68 * burst_s, tcy - 36 * burst_s, tcy - 56 * burst_s, tcy - 22 * burst_s,
                tcy - 8 * burst_s,  tcy + 6 * burst_s,  tcy + 14 * burst_s, tcy + 6 * burst_s,
            };
            ui.fill_polygon(bx, by, 12, ui::rgb_hex(0xFF7B54));
            const float ix[10] = {
                tcx - 46 * burst_s, tcx - 18 * burst_s, tcx - 4 * burst_s, tcx + 16 * burst_s,
                tcx + 42 * burst_s, tcx + 18 * burst_s, tcx + 6 * burst_s, tcx - 10 * burst_s,
                tcx - 28 * burst_s, tcx - 32 * burst_s,
            };
            const float iy[10] = {
                tcy - 10 * burst_s, tcy - 24 * burst_s, tcy - 44 * burst_s, tcy - 22 * burst_s,
                tcy - 12 * burst_s, tcy - 2 * burst_s,  tcy + 4 * burst_s,  tcy - 4 * burst_s,
                tcy + 2 * burst_s,  tcy - 6 * burst_s,
            };
            ui.fill_polygon(ix, iy, 10, ui::kAmber);
        }

        // Tanker chassis + tank + cab (tilted slightly upward on crash impact!)
        const float tilt = is_hit ? -7.0f * (0.4f + 0.6f * (1.0f - sp * 0.25f)) : 0.0f;
        // Main barrel
        const float tank_x = tcx - 72.0f;
        const float tank_y = tcy - 28.0f + tilt * 0.35f;
        ui.rect(tank_x, tank_y, 96.0f, 38.0f, ui::rgb_hex(0x16191D), 17.0f);
        ui.rect_outline(tank_x, tank_y, 96.0f, 38.0f, ui::kWhite, 17.0f, 2.2f);
        // RON orange stripe + text
        ui.rect(tank_x + 4.0f, tank_y + 11.0f, 88.0f, 16.0f, ui::rgb_hex(0xE87E3C), 2.0f);
        ui.text_in_box(tank_x, tank_y + 10.0f, 96.0f, 18.0f, "RON", 12.5f,
                       VISE_TEXT_WEIGHT_BOLD, ui::kNight, VISE_TEXT_ALIGN_CENTER);
        // Top dome hatch
        ui.rect(tank_x + 28.0f, tank_y - 6.0f, 34.0f, 7.0f, ui::kWhite, 3.0f);
        // Cab
        const ui::Color cab_col = is_hit ? ui::kCoral : ui::kMint;
        ui.rect(tcx + 26.0f, tank_y + 6.0f - tilt * 0.3f, 40.0f, 32.0f, cab_col, 7.0f);
        ui.rect(tcx + 36.0f, tank_y + 11.0f - tilt * 0.3f, 22.0f, 13.0f, ui::kNight, 3.0f);
        // Wheels
        const float wy = tank_y + 40.0f;
        for (float wx : {tcx - 54.0f, tcx - 34.0f, tcx + 12.0f, tcx + 48.0f}) {
            ui.circle(wx, wy, 9.0f, ui::kWhite);
            ui.circle(wx, wy, 5.5f, ui::kNight);
            ui.circle(wx, wy, 2.2f, ui::kMist);
        }

        if (is_reb) {
            // Crisp mint upward zigzag arrow above tanker
            const float ay = 114.0f - sp * 4.0f;
            ui.line(tcx + 6.0f, ay + 12.0f, tcx + 22.0f, ay - 2.0f, ui::kMint, 2.6f);
            ui.line(tcx + 22.0f, ay - 2.0f, tcx + 30.0f, ay + 5.0f, ui::kMint, 2.6f);
            ui.line(tcx + 30.0f, ay + 5.0f, tcx + 48.0f, ay - 12.0f, ui::kMint, 2.6f);
            ui.line(tcx + 38.0f, ay - 12.0f, tcx + 48.0f, ay - 12.0f, ui::kMint, 2.6f);
            ui.line(tcx + 48.0f, ay - 12.0f, tcx + 48.0f, ay - 2.0f, ui::kMint, 2.6f);
        }

        // Dynamic Title & Subtitle
        const char* title = is_hit ? "RON tanks. LTD wins."
                            : (is_reb ? "Guess who's back." : "One tanker. Two stocks.");
        const char* sub1 = is_hit ? "RON is short on fuel. Drivers are filling up"
                           : (is_reb ? "RON's trucks are rolling again. The price is"
                                     : "Take out a RON tanker and watch what");
        const char* sub2 = is_hit ? "at LTD instead."
                           : (is_reb ? "up 16% from the low."
                                     : "happens to its biggest rival.");
        ui.text_in_box(20.0f, 228.0f, 352.0f, 34.0f, title, 27.0f,
                       VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
        ui.text_in_box(20.0f, 268.0f, 352.0f, 19.0f, sub1, 13.5f,
                       VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_CENTER);
        ui.text_in_box(20.0f, 287.0f, 352.0f, 19.0f, sub2, 13.5f,
                       VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_CENTER);

        // Clean borderless area chart with mathematically EXACT Hit / Low pin on trend vertex!
        static const std::vector<double> kSim0 = {47.6, 47.9, 47.7, 48.1, 47.8, 48.0, 47.9, 48.1, 47.9, 48.15, 48.20};
        static const std::vector<double> kSim1 = {48.1, 48.2, 48.0, 48.1, 44.8, 42.3, 41.8, 41.2, 40.9, 40.6, 40.48};
        static const std::vector<double> kSim2 = {48.1, 48.2, 45.2, 41.6, 40.4, 41.9, 43.2, 44.8, 45.6, 46.5, 46.95};
        const auto& pts = is_hit ? kSim1 : (is_reb ? kSim2 : kSim0);
        const float ch_x = 22.0f, ch_y = 322.0f, ch_w = 348.0f, ch_h = 126.0f;
        draw_area_chart(ui, pts, 48.20, ch_x, ch_y, ch_w, ch_h, !is_hit, onboard_sim_phase_ == 0,
                        false, "", false, nullptr, nullptr, nullptr, 1);

        if (is_hit) {
            float mx = 0.0f, my = 0.0f;
            chart_point_pos(pts, 48.20, 3u, ch_x, ch_y, ch_w, ch_h, mx, my); // exact peak before crash
            ui.circle(mx, my, 8.5f, ui::kAmber.with_alpha(0.24f));
            ui.circle(mx, my, 4.8f, ui::kAmber);
            ui.circle(mx, my, 2.0f, ui::kNight);
            ui.text_in_box(mx - 24.0f, my - 26.0f, 48.0f, 18.0f, "Hit", 12.5f,
                           VISE_TEXT_WEIGHT_BOLD, ui::kAmber, VISE_TEXT_ALIGN_CENTER);
        } else if (is_reb) {
            float mx = 0.0f, my = 0.0f;
            chart_point_pos(pts, 48.20, 4u, ch_x, ch_y, ch_w, ch_h, mx, my); // exact trough $40.40
            ui.circle(mx, my, 8.5f, ui::kMint.with_alpha(0.24f));
            ui.circle(mx, my, 4.8f, ui::kMint);
            ui.circle(mx, my, 2.0f, ui::kNight);
            ui.text_in_box(mx - 24.0f, my + 10.0f, 48.0f, 18.0f, "Low", 12.5f,
                           VISE_TEXT_WEIGHT_BOLD, ui::kMint, VISE_TEXT_ALIGN_CENTER);
        }

        // Clean 2-row comparison list (RON vs LTD) separated by hairline divider
        const double ron_chg = ((onboard_ron_disp_ - 48.20) / 48.20) * 100.0;
        const double ltd_chg = ((onboard_ltd_disp_ - 62.50) / 62.50) * 100.0;

        // RON Row
        draw_logo_badge(ui, "RON", "#FF944E", 24.0f, 470.0f, 38.0f, 10.0f);
        ui.text_in_box(74.0f, 468.0f, 184.0f, 22.0f, "RON Oil & Fuel", 15.0f,
                       VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(74.0f, 490.0f, 184.0f, 18.0f,
                       is_hit ? "Fuel shortage" : (is_reb ? "Supply restored" : "Fuel supplier"),
                       12.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(262.0f, 468.0f, 106.0f, 22.0f, ui::fmt_money(onboard_ron_disp_, false), 15.5f,
                       VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_RIGHT);
        ui.text_in_box(262.0f, 490.0f, 106.0f, 18.0f, ui::fmt_pct(ron_chg, is_hit || is_reb), 13.0f,
                       VISE_TEXT_WEIGHT_BOLD, (is_hit || is_reb) ? ui::kCoral : ui::kMist, VISE_TEXT_ALIGN_RIGHT);

        ui.rect(24.0f, 522.0f, 344.0f, 1.0f, ui::kLine, 0.0f);

        // LTD Row
        draw_logo_badge(ui, "LTD", "#45EBB0", 24.0f, 536.0f, 38.0f, 10.0f);
        ui.text_in_box(74.0f, 534.0f, 184.0f, 22.0f, "LTD Gasoline", 15.0f,
                       VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(74.0f, 556.0f, 184.0f, 18.0f,
                       is_hit ? "Picking up customers" : (is_reb ? "Demand cooling" : "Closest rival"),
                       12.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(262.0f, 534.0f, 106.0f, 22.0f, ui::fmt_money(onboard_ltd_disp_, false), 15.5f,
                       VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_RIGHT);
        ui.text_in_box(262.0f, 556.0f, 106.0f, 18.0f, ui::fmt_pct(ltd_chg, is_hit || is_reb), 13.0f,
                       VISE_TEXT_WEIGHT_BOLD, (is_hit || is_reb) ? ui::kMint : ui::kMist, VISE_TEXT_ALIGN_RIGHT);

        // Dynamically centered subtle note row
        const char* note = is_hit ? "A put can pay when RON drops."
                           : (is_reb ? "A call can pay when RON climbs back."
                                     : "Just a simulation. Your BuckMe balance is safe.");
        float nt_tw = 0.0f, nt_th = 0.0f;
        ui.measure_text(note, 12.5f, VISE_TEXT_WEIGHT_REGULAR, nt_tw, nt_th);
        const float nt_start = 196.0f - (22.0f + 8.0f + nt_tw) * 0.5f;
        draw_small_hw_badge(nt_start, 636.0f, 22.0f);
        ui.text_in_box(nt_start + 30.0f, 634.0f, nt_tw + 8.0f, 26.0f, note, 12.5f,
                       VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);

        // Primary CTA + Secondary link
        const char* cta = (onboard_sim_phase_ == 0) ? "Blow up the tanker"
                          : (is_hit ? "Fast-forward to the rebound" : "Show me options");
        const bool cta_hov = ui.hovered(20.0f, 706.0f, 352.0f, 52.0f);
        ui.rect(20.0f, 706.0f, 352.0f, 52.0f, cta_hov ? ui::rgb_hex(0x5FF5C0) : ui::kMint, 14.0f);
        ui.text_in_box(20.0f, 706.0f, 352.0f, 52.0f, cta, 16.0f,
                       VISE_TEXT_WEIGHT_BOLD, ui::kNight, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(20.0f, 706.0f, 352.0f, 52.0f)) {
            if (onboard_sim_phase_ < 2) {
                ++onboard_sim_phase_;
                onboard_sim_t_ = 0.0f;
                if (onboard_sim_phase_ == 1) {
                    reject_shake_t_ = 0.44f;
                    push_feedback_cue_locked(UiFeedbackCueKind::BreakingAlert, 0.78f);
                } else {
                    spawn_confetti(196.0f, 290.0f, 30, true);
                    push_feedback_cue_locked(UiFeedbackCueKind::FillSuccess, 0.65f);
                }
            } else {
                go_step(2);
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
            }
        }

        const char* sec_lbl = is_reb ? "Replay the crash" : "Skip to options";
        const bool sec_hov = ui.hovered(90.0f, 766.0f, 212.0f, 24.0f);
        ui.text_in_box(90.0f, 766.0f, 212.0f, 24.0f, sec_lbl, 13.0f,
                       VISE_TEXT_WEIGHT_REGULAR, sec_hov ? ui::kWhite : ui::kMist, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(90.0f, 766.0f, 212.0f, 24.0f)) {
            if (is_reb) {
                onboard_sim_phase_ = 1;
                onboard_sim_t_ = 0.0f;
                reject_shake_t_ = 0.36f;
                push_feedback_cue_locked(UiFeedbackCueKind::BreakingAlert, 0.65f);
            } else {
                go_step(2);
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
            }
        }

        ui.ox = prev_ox;
        ui.alpha_mul = base_alpha;
        return;
    }

    // ==================== OB 03 / OPTIONS PLAYGROUND & QUIZ ====================
    if (onboard_step_ == 2) {
        const char* hline = (onboard_opt_mode_ == 0) ? "Up pays up."
                            : (onboard_opt_mode_ == 1) ? "Down pays up."
                                                       : "Keep the change.";
        ui.text_in_box(20.0f, 102.0f, 352.0f, 34.0f, hline, 28.0f,
                       VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);

        // Segmented pill control with SwiftUI-spring sliding white pill
        const float seg_bx = 20.0f;
        const float seg_by = 154.0f;
        const float seg_bw = 352.0f;
        const float seg_bh = 46.0f;
        ui.rect(seg_bx, seg_by, seg_bw, seg_bh, ui::rgb_hex(0x16181C), 12.0f);
        const float tab_w = (seg_bw - 8.0f) / 3.0f;
        const float pill_x = seg_bx + 4.0f + onboard_opt_pill_x_ * tab_w;
        ui.rect(pill_x, seg_by + 4.0f, tab_w, seg_bh - 8.0f, ui::kWhite, 9.0f);

        static constexpr const char* kOptTabs[3] = {"Buy call", "Buy put", "Wheel"};
        for (int ti = 0; ti < 3; ++ti) {
            const float tx = seg_bx + 4.0f + static_cast<float>(ti) * tab_w;
            const bool act = (onboard_opt_mode_ == ti);
            ui.text_in_box(tx, seg_by, tab_w, seg_bh, kOptTabs[ti], 14.0f,
                           VISE_TEXT_WEIGHT_BOLD, act ? ui::kNight : ui::kMist, VISE_TEXT_ALIGN_CENTER);
            if (ui.clicked(tx, seg_by, tab_w, seg_bh)) {
                onboard_opt_mode_ = ti;
                onboard_slider_ = (ti == 0) ? 0.65f : (ti == 2 ? 0.4808f : 0.2885f);
                onboard_burst_t_ = 0.0f;
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
            }
        }

        // Compute realistic payoff from slider ($34..$60)
        const double sim_p = 34.0 + static_cast<double>(onboard_slider_) * 26.0;
        double pnl = 0.0;
        std::string contract_lbl;
        std::string sub_lbl;
        std::string explain_lbl;
        if (onboard_opt_mode_ == 0) {
            const double cost = 220.0;
            const double val = std::round(std::max(0.0, sim_p - 48.0) * 100.0 + (sim_p < 48.0 ? 55.0 : 120.0));
            pnl = std::max(-cost, val - cost);
            contract_lbl = "RON · Buy $48 call · 1D";
            sub_lbl = std::to_string(static_cast<int>(std::round((pnl / cost) * 100.0))) + "% return on $220";
            explain_lbl = "A call gains value as RON rises. The most\nyou can lose is the $220 you paid.";
        } else if (onboard_opt_mode_ == 1) {
            const double cost = 240.0;
            const double intrinsic = std::max(0.0, 46.0 - sim_p) * 100.0;
            const double tv = (sim_p <= 46.0) ? 45.0 : std::max(0.0, 120.0 * std::exp(-(sim_p - 46.0) * 0.28));
            pnl = std::max(-cost, std::round(intrinsic + tv) - cost);
            contract_lbl = "RON · Buy $46 put · 1D";
            sub_lbl = std::to_string(static_cast<int>(std::round((pnl / cost) * 100.0))) + "% return on $240";
            explain_lbl = "A put gains value as RON falls. The most\nyou can lose is the $240 you paid.";
        } else {
            const double prem = 310.0;
            pnl = (sim_p >= 44.0) ? prem : std::max(-900.0, prem - (44.0 - sim_p) * 100.0);
            contract_lbl = "RON · Sell $44 put · 1D";
            sub_lbl = "7% on $4,400 set aside";
            explain_lbl = "If RON stays above $44, keep the $310.\nBelow $44 at expiry, you buy 100 shares.";
        }
        onboard_pnl_disp_ = ui::anim::damp_d(onboard_pnl_disp_, pnl, 18.0, last_dt_);

        // Dynamically centered contract label row
        float ct_tw = 0.0f, ct_th = 0.0f;
        ui.measure_text(contract_lbl, 13.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ct_tw, ct_th);
        const float ct_start = 196.0f - (20.0f + 7.0f + ct_tw) * 0.5f;
        draw_logo_badge(ui, "RON", "#FF944E", ct_start, 224.0f, 20.0f, 5.0f);
        ui.text_in_box(ct_start + 27.0f, 222.0f, ct_tw + 8.0f, 24.0f, contract_lbl, 13.5f,
                       VISE_TEXT_WEIGHT_SEMIBOLD, ui::kMist, VISE_TEXT_ALIGN_LEFT);

        // Hero P&L with animated radial mint burst ticks
        const ui::Color pcol = (onboard_pnl_disp_ >= -0.01) ? ui::kMint : ui::kCoral;
        ui.text_in_box(40.0f, 250.0f, 312.0f, 54.0f, ui::fmt_money(onboard_pnl_disp_, true), 42.0f,
                       VISE_TEXT_WEIGHT_BOLD, pcol, VISE_TEXT_ALIGN_CENTER);

        if (onboard_pnl_disp_ > 20.0) {
            const float bp = ui::anim::apple_snappy(onboard_burst_t_);
            const float ba = 0.25f + 0.75f * bp;
            for (int side = -1; side <= 1; side += 2) {
                const float bx = 196.0f + static_cast<float>(side) * 114.0f;
                const float by = 277.0f;
                const float s = static_cast<float>(side);
                const float ex = 6.0f * bp;
                ui.line(bx + s * 2.0f, by - 9.0f, bx + s * (12.0f + ex), by - 14.0f - ex * 0.4f, ui::kMint.with_alpha(ba), 2.3f);
                ui.line(bx + s * 4.0f, by,        bx + s * (16.0f + ex), by,                    ui::kMint.with_alpha(ba), 2.3f);
                ui.line(bx + s * 2.0f, by + 9.0f, bx + s * (12.0f + ex), by + 14.0f + ex * 0.4f, ui::kMint.with_alpha(ba), 2.3f);
            }
        }

        ui.text_in_box(20.0f, 308.0f, 352.0f, 20.0f, sub_lbl, 13.5f,
                       VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_CENTER);

        // Interactive Price Slider
        const float sl_x = 20.0f;
        const float sl_w = 352.0f;
        const float sl_y = 376.0f;
        ui.text_in_box(sl_x, 346.0f, 64.0f, 20.0f, "$34", 12.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(106.0f, 344.0f, 180.0f, 22.0f, "RON at " + ui::fmt_money(sim_p, false),
                       14.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
        ui.text_in_box(sl_x + sl_w - 64.0f, 346.0f, 64.0f, 20.0f, "$60", 12.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_RIGHT);

        ui.rect(sl_x, sl_y, sl_w, 6.5f, ui::rgb_hex(0x282B31), 3.25f);
        const float kx = sl_x + onboard_slider_ * sl_w;
        ui.rect(sl_x, sl_y, std::max(4.0f, kx - sl_x), 6.5f, ui::kMint, 3.25f);
        const bool sl_hov = ui.hovered(sl_x - 10.0f, sl_y - 16.0f, sl_w + 20.0f, 38.0f);
        if (sl_hov && (ui.input.mouse_pressed || ui.input.mouse_down)) {
            onboard_slider_ = std::clamp((ui.local_mx() - sl_x) / sl_w, 0.0f, 1.0f);
            onboard_slider_scale_ = 1.25f;
        }
        const float tr = 10.5f * onboard_slider_scale_;
        ui.circle(kx, sl_y + 3.25f, tr + 3.5f, ui::kMint.with_alpha(sl_hov ? 0.28f : 0.0f));
        ui.circle(kx, sl_y + 3.25f, tr, ui::kWhite);
        ui.circle(kx, sl_y + 3.25f, tr * 0.56f, ui::kMint);

        const size_t nl = explain_lbl.find('\n');
        const std::string exp1 = (nl == std::string::npos) ? explain_lbl : explain_lbl.substr(0, nl);
        const std::string exp2 = (nl == std::string::npos) ? "" : explain_lbl.substr(nl + 1);
        ui.text_in_box(20.0f, 412.0f, 352.0f, 19.0f, exp1, 13.5f,
                       VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_CENTER);
        if (!exp2.empty()) {
            ui.text_in_box(20.0f, 431.0f, 352.0f, 19.0f, exp2, 13.5f,
                           VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_CENTER);
        }
        ui.rect(20.0f, 468.0f, 352.0f, 1.0f, ui::kLine, 0.0f);

        // Fleeca Van Pop Quiz
        draw_logo_badge(ui, "FLC", "#45EBB0", 172.0f, 490.0f, 48.0f, 24.0f);
        ui.text_in_box(20.0f, 548.0f, 352.0f, 24.0f, "A Fleeca van just got hit.", 16.0f,
                       VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
        ui.text_in_box(20.0f, 571.0f, 352.0f, 24.0f, "Which trade pays if $FLC falls?", 16.0f,
                       VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);

        const bool put_ok = (onboard_quiz_ans_ == 1);
        const bool call_no = (onboard_quiz_ans_ == 0);
        const float btn_y = 610.0f;
        const float btn_w = 170.0f;
        const float btn_h = 48.0f;

        // Buy a put (dynamically centered icon + label inside button)
        ui.rect(20.0f, btn_y, btn_w, btn_h, put_ok ? ui::kPine : ui::rgb_hex(0x111316), 12.0f);
        ui.rect_outline(20.0f, btn_y, btn_w, btn_h, put_ok ? ui::kMint : ui::rgb_hex(0x2F333B), 12.0f, put_ok ? 1.6f : 1.2f);
        {
            float bw = 0.0f, bh = 0.0f;
            ui.measure_text("Buy a put", 14.5f, VISE_TEXT_WEIGHT_BOLD, bw, bh);
            const float bx0 = 20.0f + (btn_w - (20.0f + 8.0f + bw)) * 0.5f;
            draw_trend_down_icon(bx0 + 10.0f, btn_y + btn_h * 0.5f, put_ok ? ui::kMint : ui::kCoral);
            ui.text_in_box(bx0 + 28.0f, btn_y, bw + 6.0f, btn_h, "Buy a put", 14.5f,
                           VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        }
        if (ui.clicked(20.0f, btn_y, btn_w, btn_h)) {
            onboard_quiz_ans_ = 1;
            onboard_quiz_pop_t_ = 0.0f;
            spawn_confetti(105.0f, btn_y, 26, true);
            push_feedback_cue_locked(UiFeedbackCueKind::FillPayday, 0.72f);
        }

        // Buy a call (dynamically centered icon + label inside button)
        ui.rect(202.0f, btn_y, btn_w, btn_h, call_no ? ui::kRust : ui::rgb_hex(0x111316), 12.0f);
        ui.rect_outline(202.0f, btn_y, btn_w, btn_h, call_no ? ui::kCoral : ui::rgb_hex(0x2F333B), 12.0f, call_no ? 1.6f : 1.2f);
        {
            float bw = 0.0f, bh = 0.0f;
            ui.measure_text("Buy a call", 14.5f, VISE_TEXT_WEIGHT_BOLD, bw, bh);
            const float bx0 = 202.0f + (btn_w - (20.0f + 8.0f + bw)) * 0.5f;
            draw_trend_icon(bx0 + 10.0f, btn_y + btn_h * 0.5f, call_no ? ui::kCoral : ui::kMint);
            ui.text_in_box(bx0 + 28.0f, btn_y, bw + 6.0f, btn_h, "Buy a call", 14.5f,
                           VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        }
        if (ui.clicked(202.0f, btn_y, btn_w, btn_h)) {
            onboard_quiz_ans_ = 0;
            onboard_quiz_pop_t_ = 0.0f;
            reject_shake_t_ = 0.36f;
            push_feedback_cue_locked(UiFeedbackCueKind::OrderRejected, 0.55f);
        }

        if (onboard_quiz_ans_ >= 0) {
            const char* qfb = put_ok ? "You got it. A put pays on the way down."
                                     : "A call pays when it rises — try the put!";
            ui.text_in_box(20.0f, 668.0f, 352.0f, 22.0f, qfb, 13.0f,
                           VISE_TEXT_WEIGHT_SEMIBOLD, put_ok ? ui::kMint : ui::kCoral, VISE_TEXT_ALIGN_CENTER);
        }

        const bool cta_hov = ui.hovered(20.0f, 706.0f, 352.0f, 52.0f);
        ui.rect(20.0f, 706.0f, 352.0f, 52.0f, cta_hov ? ui::rgb_hex(0x5FF5C0) : ui::kMint, 14.0f);
        ui.text_in_box(20.0f, 706.0f, 352.0f, 52.0f, "Pick my hustle", 16.0f,
                       VISE_TEXT_WEIGHT_BOLD, ui::kNight, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(20.0f, 706.0f, 352.0f, 52.0f)) {
            go_step(3);
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
        }

        ui.ox = prev_ox;
        ui.alpha_mul = base_alpha;
        return;
    }

    // ==================== OB 04 / HEAT (5-STAR) & HUSTLE & WATCHLIST ====================
    if (onboard_step_ == 3) {
        static constexpr int kStarCounts[3] = {1, 3, 4};
        static constexpr const char* kHeatTitles[3] = {"Off the radar.", "Eyes on the tape.", "You've got a tail."};
        static constexpr const char* kHeatSubs[3] = {
            "Trade too big after a hit and the FIB\nstarts paying attention.",
            "Unusual timing draws chatter. Mix up\nyour targets to stay cool.",
            "Spreads are 1.5% wider. Give RON a break\nwhile the FIB loses interest.",
        };
        const int hp = onboard_heat_preset_;
        const bool is_hot = (hp == 2);
        const ui::Color star_col = is_hot ? ui::kCoral : ui::kAmber;
        const int lit_stars = kStarCounts[hp];

        // 5-Star GTA-style Heat Row with sequential Apple pop-in
        for (int si = 0; si < 5; ++si) {
            const float st_cx = 100.0f + static_cast<float>(si) * 48.0f;
            const float st_cy = 136.0f;
            const bool lit = (si < lit_stars);
            const float local_t = std::clamp((onboard_heat_stars_t_ - si * 0.08f) / 0.38f, 0.0f, 1.0f);
            const float pop = lit ? (0.65f + 0.35f * ui::anim::ease_out_back(local_t)) : 1.0f;
            ui.star5(st_cx, st_cy, 20.0f * pop, 9.5f * pop, lit,
                     lit ? star_col : ui::rgb_hex(0x16181C),
                     ui::rgb_hex(0x3B3E46), 1.5f);
        }

        static constexpr const char* kHeatSub1[3] = {
            "Trade too big after a hit and the FIB",
            "Unusual timing draws chatter. Mix up",
            "Spreads are 1.5% wider. Give RON a break",
        };
        static constexpr const char* kHeatSub2[3] = {
            "starts paying attention.",
            "your targets to stay cool.",
            "while the FIB loses interest.",
        };
        ui.text_in_box(20.0f, 178.0f, 352.0f, 34.0f, kHeatTitles[hp], 28.0f,
                       VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
        ui.text_in_box(20.0f, 218.0f, 352.0f, 19.0f, kHeatSub1[hp], 13.5f,
                       VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_CENTER);
        ui.text_in_box(20.0f, 237.0f, 352.0f, 19.0f, kHeatSub2[hp], 13.5f,
                       VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_CENTER);

        // 3-Segment Heat Pill Bar with SwiftUI spring pill
        const float hbx = 20.0f;
        const float hby = 272.0f;
        const float hbw = 352.0f;
        const float hbh = 46.0f;
        ui.rect(hbx, hby, hbw, hbh, ui::rgb_hex(0x16181C), 12.0f);
        const float htw = (hbw - 8.0f) / 3.0f;
        const float hpx = hbx + 4.0f + onboard_heat_pill_x_ * htw;
        ui.rect(hpx, hby + 4.0f, htw, hbh - 8.0f, is_hot ? ui::kCoral : ui::kAmber, 9.0f);

        static constexpr const char* kHeatLbl[3] = {"Cool 18%", "Watch 54%", "Hot 82%"};
        for (int hi = 0; hi < 3; ++hi) {
            const float tx = hbx + 4.0f + static_cast<float>(hi) * htw;
            const bool act = (hp == hi);
            ui.text_in_box(tx, hby, htw, hbh, kHeatLbl[hi], 13.5f,
                           VISE_TEXT_WEIGHT_BOLD, act ? ui::kNight : ui::kMist, VISE_TEXT_ALIGN_CENTER);
            if (ui.clicked(tx, hby, htw, hbh)) {
                onboard_heat_preset_ = hi;
                onboard_heat_stars_t_ = 0.0f;
                if (hi == 2) {
                    fib_spike_flash_ = 0.85f;
                    push_feedback_cue_locked(UiFeedbackCueKind::FibSpike, 0.65f);
                } else {
                    push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
                }
            }
        }

        // Pick your hustle section
        ui.text_in_box(20.0f, 338.0f, 200.0f, 22.0f, "Pick your hustle", 16.0f,
                       VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(210.0f, 338.0f, 162.0f, 22.0f, "Sets your first play", 12.5f,
                       VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_RIGHT);

        struct HustleOpt {
            const char* id;
            const char* name;
            const char* desc;
        };
        static constexpr HustleOpt kHustles[3] = {
            {"chaos", "Chaos Trader", "Puts before the hit. Calls on the rebound."},
            {"wheel", "Wheel Farmer", "Sell puts, then calls on shares you own."},
            {"smart", "Smart Money",  "Follow the rival and keep a low profile."},
        };
        for (int hi = 0; hi < 3; ++hi) {
            const float hy = 372.0f + static_cast<float>(hi) * 64.0f;
            const bool sel = (onboard_hustle_ == kHustles[hi].id);
            const ui::Color ic = sel ? ui::kMint : ui::kWhite;
            if (hi == 0) draw_bolt_icon(36.0f, hy + 26.0f, ic);
            else if (hi == 1) draw_wheel_icon(36.0f, hy + 26.0f, ic);
            else draw_eye_icon(36.0f, hy + 26.0f, ic);

            ui.text_in_box(64.0f, hy + 6.0f, 254.0f, 21.0f, kHustles[hi].name, 15.0f,
                           VISE_TEXT_WEIGHT_BOLD, sel ? ui::kMint : ui::kWhite, VISE_TEXT_ALIGN_LEFT);
            ui.text_in_box(64.0f, hy + 28.0f, 272.0f, 18.0f, kHustles[hi].desc, 12.5f,
                           VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);

            const float rx = 358.0f;
            const float ry = hy + 26.0f;
            if (sel) {
                const float rp = 0.72f + 0.28f * ui::anim::ease_out_back(onboard_hustle_pop_t_);
                ui.circle(rx, ry, 11.0f * rp, ui::kMint);
                draw_check_mark(rx, ry, 10.5f * rp, ui::kNight, 2.2f);
            } else {
                ui.rect_outline(rx - 11.0f, ry - 11.0f, 22.0f, 22.0f, ui::rgb_hex(0x3E424A), 11.0f, 1.5f);
            }

            if (ui.clicked(20.0f, hy, 352.0f, 56.0f)) {
                onboard_hustle_ = kHustles[hi].id;
                onboard_hustle_pop_t_ = 0.0f;
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
            }
        }

        // Your watchlist interactive logo chips (sharper 42px badges + crisp labels)
        static constexpr const char* kWLSyms[6] = {"RON", "LTD", "FLC", "GRP", "BSH", "DAC"};
        int pinned_cnt = 0;
        for (bool p : onboard_watchlist_) if (p) ++pinned_cnt;
        ui.text_in_box(20.0f, 578.0f, 180.0f, 22.0f, "Your watchlist", 16.0f,
                       VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(220.0f, 578.0f, 152.0f, 22.0f, std::to_string(pinned_cnt) + " pinned", 12.5f,
                       VISE_TEXT_WEIGHT_SEMIBOLD, ui::kMint, VISE_TEXT_ALIGN_RIGHT);

        for (int wi = 0; wi < 6; ++wi) {
            const float cx = 47.0f + static_cast<float>(wi) * 59.6f;
            const float cy = 634.0f;
            const bool pin = onboard_watchlist_[wi];
            const float wp = 0.86f + 0.14f * ui::anim::ease_out_back(onboard_wl_pop_[wi]);
            const float lsz = 42.0f * wp;
            draw_logo_badge(ui, kWLSyms[wi], pin ? "#45EBB0" : "#3E424A", cx - lsz * 0.5f, cy - lsz * 0.5f, lsz, lsz * 0.5f);
            const float bx = cx + 15.0f;
            const float by = cy + 13.0f;
            ui.circle(bx, by, 8.0f, pin ? ui::kMint : ui::rgb_hex(0x2B2F36));
            ui.rect_outline(bx - 8.0f, by - 8.0f, 16.0f, 16.0f, ui::kNight, 8.0f, 1.4f);
            if (pin) {
                draw_check_mark(bx, by, 7.5f, ui::kNight, 1.9f);
            } else {
                ui.line(bx - 3.2f, by, bx + 3.2f, by, ui::kWhite, 1.6f);
                ui.line(bx, by - 3.2f, bx, by + 3.2f, ui::kWhite, 1.6f);
            }
            ui.text_in_box(cx - 26.0f, cy + 27.0f, 52.0f, 18.0f, std::string("$") + kWLSyms[wi],
                           12.0f, VISE_TEXT_WEIGHT_BOLD, pin ? ui::kWhite : ui::kMist, VISE_TEXT_ALIGN_CENTER);
            if (ui.clicked(cx - 26.0f, cy - 26.0f, 52.0f, 70.0f)) {
                onboard_watchlist_[wi] = !onboard_watchlist_[wi];
                onboard_wl_pop_[wi] = 0.0f;
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
            }
        }

        const bool cta_hov = ui.hovered(20.0f, 706.0f, 352.0f, 52.0f);
        ui.rect(20.0f, 706.0f, 352.0f, 52.0f, cta_hov ? ui::rgb_hex(0x5FF5C0) : ui::kMint, 14.0f);
        ui.text_in_box(20.0f, 706.0f, 352.0f, 52.0f, "Finish setup", 16.0f,
                       VISE_TEXT_WEIGHT_BOLD, ui::kNight, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(20.0f, 706.0f, 352.0f, 52.0f)) {
            go_step(4);
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.45f);
        }

        ui.ox = prev_ox;
        ui.alpha_mul = base_alpha;
        return;
    }

    // ==================== OB 05 / BUCKME LINKED & FLIP-TO-REVEAL TICKET ====================
    const float float_y = std::sin(anim_time_sec_ * 2.4f) * 2.5f;

    // Paired Hero Badges centered exactly around x=196.0f
    const float badge_cy = 136.0f + float_y;
    const float hw_bx = 148.0f;
    ui.rect(hw_bx, badge_cy - 28.0f, 56.0f, 56.0f, ui::kMint, 15.0f);
    ui.line(hw_bx + 10.0f, badge_cy - 8.0f, hw_bx + 15.0f, badge_cy + 10.0f, ui::kNight, 4.2f);
    ui.line(hw_bx + 15.0f, badge_cy + 10.0f, hw_bx + 23.0f, badge_cy - 4.0f, ui::kNight, 4.2f);
    ui.line(hw_bx + 23.0f, badge_cy - 4.0f, hw_bx + 29.0f, badge_cy + 10.0f, ui::kNight, 4.2f);
    ui.line(hw_bx + 29.0f, badge_cy + 10.0f, hw_bx + 40.0f, badge_cy - 10.0f, ui::kNight, 4.2f);
    ui.line(hw_bx + 32.0f, badge_cy - 10.0f, hw_bx + 40.0f, badge_cy - 10.0f, ui::kNight, 3.6f);
    ui.line(hw_bx + 40.0f, badge_cy - 10.0f, hw_bx + 40.0f, badge_cy - 2.0f, ui::kNight, 3.6f);
    // Small dark cutout halo around BuckMe circle
    ui.circle(216.0f, badge_cy, 30.0f, ui::kNight);
    draw_buckme_circle(216.0f, badge_cy, 54.0f);

    ui.text_in_box(20.0f, 180.0f, 352.0f, 36.0f, "BuckMe linked!", 28.0f,
                   VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);

    // Cheeky BuckMe debit row
    draw_buckme_circle(36.0f, 248.0f, 30.0f);
    ui.text_in_box(60.0f, 236.0f, 170.0f, 24.0f, "BuckMe Financial", 15.5f,
                   VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
    ui.text_in_box(228.0f, 236.0f, 144.0f, 24.0f, "-" + ui::fmt_money(snap.cash_available, false),
                   15.5f, VISE_TEXT_WEIGHT_BOLD, ui::kCoral, VISE_TEXT_ALIGN_RIGHT);

    // Interactive 3D Horizontal-Squash Flip Card (Apple ease-in-out curve!)
    const float flip_e = ui::anim::apple_ease_in_out(onboard_card_flip_t_);
    const float flip_cos = std::cos(flip_e * 3.14159265f);
    const float card_w = std::max(8.0f, 352.0f * std::abs(flip_cos));
    const float card_x = 196.0f - card_w * 0.5f;
    const bool show_back = (flip_e >= 0.5f);

    const std::string tip_sym = (onboard_hustle_ == "wheel") ? "FLC"
                                : (onboard_hustle_ == "smart") ? "LTD" : "RON";
    const char* tip_headline = (onboard_hustle_ == "wheel") ? "Income on FLC"
                               : (onboard_hustle_ == "smart") ? "Ride LTD rebound"
                                                              : "Bet against RON";
    const char* tip_strike = (onboard_hustle_ == "wheel") ? "$110 CSP"
                             : (onboard_hustle_ == "smart") ? "$64 call"
                                                            : "$46 put";
    const char* tip_cost = (onboard_hustle_ == "wheel") ? "$260.00"
                           : (onboard_hustle_ == "smart") ? "$340.00"
                                                          : "$480.00";

    if (!show_back) {
        const float ch = 96.0f;
        const float cy_top = 304.0f;
        ui.rect(card_x, cy_top, card_w, ch, ui::rgb_hex(0x0F1215), 16.0f);
        ui.dashed_round_rect(card_x, cy_top, card_w, ch, 16.0f, ui::kMint.with_alpha(0.45f), 6.0f, 5.0f, 1.3f);
        if (card_w > 130.0f) {
            ui.text_in_box(card_x + 12.0f, cy_top + 22.0f, card_w - 24.0f, 24.0f,
                           "Tap to reveal your first play", 15.0f,
                           VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
            ui.text_in_box(card_x + 12.0f, cy_top + 48.0f, card_w - 24.0f, 20.0f,
                           "A tailored Leonida insider setup.", 12.0f,
                           VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_CENTER);
        }
    } else {
        const float ch = 158.0f;
        const float cy_top = 292.0f;
        ui.rect(card_x, cy_top, card_w, ch, ui::rgb_hex(0x0B1E19), 18.0f);
        ui.rect_outline(card_x, cy_top, card_w, ch, ui::kMint.with_alpha(0.48f), 18.0f, 1.3f);

        // Ticket side notches + dashed perforation line
        const float perf_y = cy_top + 82.0f;
        ui.circle(card_x, perf_y, 7.0f, ui::kNight);
        ui.circle(card_x + card_w, perf_y, 7.0f, ui::kNight);
        if (card_w > 60.0f)
            ui.dashed_line(card_x + 14.0f, perf_y, card_x + card_w - 14.0f, perf_y, ui::kLine, 4.0f, 5.0f, 1.1f);

        if (card_w > 140.0f) {
            draw_logo_badge(ui, tip_sym, "#FF944E", card_x + 20.0f, cy_top + 22.0f, 34.0f, 9.0f);
            ui.text_in_box(card_x + 64.0f, cy_top + 22.0f, card_w - 124.0f, 34.0f,
                           tip_headline, 16.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
            if (onboard_hustle_ == "chaos")
                draw_trend_down_icon(card_x + card_w - 30.0f, cy_top + 39.0f, ui::kCoral);
            else
                draw_trend_icon(card_x + card_w - 30.0f, cy_top + 39.0f, ui::kMint);

            // 3 auto-aligned columns: Strike / Expiry / Total cost
            const float col_w = (card_w - 40.0f) / 3.0f;
            ui.text_in_box(card_x + 20.0f, perf_y + 16.0f, col_w, 16.0f, "Strike", 11.0f,
                           VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
            ui.text_in_box(card_x + 20.0f, perf_y + 34.0f, col_w, 22.0f, tip_strike, 14.0f,
                           VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);

            ui.text_in_box(card_x + 20.0f + col_w, perf_y + 16.0f, col_w, 16.0f, "Expiry", 11.0f,
                           VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_CENTER);
            ui.text_in_box(card_x + 20.0f + col_w, perf_y + 34.0f, col_w, 22.0f, "1 day", 14.0f,
                           VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);

            ui.text_in_box(card_x + 20.0f + col_w * 2.0f, perf_y + 16.0f, col_w, 16.0f, "Total cost", 11.0f,
                           VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_RIGHT);
            ui.text_in_box(card_x + 20.0f + col_w * 2.0f, perf_y + 34.0f, col_w, 22.0f, tip_cost, 14.0f,
                           VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_RIGHT);
        }
    }

    if (ui.clicked(20.0f, 290.0f, 352.0f, show_back ? 162.0f : 112.0f)) {
        onboard_card_flipped_ = !onboard_card_flipped_;
        if (onboard_card_flipped_) {
            spawn_confetti(196.0f, 350.0f, 28, true);
            push_feedback_cue_locked(UiFeedbackCueKind::FillSuccess, 0.65f);
        } else {
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
        }
    }

    // Bottom zone crossfade: Unrevealed "$25k joke" illustration <-> Revealed controls list
    const float rv = onboard_reveal_t_;
    const float saved_a5 = ui.alpha_mul;

    if (rv < 0.99f) {
        ui.alpha_mul = saved_a5 * (1.0f - rv);
        const float y_off = -rv * 12.0f;

        // Monitor / Terminal illustration
        const float mx = 104.0f;
        const float my = 438.0f + y_off;
        const float mw = 196.0f;
        const float mh = 126.0f;
        ui.rect(mx, my, mw, mh, ui::rgb_hex(0x13171B), 14.0f);
        ui.rect_outline(mx, my, mw, mh, ui::rgb_hex(0x3E434B), 14.0f, 1.4f);
        // Header bar inside monitor
        draw_brand_mark(ui, mx + 12.0f, my + 12.0f, 11.0f);
        ui.text_in_box(mx + 30.0f, my + 9.0f, 80.0f, 17.0f, "Hoodwink", 10.5f,
                       VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        for (int d = 0; d < 3; ++d)
            ui.circle(mx + mw - 18.0f - d * 9.0f, my + 17.0f, 2.2f, ui::rgb_hex(0x525760));
        ui.line(mx + 1.0f, my + 28.0f, mx + mw - 1.0f, my + 28.0f, ui::kLine, 1.0f);
        ui.text_in_box(mx + 24.0f, my + 38.0f, 140.0f, 14.0f, "Buying power", 10.0f,
                       VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(mx + 24.0f, my + 53.0f, 152.0f, 26.0f, ui::fmt_money(snap.cash_available, false),
                       19.0f, VISE_TEXT_WEIGHT_BOLD, ui::kMint, VISE_TEXT_ALIGN_LEFT);
        const std::vector<double> mpts = {10, 14, 12, 19, 17, 24, 21, 29, 27, 34};
        draw_area_chart(ui, mpts, 8.0, mx + 24.0f, my + 82.0f, mw - 38.0f, 34.0f, true, false, false, "", false, nullptr, nullptr, nullptr, 1);
        // Monitor stand
        ui.rect(mx + mw * 0.5f - 18.0f, my + mh, 36.0f, 14.0f, ui::rgb_hex(0x2B2F36), 2.0f);
        ui.rect(mx + mw * 0.5f - 44.0f, my + mh + 12.0f, 88.0f, 5.0f, ui::rgb_hex(0x3B3F47), 2.5f);

        // Foreground Phone illustration overlapping bottom-left of monitor
        const float px = 68.0f;
        const float py = 492.0f + y_off + float_y * 0.6f;
        ui.rect(px, py, 64.0f, 108.0f, ui::rgb_hex(0x0B0E11), 12.0f);
        ui.rect_outline(px, py, 64.0f, 108.0f, ui::rgb_hex(0x525760), 12.0f, 1.5f);
        ui.rect(px + 22.0f, py + 6.0f, 20.0f, 3.0f, ui::rgb_hex(0x34383F), 1.5f);
        draw_brand_mark(ui, px + 18.0f, py + 24.0f, 16.0f);
        const std::vector<double> ppts = {10, 13, 11, 16, 15, 22};
        draw_sparkline(ui, ppts, px + 10.0f, py + 48.0f, 44.0f, 22.0f, true, false);
        ui.rect(px + 10.0f, py + 78.0f, 44.0f, 12.0f, ui::kMint, 5.0f);

        // Playful radiating sparkle ticks on left & right
        const float tick_p = 0.85f + 0.15f * std::sin(anim_time_sec_ * 3.8f);
        ui.line(px - 10.0f, py + 4.0f, px - 18.0f * tick_p, py - 8.0f, ui::kMint, 1.6f);
        ui.line(px - 12.0f, py + 12.0f, px - 22.0f * tick_p, py + 10.0f, ui::kMint, 1.6f);
        ui.line(mx + mw + 6.0f, my + 12.0f, mx + mw + 16.0f * tick_p, my + 2.0f, ui::kMint, 1.6f);
        ui.line(mx + mw + 8.0f, my + 22.0f, mx + mw + 20.0f * tick_p, my + 18.0f, ui::kMint, 1.6f);

        // Joke punchline + dynamically centered compact keycaps
        ui.text_in_box(20.0f, 614.0f + y_off, 352.0f, 26.0f, "Relax. It's still yours.", 19.5f,
                       VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);

        float ph_tw = 0.0f, tm_tw = 0.0f, dummy_h = 0.0f;
        ui.measure_text("Phone", 13.0f, VISE_TEXT_WEIGHT_REGULAR, ph_tw, dummy_h);
        ui.measure_text("Terminal", 13.0f, VISE_TEXT_WEIGHT_REGULAR, tm_tw, dummy_h);
        const float kc_total = 36.0f + 7.0f + ph_tw + 18.0f + 64.0f + 7.0f + tm_tw;
        const float kc_x0 = 196.0f - kc_total * 0.5f;
        ui.keycap(kc_x0, 650.0f + y_off, 36.0f, 26.0f, "F6", 12.0f);
        ui.text_in_box(kc_x0 + 43.0f, 650.0f + y_off, ph_tw + 6.0f, 26.0f, "Phone", 13.0f,
                       VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
        const float kc_x1 = kc_x0 + 43.0f + ph_tw + 18.0f;
        ui.keycap(kc_x1, 650.0f + y_off, 64.0f, 26.0f, "F7 / Y", 12.0f);
        ui.text_in_box(kc_x1 + 71.0f, 650.0f + y_off, tm_tw + 6.0f, 26.0f, "Terminal", 13.0f,
                       VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
    }

    if (rv > 0.01f) {
        ui.alpha_mul = saved_a5 * rv;
        const float y_off = (1.0f - rv) * 14.0f;
        struct CtrlRow {
            const char* key;
            const char* title;
            const char* desc;
        };
        static constexpr CtrlRow kCtrls[3] = {
            {"F6",  "Pocket App",  "Place a quick order from your phone."},
            {"F7",  "Terminal",    "Browse full option chains. Y / Triangle"},
            {"HUD", "Live alerts", "Catch price moves while driving."},
        };
        for (int ci = 0; ci < 3; ++ci) {
            const float cy_r = 478.0f + static_cast<float>(ci) * 60.0f + y_off;
            ui.keycap(24.0f, cy_r + 6.0f, 50.0f, 30.0f, kCtrls[ci].key, 12.0f);
            ui.text_in_box(90.0f, cy_r, 278.0f, 21.0f, kCtrls[ci].title, 15.0f,
                           VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
            ui.text_in_box(90.0f, cy_r + 21.0f, 282.0f, 19.0f, kCtrls[ci].desc, 12.5f,
                           VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
        }
    }
    ui.alpha_mul = saved_a5;

    // Primary launch CTA
    const bool cta_hov = ui.hovered(20.0f, 706.0f, 352.0f, 52.0f);
    ui.rect(20.0f, 706.0f, 352.0f, 52.0f, cta_hov ? ui::rgb_hex(0x5FF5C0) : ui::kMint, 14.0f);
    ui.text_in_box(20.0f, 706.0f, 352.0f, 52.0f, "Launch Hoodwink", 16.0f,
                   VISE_TEXT_WEIGHT_BOLD, ui::kNight, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(20.0f, 706.0f, 352.0f, 52.0f)) {
        // Persist Onboarding Step 4 watchlist pins before completing onboarding!
        static constexpr const char* kObWlSyms[6] = {"RON", "LTD", "FLC", "GRP", "BSH", "DAC"};
        for (size_t wi = 0; wi < 6; ++wi) {
            const auto* wt = find_ticker(snap, kObWlSyms[wi]);
            const bool currently_pinned = (wt && wt->symbol == kObWlSyms[wi] && wt->watchlisted);
            if (onboard_watchlist_[wi] != currently_pinned) {
                engine.enqueue_command(CmdToggleWatchlist{kObWlSyms[wi]});
            }
        }
        engine.enqueue_command(CmdCompleteOnboarding{onboard_hustle_, tip_sym});
        spawn_confetti(196.0f, 260.0f, 38, true);
        push_feedback_cue_locked(UiFeedbackCueKind::FillPayday, 0.85f);
        toast_text_ = "Welcome to Hoodwink! Starter play: $" + tip_sym;
        toast_is_error_ = false;
        toast_total_sec_ = 3.2f;
        toast_remaining_sec_ = 3.2f;
        transition_phone_screen_locked(PhoneScreen::Home, 1);
    }

    ui.ox = prev_ox;
    ui.alpha_mul = base_alpha;
}

// ============================================================================
// Order Submission Helpers (Async Order State Machine + Safe Queue to Engine)
// ============================================================================
void HoodwinkOverlay::execute_and_record(HoodwinkEngine& engine, UiCommand cmd, OrderReceipt receipt)
{
    const uint64_t cid = next_client_order_id_++;
    std::visit([cid](auto& c) {
        using T = std::decay_t<decltype(c)>;
        if constexpr (std::is_same_v<T, CmdBuyShares> ||
                      std::is_same_v<T, CmdSellShares> ||
                      std::is_same_v<T, CmdBuyOption> ||
                      std::is_same_v<T, CmdSellCoveredCall> ||
                      std::is_same_v<T, CmdSellCashSecuredPut> ||
                      std::is_same_v<T, CmdCloseOption>) {
            c.client_order_id = cid;
        }
    }, cmd);

    engine.enqueue_command(std::move(cmd));

    pending_client_order_id_ = cid;
    order_submitting_ = true;
    order_submit_elapsed_ = 0.0f;
    receipt_anim_t_ = 0.0f;
    reject_shake_t_ = 0.0f;

    last_receipt_ = std::move(receipt);
    last_receipt_.is_error = false;

    toast_text_ = "Submitting " + last_receipt_.instrument + "...";
    toast_is_error_ = false;
    toast_total_sec_ = 3.2f;
    toast_remaining_sec_ = 3.2f;

    push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.45f);

    if (mode_ == OverlayMode::Phone) {
        transition_phone_screen_locked(PhoneScreen::OrderFilled, 1);
    }
}

void HoodwinkOverlay::submit_share_order(HoodwinkEngine& engine, const UiSnapshot& snap,
                                         const UiTickerView& ticker)
{
    int32_t qty = share_quantity_;
    if (mode_ == OverlayMode::Phone && !shares_sell_mode_ && shares_limit_mode_) {
        const double limit = share_limit_price(ticker.price);
        toast_total_sec_ = toast_remaining_sec_ = 2.8f;
        if (snap.cash_available + 1e-6 < limit * qty || snap.pending_orders.size() >= 32) {
            toast_text_ = snap.pending_orders.size() >= 32 ? "Maximum resting orders reached" : "Insufficient BuckMe cash";
            toast_is_error_ = true;
            push_feedback_cue_locked(UiFeedbackCueKind::OrderRejected, 0.4f);
            return;
        }
        engine.enqueue_command(CmdPlacePendingOrder{PendingOrderKind::ShareLimitBuy, ticker.symbol, 0, qty, limit, 0});
        toast_text_ = "Limit buy queued: " + std::to_string(qty) + "x $" + ticker.symbol + " @ " + ui::fmt_money(limit, false);
        toast_is_error_ = false;
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.45f);
        transition_phone_screen_locked(PhoneScreen::Portfolio, 1);
        return;
    }
    if (shares_sell_mode_) {
        int32_t held = 0;
        for (const auto& sp : snap.share_positions)
            if (sp.symbol == ticker.symbol)
                held = sp.unlocked_quantity;
        qty = std::min(qty, held);
        if (qty <= 0) return;
    }
    const double total = ticker.price * static_cast<double>(qty);
    OrderReceipt rc;
    rc.symbol = ticker.symbol;
    rc.company_name = ticker.name;
    rc.title = shares_sell_mode_ ? "Sale complete" : "Purchase complete";
    rc.instrument = ticker.symbol + " shares";
    rc.quantity = std::to_string(qty) + (qty == 1 ? " share" : " shares");
    rc.fill_price = ui::fmt_money(ticker.price, false);
    rc.total_label = shares_sell_mode_ ? "Proceeds" : "Paid";
    rc.total_value = ui::fmt_money(total, false);
    rc.footer_note = "Settled via BuckMe. " + std::to_string(qty) + " " + ticker.symbol +
                     (shares_sell_mode_ ? " shares sold from your portfolio." : " shares are now in your portfolio.");

    if (shares_sell_mode_) {
        execute_and_record(engine, CmdSellShares{ticker.symbol, qty}, std::move(rc));
    } else {
        execute_and_record(engine, CmdBuyShares{ticker.symbol, qty}, std::move(rc));
    }
}

void HoodwinkOverlay::submit_option_order(HoodwinkEngine& engine, const UiSnapshot& snap,
                                          const UiTickerView& ticker, const UiOptionChainView& chain)
{
    if (chain.strikes.empty()) return;
    selected_strike_idx_ = resolve_strike_index(chain);
    const auto& q = chain.strikes[static_cast<size_t>(selected_strike_idx_)];
    selected_strike_price_ = q.strike;
    const bool is_writing = (option_strategy_ == OptionStrategy::SellCoveredCall ||
                             option_strategy_ == OptionStrategy::SellCashSecuredPut);
    const double per_share = is_writing ? q.bid_per_share : q.ask_per_share;
    const double total = (is_writing ? q.contract_bid : q.contract_ask) * static_cast<double>(order_contracts_);
    double exp_h = chain.expiry_hours;
    if (!snap.expiry_hours.empty()) {
        expiry_idx_ = std::clamp(expiry_idx_, 0, static_cast<int32_t>(snap.expiry_hours.size()) - 1);
        exp_h = snap.expiry_hours[static_cast<size_t>(expiry_idx_)];
    }

    OrderReceipt rc;
    rc.symbol = ticker.symbol;
    rc.company_name = ticker.name;
    rc.title = is_writing ? "Option written" : "Purchase complete";
    rc.quantity = std::to_string(order_contracts_) + (order_contracts_ == 1 ? " contract" : " contracts");
    rc.fill_price = ui::fmt_money(per_share, false);
    rc.total_label = is_writing ? "Credit received" : "Paid";
    rc.total_value = ui::fmt_money(total, is_writing);

    if (option_strategy_ == OptionStrategy::BuyCall) {
        rc.instrument = ticker.symbol + " " + ui::fmt_strike(q.strike) + " call";
        rc.footer_note = "Settled via BuckMe. " + rc.quantity + " open for " + ui::fmt_expiry(exp_h) + ".";
        execute_and_record(engine, CmdBuyOption{ticker.symbol, OptionKind::Call, q.strike, exp_h, order_contracts_}, std::move(rc));
    } else if (option_strategy_ == OptionStrategy::BuyPut) {
        rc.instrument = ticker.symbol + " " + ui::fmt_strike(q.strike) + " put";
        rc.footer_note = "Settled via BuckMe. " + rc.quantity + " open for " + ui::fmt_expiry(exp_h) + ".";
        execute_and_record(engine, CmdBuyOption{ticker.symbol, OptionKind::Put, q.strike, exp_h, order_contracts_}, std::move(rc));
    } else if (option_strategy_ == OptionStrategy::SellCoveredCall) {
        rc.instrument = ticker.symbol + " " + ui::fmt_strike(q.strike) + " CC";
        rc.footer_note = "Premium credited to BuckMe. Shares reserved as covered collateral.";
        execute_and_record(engine, CmdSellCoveredCall{ticker.symbol, q.strike, exp_h, order_contracts_}, std::move(rc));
    } else {
        rc.instrument = ticker.symbol + " " + ui::fmt_strike(q.strike) + " CSP";
        rc.footer_note = "Premium credited to BuckMe. Cash collateral reserved until expiry.";
        execute_and_record(engine, CmdSellCashSecuredPut{ticker.symbol, q.strike, exp_h, order_contracts_}, std::move(rc));
    }
}

} // namespace hoodwink
