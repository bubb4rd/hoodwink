#pragma once

#include "hoodwink/insider_engine.hpp"
#include "hoodwink/portfolio_engine.hpp"
#include "hoodwink/ui_bridge.hpp"
#include "hoodwink/world_events.hpp"

#include <vise.hpp>
#include <vise_builtins.hpp>
#include <vise_game.hpp>
#include <vise_story.hpp>

#include <cstdint>
#include <string>
#include <unordered_map>

namespace hoodwink {

// Live GTA VI 1.0.2.1 BuckMe bank adapter over VISE's verified cash/bank built-in natives:
//   - VISE::_GET_BANK_BALANCE(sync_hud)
//   - VISE::_BANK_DEBIT(amount)
//   - VISE::_BANK_CREDIT(amount)
//   - VISE::_BANK_ROOM()
//   - VISE::_ADD_CASH(pathset, delta)  [wallet read via pathset_wallet, delta=0; bank fallback]
class ViseBuckMeAdapter final : public IBankAdapter {
public:
    explicit ViseBuckMeAdapter(vise::Host host) noexcept : host_(host) {}

    void set_host(vise::Host host) noexcept { host_ = host; }
    void refresh_cached_balances(bool sync_hud = false) noexcept;

    [[nodiscard]] bool available() const noexcept override;
    [[nodiscard]] double get_balance() const noexcept override;
    bool debit(int64_t whole_dollars, std::string* error_out = nullptr) override;
    bool credit(int64_t whole_dollars, std::string* error_out = nullptr) override;
    int64_t credit_up_to(int64_t whole_dollars, std::string* error_out = nullptr) override;

    [[nodiscard]] int64_t wallet_balance() const noexcept { return cached_wallet_; }
    [[nodiscard]] bool wallet_valid() const noexcept { return wallet_valid_; }

private:
    int64_t read_bank_balance(bool* ok_out = nullptr, bool sync_hud = false) const noexcept;
    int64_t read_wallet_balance(bool* ok_out = nullptr) const noexcept;

    vise::Host host_{nullptr};
    mutable int64_t cached_bank_ = 0;
    mutable int64_t cached_wallet_ = 0;
    mutable bool bank_valid_ = false;
    mutable bool wallet_valid_ = false;
};

struct NativeSettingsDelta {
    bool in_hand_3d_changed = false;
    bool in_hand_3d_enabled = true;
    bool sms_digest_changed = false;
    int32_t sms_digest_minutes = 0;
    bool fib_wanted_changed = false;
    bool fib_wanted_enabled = false;
    bool fib_sms_changed = false;
    bool fib_sms_enabled = true;
    bool live_hud_changed = false;
    bool live_hud_enabled = false;
    bool phone_toasts_changed = false;
    bool phone_toasts_enabled = false;
    bool social_mirror_changed = false;
    bool social_mirror_enabled = false;
    bool phone_sound_changed = false;
    bool phone_sound_enabled = true;
};

// Reads GTA VI 1.0.2.1 world state safely on the script tick thread and fills WorldObservation.
class ViseWorldBridge {
public:
    explicit ViseWorldBridge(vise::Host host) noexcept : host_(host) {}

    void set_host(vise::Host host) noexcept { host_ = host; }

    // Samples current GTA VI world state into `out`. Safe when natives are unavailable (offline).
    bool sample(WorldObservation& out,
                const ViseBuckMeAdapter& bank,
                const EngineConfig& cfg,
                double real_seconds);

    // Optional FIB Raid escalation (only invoked if fib_heat_wanted_enabled is true in config).
    bool apply_fib_wanted_stars(int32_t min_stars) noexcept;

    // Tactile GTA VI world integrations (GPS waypoints, map blips, FIB SMS/calls/SWAT, haptics, settings).
    bool set_target_waypoint(const TargetWaypointRequest& req);
    void clear_target_blip() noexcept;
    void dispatch_fib_escalation(const FibEscalationEvent& ev, const EngineConfig& cfg);
    void tick_fib_call(double dt_seconds, bool overlay_open) noexcept;
    void end_active_fib_call(uint32_t reason = 2u, bool send_missed_sms = true) noexcept;
    [[nodiscard]] bool has_active_fib_call() const noexcept { return fib_call_active_; }
    [[nodiscard]] int32_t poll_fib_sms_reply() noexcept;
    void send_broker_sms_reply_ack(const std::string& body) noexcept;
    bool check_target_arrival(const Vec3& player_pos) noexcept;
    void play_ui_feedback_cue(const UiFeedbackCue& cue, bool play_sound = true) noexcept;
    void set_focused_blur(bool want, bool game_menu_open = false) noexcept;
    void set_phone_unread_dot(uint32_t app_id, bool has_unread) noexcept;
    [[nodiscard]] bool is_native_phone_open() const noexcept;
    void register_native_settings(const EngineConfig& cfg, bool live_hud_enabled) noexcept;
    void sync_native_settings(const EngineConfig& cfg, bool live_hud_enabled) noexcept;
    void unregister_native_settings() noexcept;
    [[nodiscard]] NativeSettingsDelta poll_native_settings() noexcept;
    [[nodiscard]] bool consume_save_reload_detected() noexcept;
    [[nodiscard]] bool consume_protagonist_swapped() noexcept;

private:
    vise::Host host_{nullptr};
    int32_t last_clock_hour_ = -1;
    int32_t last_clock_minute_ = -1;
    double accumulated_game_minutes_ = 9.0 * 60.0;
    bool clock_initialized_ = false;
    bool world_warmed_up_ = false;
    double first_ped_real_sec_ = -1.0;
    uint32_t last_save_write_count_ = 0;
    bool save_count_initialized_ = false;
    bool save_reload_detected_ = false;
    uint32_t last_protagonist_hash_ = 0;
    bool protagonist_swapped_ = false;
    Vec3 last_player_pos_{};
    bool has_last_pos_ = false;

    // Active target GPS blip handle (if created via MAP::BLIP_ADD_FOR_COORDS)
    uint64_t target_blip_lo_ = 0;
    uint64_t target_blip_hi_ = 0;
    bool has_target_blip_ = false;
    Vec3 active_target_pos_{};
    std::string active_target_label_;
    std::string active_target_symbol_;

    // Native GTA VI Pause Settings page state
    uint32_t settings_page_id_ = 0;
    uint32_t row_in_hand_3d_ = 0;
    uint32_t row_sms_digest_ = 0;
    uint32_t row_fib_wanted_ = 0;
    uint32_t row_fib_sms_ = 0;
    uint32_t row_live_hud_ = 0;
    uint32_t row_phone_toasts_ = 0;
    uint32_t row_social_mirror_ = 0;
    uint32_t row_phone_sound_ = 0;
    int32_t last_synced_in_hand_3d_ = -1;
    int32_t last_synced_sms_idx_ = -1;
    int32_t last_synced_live_hud_ = -1;
    int32_t last_synced_phone_toasts_ = -1;
    int32_t last_synced_fib_sms_ = -1;
    int32_t last_synced_fib_wanted_ = -1;
    int32_t last_synced_social_mirror_ = -1;
    int32_t last_synced_phone_sound_ = -1;
    bool settings_registered_ = false;
    bool blur_active_ = false;
    bool fib_sms_replies_armed_ = false;

    // Active FIB Financial Crimes incoming-call lifecycle state (answer / decline / auto-timeout)
    bool fib_call_active_ = false;
    bool fib_call_answered_ = false;
    bool fib_call_line2_shown_ = false;
    bool fib_call_sms_sent_ = false;
    double fib_call_elapsed_ = 0.0;
    double fib_call_talk_elapsed_ = 0.0;
    std::string fib_call_symbol_;
    int32_t fib_call_heat_pct_ = 70;
    bool prev_key_up_ = false;
    bool prev_key_enter_ = false;
    bool prev_key_down_ = false;
    bool prev_key_back_ = false;
};

// Non-save-mutating GTA VI 1.0.2.1 native Phone HUD notification & optional VISE Social bridge.
// Runs strictly on the script tick thread via:
//   - VISE::_PHONE_NOTIFY (timed form: non-persistent banner, never touches story saves)
//   - VISE::_PHONE_PLAY_SOUND (Phone_SoundSet_Default::notification cue)
//   - VISE::_SHOW_HINT fallback if phone_comms is absent
//   - VISE::_SOCIAL_REGISTER_PROFILE / VISE::_SOCIAL_ADD_POST (optional, non-persistent)
//
// Safety invariants:
//   1) Strictly serializes native phone banners so at most ONE Hoodwink banner is ever live
//      in GTA VI's PhoneNotifications.List (0x82EA56E5) at a time (next dispatch waits for
//      full banner duration + expiry/slide-out margin, even for urgent Breaking/FibWatch).
//   2) Deduplicates repeated/identical banners (exact title+body, per category+symbol cooldown,
//      and cross-ticker shared-body suppression for multi-ticker events like pursuits/storms).
class ViseNotificationBridge {
public:
    explicit ViseNotificationBridge(vise::Host host) noexcept : host_(host) {}

    void set_host(vise::Host host) noexcept { host_ = host; }

    // Seeds watermarks so pre-existing startup feed/alerts don't flood HUD banners on load.
    void sync_baseline(const InsiderEngine& insider) noexcept;
    void sync_baseline(const std::vector<HudAlert>& alerts,
                       const std::vector<FeedPost>& feed) noexcept;

    // Dispatches any new HUD alerts and optional social feed posts on the script tick thread.
    // Returns number of native phone HUD notifications emitted during this call.
    int32_t flush(const InsiderEngine& insider,
                  const EngineConfig& cfg,
                  double real_seconds,
                  bool overlay_open = false);

    int32_t flush_copied(const std::vector<HudAlert>& alerts,
                         const std::vector<FeedPost>& feed,
                         const EngineConfig& cfg,
                         double real_seconds,
                         bool overlay_open = false);

    // Dispatches a scheduled Hoodwink broker SMS digest every N minutes/hours when configured
    // (`cfg.notifications.sms_digest_interval_minutes > 0`), or stays completely silent when 0.
    // Returns true if an SMS digest was sent on this call.
    bool flush_sms_digest(const UiSnapshot& snap,
                          const EngineConfig& cfg,
                          double real_seconds,
                          bool overlay_open = false,
                          bool suppress_native_popup = false);

    [[nodiscard]] static std::string format_sms_digest(const UiSnapshot& snap);
    [[nodiscard]] static uint32_t clamped_banner_duration_ms(const NotificationsConfig& cfg) noexcept;
    [[nodiscard]] static double min_non_overlapping_gap_sec(const NotificationsConfig& cfg) noexcept;

private:
    struct FormattedBanner {
        uint32_t contact_hash = 0;
        std::string sender;
        std::string title;
        std::string body;
    };

    [[nodiscard]] static FormattedBanner format_banner(const HudAlert& alert);
    [[nodiscard]] static double category_dedup_window_sec(FeedCategory cat) noexcept;
    [[nodiscard]] static double exact_dedup_window_sec(FeedCategory cat) noexcept;

    bool should_notify(FeedCategory cat, const NotificationsConfig& cfg) const noexcept;
    bool is_duplicate_banner(const HudAlert& alert,
                             const FormattedBanner& banner,
                             double real_seconds) const noexcept;
    void record_dispatched_banner(const HudAlert& alert,
                                  const FormattedBanner& banner,
                                  double real_seconds);
    void prune_dedup_caches(double real_seconds);

    bool dispatch_phone_banner(const FormattedBanner& banner,
                               const NotificationsConfig& cfg,
                               uint32_t dur_ms) noexcept;
    void mirror_social_post(const FeedPost& post, double real_seconds) noexcept;
    uint32_t ensure_social_profile(const std::string& handle,
                                   const std::string& display_name) noexcept;

    vise::Host host_{nullptr};
    uint64_t last_alert_id_ = 0;
    uint64_t last_social_post_id_ = 0;
    bool prev_phone_hud_enabled_ = false;
    bool prev_social_mirror_enabled_ = false;
    double last_notify_real_sec_ = -999.0;
    double next_allowed_notify_real_sec_ = -999.0;
    int32_t last_digest_interval_min_ = -1;
    double next_digest_real_sec_ = 0.0;
    bool digest_scheduled_ = false;
    std::unordered_map<std::string, uint32_t> social_profiles_;
    std::unordered_map<std::string, double> recent_exact_sent_;
    std::unordered_map<std::string, double> recent_cat_sym_sent_;
    std::unordered_map<std::string, double> recent_body_sent_;
    std::unordered_map<std::string, double> recent_social_sent_;
};

} // namespace hoodwink
