#pragma once

#include "hoodwink/engine.hpp"
#include "hoodwink/event_thumbnails.hpp"
#include "hoodwink/logo_atlas.hpp"
#include "hoodwink/ui_bridge.hpp"

#include <vise.h>

#include <array>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace hoodwink {

enum class OverlayMode : uint8_t {
    Hidden = 0,     // Shows compact Live Activity HUD cards when alerts/positions are active
    Phone = 1,      // 392x810 Hoodwink V2 Phone (After — Tells pass)
    ExpandedF7 = 2, // 1192x748 Hoodwink V2 Expanded F7 Terminal
};

enum class PhoneScreen : uint8_t {
    Home = 0,
    Markets = 1,
    TickerDetail = 2,
    SharesTicket = 3,
    OrderFilled = 4,
    OptionsChain = 5,
    ReviewOption = 6,
    Feed = 7,
    Onboarding = 8,
    PositionDetail = 9,
    Portfolio = 10,
};

enum class F7CenterTab : uint8_t {
    ChartIntel = 0,
    OptionsChain = 1,
    Targets = 2,
};

enum class OptionStrategy : uint8_t {
    BuyCall = 0,
    BuyPut = 1,
    SellCoveredCall = 2,
    SellCashSecuredPut = 3,
};

// Unified navigation actions from Keyboard, SDL3 DualSense/Xbox, XInput, or GTA VI PAD:: bridge.
enum class UiNavAction : uint8_t {
    None = 0,
    Up = 1,
    Down = 2,
    Left = 3,
    Right = 4,
    Accept = 5,      // Enter / A / Cross
    Back = 6,        // Esc / Backspace / B / Circle
    Alt = 7,         // Space / X / Square (Company preview / cycle expiry / buy shares)
    Extra = 8,       // Y / Triangle (Toggle Phone <-> Expanded F7)
    TabLeft = 9,     // Q / LB / L1
    TabRight = 10,   // E / RB / R1 / Tab
    PageUp = 11,     // PageUp
    PageDown = 12,   // PageDown
    TogglePhone = 13,// F6 / LB+RB+D-Pad Up
    ToggleF7 = 14,   // F7
};

// Optional screen-pixel rect reported by the native GTA VI phone home grid bridge.
struct PhoneDockRect {
    bool active = false;
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
};

struct OverlayInputState {
    float mouse_x = -10000.0f;
    float mouse_y = -10000.0f;
    bool mouse_down = false;
    bool mouse_pressed = false;
    bool mouse_released = false;
    float wheel_delta = 0.0f;
};

struct OrderReceipt {
    std::string symbol;
    std::string company_name;
    std::string title;       // "Purchase complete", "Option written", "Sale complete"
    std::string instrument;  // "RON shares", "RON $46 put", "RON $50 CC"
    std::string quantity;    // "25 shares", "3 contracts"
    std::string fill_price;  // "$48.20", "$0.43"
    std::string total_label; // "Paid", "Credit received", "Proceeds"
    std::string total_value; // "$1,205.00"
    std::string footer_note; // "Settled via BuckMe..."
    bool is_error = false;
};

enum class DeskSmsKind : uint8_t {
    PortfolioDigest = 0,
    MarketCheck = 1,
    TradeFill = 2,
    FibCompliance = 3,
};

struct DeskSmsMessage {
    DeskSmsKind kind = DeskSmsKind::PortfolioDigest;
    double equity_usd = 0.0;
    double pnl_usd = 0.0;
    int32_t open_count = 0;
    std::string lead_symbol;
    double lead_pnl_usd = 0.0;
    std::string top1_symbol;
    double top1_pct = 0.0;
    std::string top2_symbol;
    double top2_pct = 0.0;
    double cash_usd = 0.0;
    int32_t fib_heat_pct = 0;
    std::string fill_action;     // e.g. "Bought 5x"
    std::string fill_symbol;     // e.g. "RON"
    std::string fill_detail;     // e.g. "$45P (2D)"
    double fill_unit_price = 0.0;
    double fill_total_usd = 0.0;
    std::string compliance_symbol;
    std::string alt_symbol;
    float duration_sec = 5.5f;
};

// Pure C++20 immediate-mode overlay UI implementing the Hoodwink V2 "After — Tells pass"
// Phone flow, auto-fading Live Activity HUD cards, Expanded F7 Terminal, full DualSense/Xbox
// controller navigation, click-drag scrolling, and native GTA VI Phone app docking.
//
// Thread safety:
//   - render() runs on the VISE overlay render thread (NEVER calls game natives!).
//   - on_key() / on_nav_action() / open_from_native_phone() may run on window or tick threads.
//   - Reads immutable std::shared_ptr<const UiSnapshot> and enqueues UiCommand to HoodwinkEngine.
class HoodwinkOverlay {
public:
    HoodwinkOverlay() = default;
    ~HoodwinkOverlay() = default;

    // Loads normalized PNG brand logos from `<plugin_root>/assets/logos` (+ curated brand extras).
    size_t initialize(const std::filesystem::path& logos_dir);

    // Releases cached GPU canvas handles on shutdown.
    void shutdown(const vise_draw_api_v1* draw = nullptr);
    void request_gpu_release() noexcept;

    // Main per-frame HUD render callback (safe on VISE render thread).
    // If `override_input` is nullptr, polls Win32 mouse/keyboard/gamepad automatically.
    void render(const vise_draw_api_v1& draw,
                HoodwinkEngine& engine,
                const OverlayInputState* override_input = nullptr);

    // Renders the Phone UI edge-to-edge onto an offscreen 512x1024 Direct2D canvas
    // for live CopyTextureRegion compositing onto Lucia/Jason's held 3D phone glass.
    void render_3d_phone_frame(const vise_draw_api_v1& d2d_draw,
                               HoodwinkEngine& engine);

    // Reports whether the 3D phone frame needs an immediate 60Hz redraw (active animations,
    // new snapshot revision, or recent input) vs relaxed idle cadence.
    [[nodiscard]] bool needs_3d_phone_redraw(uint64_t snap_rev) const noexcept;

    void set_in_hand_3d_active(bool active) noexcept;
    [[nodiscard]] bool is_in_hand_3d_active() const noexcept;

    // Keyboard hook (F6 = open Phone / close any open overlay, F7 = open/close F7, Esc = Back/Close).
    void on_key(uint32_t vk_code, bool down, uint32_t modifiers);

    // Optional external mouse-wheel injection (e.g. WndProc/hook).
    void on_mouse_wheel(float delta);

    // Unified gamepad / keyboard navigation action entry point (also fed by GTA VI PAD:: bridge).
    void on_nav_action(UiNavAction action, bool from_gamepad = false);

    // Tells the overlay whether hoodwink_phone.luau is actively polling GTA PAD:: controls
    // so C++ avoids duplicate SDL3/XInput polling and respects native-phone launch settle timers.
    void notify_luau_heartbeat();

    // Native GTA VI smartphone integration (called when tapped on Lucia/Jason's phone home grid).
    void open_from_native_phone(const PhoneDockRect& rect);
    void close_if_from_native_phone();
    void update_native_phone_rect(const PhoneDockRect& rect);

    // Drains audio/haptic cues queued by UI interactions for playback on the GTA script thread.
    [[nodiscard]] std::vector<UiFeedbackCue> drain_feedback_cues();

    // Reports whether unread Breaking/FIB/Recovery feed items exist (for native phone icon dot).
    [[nodiscard]] bool has_unread_feed(const UiSnapshot& snap) const;
    [[nodiscard]] bool live_hud_enabled() const;
    [[nodiscard]] const EventThumbnailCatalog& event_thumbnails() const noexcept { return event_thumbs_; }
    [[nodiscard]] const LogoAtlas& logo_atlas() const noexcept { return logos_; }
    void open_onboarding();
    void show_toast(std::string text, bool is_error = false, float duration_sec = 3.2f);
    void push_desk_sms(DeskSmsMessage msg);
    [[nodiscard]] bool has_active_desk_sms() const;
    void set_test_lab_open(bool open);
    [[nodiscard]] bool test_lab_open() const;
    void set_debug_hotkeys_enabled(bool enabled) noexcept;
    void trigger_test_action(int32_t action_id, HoodwinkEngine& engine);

    // Programmatic state accessors/mutators (also used by tests & offline visual verification).
    void set_mode(OverlayMode mode);
    [[nodiscard]] OverlayMode mode() const;
    [[nodiscard]] bool is_open() const { return mode() != OverlayMode::Hidden; }

    void set_phone_screen(PhoneScreen screen);
    [[nodiscard]] PhoneScreen phone_screen() const;
    void set_portfolio_subtab(int32_t subtab); // 0 = Active, 1 = History
    [[nodiscard]] int32_t portfolio_subtab() const;
    [[nodiscard]] int32_t focus_index() const;

    void set_f7_tab(F7CenterTab tab);
    [[nodiscard]] F7CenterTab f7_tab() const;
    void set_phone_markets_places_mode(bool places_mode);
    [[nodiscard]] bool phone_markets_places_mode() const;
    void set_phone_targets_sheet_open(bool open);
    [[nodiscard]] bool phone_targets_sheet_open() const;
    void set_f7_targets_company_mode(bool company_mode);
    [[nodiscard]] bool f7_targets_company_mode() const;

    void select_symbol(std::string symbol);
    [[nodiscard]] std::string selected_symbol() const;

    void set_option_strategy(OptionStrategy strategy);
    void set_selected_strike_index(int32_t idx);
    void set_selected_strike_price(double strike);
    void set_order_contracts(int32_t count);
    [[nodiscard]] int32_t order_contracts() const;
    void set_share_quantity(int32_t qty);
    [[nodiscard]] int32_t share_quantity() const;
    void set_timeframe_index(int32_t idx); // 0=1H, 1=1D, 2=1W, 3=1M, 4=ALL
    void set_company_preview_symbol(std::string symbol); // empty hides F7 Company preview popover
    void set_live_hud_enabled(bool enabled);
    void set_force_scrub_ratio(float ratio_0_to_1); // < 0 disables forced scrub (normal hover)
    void set_receipt_for_preview(const OrderReceipt& receipt);
    void set_gamepad_mode_for_preview(bool enabled, int32_t focus_idx = 0);
    void set_onboarding_step_for_preview(int32_t step);
    void set_onboarding_state_for_preview(int32_t step,
                                          int32_t sim_phase = 0,
                                          int32_t opt_mode = 1,
                                          int32_t heat_preset = 0,
                                          bool flipped = false,
                                          int32_t quiz_ans = -1);

    [[nodiscard]] size_t loaded_logo_count() const noexcept { return logos_.image_count(); }
    [[nodiscard]] bool using_mosaic_logos() const noexcept { return logos_.using_mosaic_fallback(); }
    [[nodiscard]] int32_t markets_scroll() const;
    [[nodiscard]] int32_t f7_markets_scroll() const;
    [[nodiscard]] float last_breaking_alpha() const;
    [[nodiscard]] float last_render_scale() const;
    [[nodiscard]] bool last_receipt_is_error() const;
    [[nodiscard]] bool has_active_toast() const;

private:
    struct LayoutCtx;
    struct UiParticle {
        float x = 0.0f;
        float y = 0.0f;
        float vx = 0.0f;
        float vy = 0.0f;
        float size = 4.0f;
        float life = 0.0f;
        float max_life = 1.0f;
        uint32_t color_hex = 0x38E5A8u;
    };

    OverlayInputState poll_win32_input(const vise_draw_api_v1& draw);
    void poll_keyboard_hotkeys_locked(uint64_t now_ms);
    void poll_gamepad_locked(uint64_t now_ms);
    void handle_key_locked(uint32_t vk_code, uint64_t now_ms);
    void queue_nav_locked(UiNavAction action, bool from_gamepad, uint64_t now_ms);
    void process_nav_actions_locked(const UiSnapshot& snap, HoodwinkEngine& engine);
    void apply_nav_phone_locked(UiNavAction act, const UiSnapshot& snap, HoodwinkEngine& engine);
    void apply_nav_f7_locked(UiNavAction act, const UiSnapshot& snap, HoodwinkEngine& engine);

    // Touch-style drag-to-scroll & interactive quantity slider / hold-to-accelerate helpers
    void update_list_drag(LayoutCtx& ui, int32_t target_id, float x, float y, float w, float h,
                          float row_step_px, int32_t& scroll_var, int32_t max_scroll);
    int32_t hold_stepper_delta(LayoutCtx& ui, int32_t btn_id, float x, float y, float w, float h, int32_t max_val);
    bool draw_qty_slider(LayoutCtx& ui, int32_t slider_id, float x, float y, float w,
                         int32_t& val, int32_t min_val, int32_t max_val,
                         uint32_t accent_hex, bool focused = false);
    [[nodiscard]] int32_t compute_max_option_contracts(const UiSnapshot& snap,
                                                       const UiTickerView& ticker,
                                                       const OptionQuote& quote,
                                                       OptionStrategy strat) const;
    [[nodiscard]] int32_t compute_max_shares(const UiSnapshot& snap,
                                             const UiTickerView& ticker,
                                             bool sell_mode) const;
    [[nodiscard]] int32_t next_gamepad_qty_step(int32_t dir, int32_t max_val, uint64_t now_ms);
    bool draw_scroll_controls(LayoutCtx& ui, float btn_x, float btn_y, int32_t& scroll_var,
                              int32_t max_scroll, int32_t step = 3);
    void draw_scrollbar_interactive(LayoutCtx& ui, float track_x, float track_y, float track_h,
                                    int32_t visible_rows, int32_t total_rows,
                                    int32_t& scroll_var, int32_t max_scroll);

    // Screen renderers
    void render_live_hud(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine);
    void render_desk_sms_bubble(const vise_draw_api_v1& draw, const OverlayInputState& input,
                                float vw, float vh, bool is_live_mouse);
    void render_test_lab(const vise_draw_api_v1& draw, const OverlayInputState& input,
                         float vw, float vh, const UiSnapshot& snap, HoodwinkEngine& engine,
                         bool is_live_mouse);
    void execute_test_action_locked(int32_t action_id, const UiSnapshot* snap, HoodwinkEngine& engine);
    void render_phone(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine);
    void render_phone_home(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine);
    void render_phone_portfolio(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine);
    void render_phone_markets(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine);
    void render_phone_places_body(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine);
    void render_phone_ticker(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine);
    void render_phone_shares(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine);
    void render_phone_filled(LayoutCtx& ui, const UiSnapshot& snap);
    void render_phone_options(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine);
    void render_phone_review(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine);
    void render_phone_feed(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine);
    void render_phone_onboarding(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine);
    void render_phone_position_detail(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine);

    void render_f7(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine);
    void render_f7_markets_col(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine,
                               float x, float y, float w, float h);
    void render_f7_chart_col(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine,
                             float x, float y, float w, float h);
    void render_f7_options_col(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine,
                               float x, float y, float w, float h);
    void render_f7_feed_col(LayoutCtx& ui, const UiSnapshot& snap,
                            float x, float y, float w, float h);
    void render_f7_targets_workspace(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine,
                                     float x, float y, float w, float h);
    void render_f7_company_preview(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine,
                                   float modal_x, float modal_y, float modal_w, float modal_h);

    // Shared UI components
    void draw_logo_badge(LayoutCtx& ui, const std::string& symbol, const std::string& accent_hex,
                         float x, float y, float size, float rounding, float alpha = 1.0f);
    void draw_brand_mark(LayoutCtx& ui, float x, float y, float height, float alpha = 1.0f);
    [[nodiscard]] std::string wordmark_key_for_symbol(std::string_view symbol, bool dark_ink = false) const;
    float draw_wordmark(LayoutCtx& ui, std::string_view symbol,
                        float x, float y, float height, float max_width,
                        float alpha = 1.0f, bool dark_ink = false);
    float measure_desk_brand(LayoutCtx& ui, std::string_view symbol, float height) const;
    float draw_desk_brand(LayoutCtx& ui, std::string_view symbol, float x, float y, float line_h);
    void draw_inline_brand_headline(LayoutCtx& ui, float x, float y, float max_w,
                                    float line_h, int max_lines,
                                    const std::string& headline,
                                    const std::string& symbol,
                                    const std::string& company_name,
                                    float font_px, uint32_t rgb_hex_col = 0xF5F6F8u);
    void draw_sparkline(LayoutCtx& ui, const std::vector<double>& pts,
                        float x, float y, float w, float h, bool positive, bool flat = false);
    void draw_payoff_mini_chart(LayoutCtx& ui,
                                double spot,
                                double strike,
                                double breakeven,
                                double premium_per_ct,
                                int32_t contracts,
                                double multiplier,
                                OptionStrategy strat,
                                float x, float y, float w, float h) const;
    void draw_candlestick_chart(LayoutCtx& ui,
                                const std::vector<Candle>& candles,
                                float x, float y, float w, float h) const;
    [[nodiscard]] const UiOptionChainView& cached_option_chain_locked(HoodwinkEngine& engine,
                                                                      uint64_t snap_rev,
                                                                      const std::string& symbol,
                                                                      OptionKind kind,
                                                                      double expiry_hours,
                                                                      int32_t half_count);
    [[nodiscard]] bool has_unread_feed_locked(const UiSnapshot& snap) const noexcept;
    [[nodiscard]] bool is_ticker_scrutinized(const UiSnapshot& snap, std::string_view sym) const noexcept;
    void render_phone_settings_sheet(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine);
    void render_phone_fib_sheet(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine);
    void render_phone_targets_sheet(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine);
    void draw_area_chart(LayoutCtx& ui,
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
                         int32_t timeframe_idx = 1);
    void draw_fib_meter(LayoutCtx& ui, double fib_heat,
                        float x, float y, float w,
                        float bar_w, float bar_h, float gap, float label_size);
    void draw_phone_status_bar(LayoutCtx& ui, const UiSnapshot& snap);
    void draw_phone_tab_bar(LayoutCtx& ui, const UiSnapshot& snap);
    void draw_fib_atmosphere(LayoutCtx& ui, const UiSnapshot& snap,
                             float x, float y, float w, float h, float rounding);
    void draw_particles(LayoutCtx& ui);
    void spawn_confetti(float cx, float cy, int count = 26, bool payday = false);
    void push_feedback_cue_locked(UiFeedbackCueKind kind, float intensity = 0.5f);
    void step_animations_locked(const UiSnapshot& snap, float dt);
    void poll_order_receipts_locked(const UiSnapshot& snap);
    void transition_phone_screen_locked(PhoneScreen next, int dir = 1);
    int32_t resolve_strike_index(const UiOptionChainView& chain) const;
    void draw_toast_pill(LayoutCtx& ui, float cx, float bottom_y, float max_w);

    // Helpers
    const UiTickerView* find_ticker(const UiSnapshot& snap, std::string_view sym) const;
    std::vector<const UiTickerView*> filtered_markets(const UiSnapshot& snap) const;
    std::vector<const UiTickerView*> filtered_markets_ex(const UiSnapshot& snap,
                                                         const std::string& sec_filter,
                                                         int32_t sort_mode) const;
    [[nodiscard]] bool is_my_bet_symbol(const UiSnapshot& snap, std::string_view sym) const noexcept;
    std::vector<const UiPoiView*> pois_for_symbol(const UiSnapshot& snap, std::string_view sym) const;
    std::vector<const UiPoiView*> filtered_places(const UiSnapshot& snap, int32_t filter_idx) const;
    std::vector<const UiTickerView*> filtered_target_companies(const UiSnapshot& snap, int32_t filter_idx) const;
    void route_to_poi_locked(HoodwinkEngine& engine, const UiPoiView& poi);
    void open_f7_targets_for_symbol_locked(std::string_view sym);
    std::vector<const FeedPost*> filtered_feed(const UiSnapshot& snap, int32_t cat_filter) const;
    int32_t compute_home_visible_watchlist_count(const UiSnapshot& snap) const;
    void submit_option_order(HoodwinkEngine& engine, const UiSnapshot& snap,
                             const UiTickerView& ticker, const UiOptionChainView& chain);
    void submit_share_order(HoodwinkEngine& engine, const UiSnapshot& snap,
                            const UiTickerView& ticker);
    void execute_and_record(HoodwinkEngine& engine, UiCommand cmd, OrderReceipt receipt);
    [[nodiscard]] bool show_focus_ring() const noexcept { return gamepad_mode_ || keyboard_focus_visible_; }

    LogoAtlas logos_;
    EventThumbnailCatalog event_thumbs_;
    mutable std::mutex state_mutex_;

    OverlayMode mode_ = OverlayMode::Hidden;
    PhoneScreen phone_screen_ = PhoneScreen::Home;
    PhoneScreen phone_back_screen_ = PhoneScreen::Home;
    PhoneScreen options_back_screen_ = PhoneScreen::TickerDetail;
    F7CenterTab f7_tab_ = F7CenterTab::ChartIntel;

    std::string selected_symbol_ = "RON";
    std::string sector_filter_; // empty = all sectors
    std::string preview_symbol_; // non-empty shows F7 Company preview popover

    int32_t timeframe_idx_ = 1; // 0=1H, 1=1D, 2=1W, 3=1M, 4=ALL
    OptionStrategy option_strategy_ = OptionStrategy::BuyPut;
    int32_t expiry_idx_ = 1; // index into snap.expiry_hours (default 24h = 1D)
    int32_t selected_strike_idx_ = -1; // -1 = auto select near-OTM strike
    double selected_strike_price_ = 0.0; // locked dollar strike (prevents index drift across ticks!)
    double review_quoted_contract_ = 0.0;
    float quote_updated_flash_ = 0.0f;
    int32_t order_contracts_ = 3;

    bool shares_sell_mode_ = false;
    int32_t share_quantity_ = 25;
    bool show_greeks_ = false;
    bool f7_trade_shares_mode_ = false;
    uint64_t selected_position_id_ = 0;
    std::string selected_position_symbol_;
    bool selected_position_is_share_ = false;

    int32_t markets_scroll_ = 0;
    int32_t feed_scroll_ = 0;
    int32_t portfolio_scroll_ = 0;
    int32_t history_scroll_ = 0;
    int32_t portfolio_subtab_ = 0; // 0 = Active Positions, 1 = Past Transactions
    int32_t options_focus_zone_ = 2; // 0 = Header Ticker/Greeks, 1 = Strategy, 2 = Strikes
    int32_t f7_markets_scroll_ = 0;
    int32_t f7_feed_scroll_ = 0;
    int32_t f7_pos_scroll_ = 0;
    float markets_scroll_px_ = 0.0f;
    float feed_scroll_px_ = 0.0f;
    float portfolio_scroll_px_ = 0.0f;
    float history_scroll_px_ = 0.0f;
    float portfolio_tab_pill_x_ = 0.0f;
    bool portfolio_tab_pill_init_ = false;
    float f7_markets_scroll_px_ = 0.0f;
    float f7_feed_scroll_px_ = 0.0f;

    // Auto-fading Breaking Live HUD state (6.0s solid + 1.5s fade -> 7.5s auto-hide, smooth 60fps!)
    uint64_t breaking_seen_id_ = 0;
    double breaking_seen_real_sec_ = -1.0;
    double breaking_elapsed_sec_ = 0.0;
    double prev_snap_real_sec_ = -1.0;
    uint64_t dismissed_breaking_id_ = 0;
    float last_breaking_alpha_ = 0.0f;
    float live_pos_cur_y_ = 0.0f;
    bool live_pos_y_init_ = false;
    float breaking_slide_t_ = 1.0f;
    float breaking_shake_t_ = 0.0f;

    // Real-time 60-144fps animation engine state
    uint64_t last_render_ms_ = 0;
    float anim_time_sec_ = 0.0f;
    float last_dt_ = 0.016f;
    float overlay_open_t_ = 1.0f;
    float f7_popover_t_ = 0.0f;
    float screen_trans_t_ = 1.0f;
    int32_t screen_trans_dir_ = 1;
    float tf_pill_x_ = 0.0f;
    bool tf_pill_init_ = false;
    float strat_pill_x_ = 0.0f;
    bool strat_pill_init_ = false;
    float shares_pill_x_ = 0.0f;
    bool shares_pill_init_ = false;
    float f7_tab_pill_x_ = 0.0f;
    bool f7_tab_pill_init_ = false;
    float tab_ind_x_ = 0.0f;
    bool tab_ind_init_ = false;

    // Live market heartbeat: per-ticker tick flash & rolling hero numbers
    std::unordered_map<std::string, double> prev_ticker_prices_;
    std::unordered_map<std::string, float> ticker_flash_; // >0 mint uptick, <0 coral downtick
    double rolling_equity_ = 0.0;
    double rolling_pnl_ = 0.0;
    bool rolling_init_ = false;
    FibHeatTier last_fib_tier_seen_ = FibHeatTier::Clean;
    float fib_spike_flash_ = 0.0f;
    float bankrupt_stamp_t_ = 0.0f;
    bool was_bankrupt_ = false;
    std::vector<UiParticle> particles_;

    // Async Order State Machine (Idle -> Submitting -> Filled / Rejected)
    uint64_t next_client_order_id_ = 1;
    uint64_t pending_client_order_id_ = 0;
    uint64_t last_seen_receipt_seq_ = 0;
    bool order_submitting_ = false;
    float order_submit_elapsed_ = 0.0f;
    float receipt_anim_t_ = 1.0f;
    float reject_shake_t_ = 0.0f;

    // Interactive 5-Step Onboarding state (new OB 01..05 FigCraft design)
    int32_t onboard_step_ = 0; // 0..4
    int32_t onboard_step_dir_ = 1;
    float onboard_step_enter_t_ = 1.0f;
    float onboard_prog_fill_ = 0.0f;
    int32_t onboard_sim_phase_ = 0; // 0=calm, 1=hit, 2=rebound
    float onboard_sim_t_ = 1.0f;
    double onboard_ron_disp_ = 48.20;
    double onboard_ltd_disp_ = 62.50;
    int32_t onboard_opt_mode_ = 1; // 0=Buy call, 1=Buy put, 2=Wheel
    float onboard_opt_pill_x_ = 1.0f;
    float onboard_opt_pill_vel_ = 0.0f;
    double onboard_pnl_disp_ = 255.0;
    float onboard_burst_t_ = 1.0f;
    float onboard_slider_ = 0.2885f; // $41.50 default matching FigCraft OB 03
    float onboard_slider_scale_ = 1.0f;
    int32_t onboard_quiz_ans_ = -1; // -1=unanswered, 0=Call, 1=Put(correct)
    float onboard_quiz_pop_t_ = 1.0f;
    int32_t onboard_heat_preset_ = 0; // 0=Cool 18%, 1=Watch 54%, 2=Hot 82%
    float onboard_heat_pill_x_ = 0.0f;
    float onboard_heat_pill_vel_ = 0.0f;
    float onboard_heat_stars_t_ = 1.0f;
    std::string onboard_hustle_ = "chaos";
    float onboard_hustle_pop_t_ = 1.0f;
    std::array<bool, 6> onboard_watchlist_{true, false, true, false, true, true}; // RON,LTD,FLC,GRP,BSH,VIC
    std::array<float, 6> onboard_wl_pop_{1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
    bool onboard_card_flipped_ = false;
    float onboard_card_flip_t_ = 0.0f;
    float onboard_reveal_t_ = 0.0f;
    float onboard_marquee_x_ = 0.0f;
    bool onboard_auto_checked_ = false;

    // Unread feed & alert tracking
    uint64_t last_seen_feed_id_ = 0;
    bool feed_watermark_init_ = false;

    // Luau gamepad handoff & launch settle timer
    uint64_t luau_heartbeat_ms_ = 0;
    uint64_t open_settle_until_ms_ = 0;
    float pending_wheel_delta_ = 0.0f;
    bool gpu_release_requested_ = false;
    std::vector<UiFeedbackCue> feedback_cues_;

    // Native GTA VI phone docking, 3D glass state & responsive scaling
    PhoneDockRect phone_dock_rect_{};
    bool opened_from_native_phone_ = false;
    bool in_hand_3d_active_ = false;
    bool in_hand_3d_pass_ = false;
    float last_render_scale_ = 1.0f;

    // Focus & Gamepad / Controller navigation state
    bool gamepad_mode_ = false;
    bool keyboard_focus_visible_ = false;
    int32_t focus_idx_ = 0;
    int32_t f7_focus_pane_ = 0; // 0=Markets, 1=Center, 2=Feed
    std::vector<UiNavAction> pending_nav_actions_;
    std::array<uint64_t, 16> last_nav_ms_{};
    std::array<bool, 24> prev_polled_keys_{};
    std::array<bool, 24> polled_key_fired_{};
    std::array<bool, 12> prev_pad_down_{};
    std::array<uint64_t, 12> pad_next_repeat_ms_{};
    bool prev_pad_combo_ = false;
    uint64_t last_f6_ms_ = 0;
    uint64_t last_f7_ms_ = 0;
    uint64_t last_back_ms_ = 0;

    // Touch-style drag scrolling, interactive quantity sliders & hold-to-accelerate state
    bool mouse_drag_active_ = false;
    bool mouse_drag_moved_ = false;
    int32_t active_drag_target_ = 0; // 1=phone mkts, 2=phone feed, 3=f7 mkts, 4=f7 feed, 5/6=portfolio
    float drag_start_y_ = 0.0f;
    float drag_last_y_ = 0.0f;
    float drag_accum_y_ = 0.0f;

    int32_t active_slider_id_ = 0;
    float qty_slider_knob_scale_ = 1.0f;
    int32_t hold_btn_id_ = 0;
    float hold_btn_elapsed_ = 0.0f;
    float hold_btn_next_tick_ = 0.0f;
    int32_t qty_repeat_dir_ = 0;
    int32_t qty_repeat_streak_ = 0;
    uint64_t qty_repeat_last_ms_ = 0;
    std::array<uint64_t, 24> key_next_repeat_ms_{};

    bool live_hud_enabled_ = false;
    bool chart_candle_mode_ = false;
    bool phone_settings_open_ = false;
    bool phone_fib_sheet_open_ = false;
    bool phone_targets_sheet_open_ = false;
    int32_t settings_focus_idx_ = 0;
    int32_t fib_sheet_focus_idx_ = 0;
    int32_t targets_sheet_focus_idx_ = 0;
    int32_t targets_sheet_scroll_ = 0;
    float targets_sheet_scroll_px_ = 0.0f;
    bool phone_markets_places_mode_ = false;
    float markets_mode_pill_x_ = 0.0f;
    bool markets_mode_pill_init_ = false;
    int32_t phone_places_filter_idx_ = 0;
    int32_t phone_places_scroll_ = 0;
    float phone_places_scroll_px_ = 0.0f;
    bool f7_targets_company_mode_ = false;
    float f7_targets_mode_pill_x_ = 0.0f;
    bool f7_targets_mode_pill_init_ = false;
    int32_t f7_targets_filter_idx_ = 0;
    int32_t f7_targets_list_focus_idx_ = 0;
    int32_t f7_targets_list_scroll_ = 0;
    float f7_targets_list_scroll_px_ = 0.0f;
    int32_t f7_targets_site_focus_idx_ = 0;
    int32_t f7_targets_site_scroll_ = 0;
    float f7_targets_site_scroll_px_ = 0.0f;
    std::string active_routed_poi_id_;
    int32_t markets_sort_mode_ = 0;       // 0=Default, 1=Gainers, 2=Losers, 3=High IV, 4=Disrupted
    int32_t f7_markets_sort_mode_ = 0;
    std::string f7_sector_filter_;
    int32_t f7_feed_category_filter_ = 0;
    bool shares_limit_mode_ = false;      // false=Market, true=Limit Buy (-5% dip)
    int32_t feed_category_filter_ = 0;    // 0=All, 1=Breaking, 2=FIB, 3=Flow, 4=Recovery
    int32_t sector_chip_offset_ = 0;
    float force_scrub_ratio_ = -1.0f;

    // Render-thread option chain cache (eliminates per-frame engine_mutex_ contention & BSM recalc)
    UiOptionChainView cached_chain_{};
    uint64_t cached_chain_rev_ = 0;
    std::string cached_chain_sym_;
    OptionKind cached_chain_kind_ = OptionKind::Put;
    double cached_chain_exp_ = 0.0;
    int32_t cached_chain_half_ = 0;

    // 3D Phone dirty-gating & keyboard/Luau dedup timestamps
    uint64_t last_3d_snap_rev_ = 0;
    uint64_t last_ui_activity_ms_ = 0;
    uint64_t last_kb_nav_ms_ = 0;

    OrderReceipt last_receipt_{};
    std::string toast_text_;
    bool toast_is_error_ = false;
    float toast_remaining_sec_ = 0.0f;
    float toast_total_sec_ = 3.2f;
    bool prev_mouse_down_ = false;

    // GTA VI bottom-right Hoodwink Desk incoming text bubble queue (strictly serialized)
    std::deque<DeskSmsMessage> desk_sms_queue_;
    bool desk_sms_active_ = false;
    DeskSmsMessage desk_sms_current_{};
    float desk_sms_elapsed_sec_ = 0.0f;

    // QA / Test Lab floating menu (toggled via F8 or Settings -> Test Lab)
    bool test_lab_open_ = false;
    bool debug_hotkeys_enabled_ = false;
    int32_t test_lab_focus_idx_ = 0;
    uint64_t last_f8_ms_ = 0;
    std::string test_lab_status_;
};

} // namespace hoodwink
