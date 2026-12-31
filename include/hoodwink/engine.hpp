#pragma once

#include "hoodwink/config.hpp"
#include "hoodwink/insider_engine.hpp"
#include "hoodwink/market_engine.hpp"
#include "hoodwink/persistence.hpp"
#include "hoodwink/portfolio_engine.hpp"
#include "hoodwink/ui_bridge.hpp"
#include "hoodwink/world_events.hpp"

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <vector>

namespace hoodwink {

// Top-level coordinator that owns the entire Hoodwink simulation:
//   - MarketEngine (multi-factor stochastic sim, supply chain, crash -> rebound)
//   - PortfolioEngine (BuckMe settlement, spot shares, Long Calls/Puts)
//   - WorldEventDetector (GTA VI explosions, fires, robberies, wrecks, hijacks, pursuits, storms)
//   - InsiderEngine (pre-crime attribution, Unusual Options Activity, FIB Heat, X Finance Feed)
//   - Hot-reloadable JSON configs + atomic state persistence
//   - Lock-free/thread-safe UiSnapshot publication + UiCommand queue for any UI frontend!
class HoodwinkEngine {
public:
    using LogCallback = std::function<void(bool is_error, const std::string& msg)>;

    HoodwinkEngine();
    ~HoodwinkEngine();

    bool initialize(const std::filesystem::path& config_dir,
                    const std::filesystem::path& save_path,
                    IBankAdapter* bank_adapter,
                    LogCallback logger = nullptr);

    void shutdown();

    // Main simulation update called from GTA script tick (or deterministic test harness).
    // Returns true if FIB raid wanted escalation should be applied by the game bridge.
    bool tick(double elapsed_real_seconds,
              const WorldObservation* world_obs = nullptr);

    // Hot-reloads config/*.json if modified on disk (or immediately when force = true).
    bool check_hot_reload(bool force = false);

    // Thread-safe UI command ingestion (safe to call from render/UI/IPC threads!).
    void enqueue_command(UiCommand cmd);
    bool enqueue_command_json(std::string_view json_text, std::string* error_out = nullptr);

    // Drains and executes all queued UI commands immediately (called automatically inside tick()).
    std::vector<TradeResult> drain_commands();

    // Thread-safe immutable snapshot for any UI renderer (safe from render thread!).
    [[nodiscard]] std::shared_ptr<const UiSnapshot> snapshot() const;

    // On-demand option chain builder (thread-safe via internal engine mutex).
    [[nodiscard]] UiOptionChainView option_chain(std::string_view symbol,
                                                 OptionKind kind,
                                                 double expiry_hours,
                                                 int32_t half_strike_count = 4) const;

    // Direct programmatic trade helpers (also used by tests & UI command processor).
    TradeResult execute_command(const UiCommand& cmd);

    // Syncs initial equity baseline once the live BuckMe bank adapter becomes readable.
    void sync_live_bank_baseline();

    // Resets world detector & optionally reloads saved state after a GTA save reload.
    void handle_game_save_reload();

    // Applies an interactive FIB SMS reply action (0=Laying low, 1=Compliance fee, 2=Defiant).
    bool handle_fib_sms_reply(int32_t reply_index, std::string* response_msg = nullptr);

    // Thread-safe drains & copies for GTA VI script-thread bridges (plugin.cpp / game_bridge.cpp).
    [[nodiscard]] std::vector<FibEscalationEvent> drain_fib_escalations();
    [[nodiscard]] std::vector<TargetWaypointRequest> drain_waypoint_requests();
    [[nodiscard]] EngineConfig config_copy() const;
    [[nodiscard]] std::vector<HudAlert> recent_alerts_copy() const;
    [[nodiscard]] std::vector<FeedPost> feed_copy() const;
    [[nodiscard]] bool onboarding_completed() const;

    bool save_now(std::string* error_out = nullptr) const;
    bool export_snapshot_json(const std::filesystem::path& path, std::string* error_out = nullptr) const;

    [[nodiscard]] const MarketEngine& market() const noexcept { return market_; }
    [[nodiscard]] const PortfolioEngine& portfolio() const noexcept { return portfolio_; }
    [[nodiscard]] const InsiderEngine& insider() const noexcept { return insider_; }
    [[nodiscard]] const EngineConfig& config() const noexcept { return bundle_.config; }
    [[nodiscard]] uint64_t snapshot_revision() const noexcept { return revision_.load(std::memory_order_acquire); }

private:
    void publish_snapshot_locked();
    void record_receipt_locked(const UiCommand& cmd, const TradeResult& res);
    void apply_persisted_prefs_locked();
    bool reload_config_locked(bool force);
    void log_info(const std::string& msg) const;
    void log_error(const std::string& msg) const;
    uint64_t compute_file_stamp(const char* filename) const;
    uint64_t compute_config_stamp() const;

    std::filesystem::path config_dir_;
    std::filesystem::path save_path_;
    LogCallback logger_;

    LoadedBundle bundle_{};
    OfflineBankAdapter fallback_bank_{25000.0};
    IBankAdapter* active_bank_ = nullptr;

    MarketEngine market_;
    PortfolioEngine portfolio_;
    InsiderEngine insider_;
    WorldEventDetector world_detector_;

    double real_clock_sec_ = 0.0;
    double market_accum_sec_ = 0.0;
    double pending_game_min_delta_ = 0.0;
    double autosave_accum_sec_ = 0.0;
    double hot_reload_accum_sec_ = 0.0;
    double snapshot_export_accum_sec_ = 0.0;
    double last_world_game_min_ = -1.0;
    uint64_t last_config_stamp_ = 0;
    uint64_t last_hoodwink_cfg_stamp_ = 0;
    uint64_t next_receipt_seq_ = 1;
    bool dirty_save_ = false;
    bool initialized_ = false;
    bool initial_equity_synced_ = false;
    bool was_arrested_ = false;
    bool last_is_night_ = false;
    int32_t last_wanted_level_ = 0;
    int32_t last_dividend_week_ = 0;
    double fib_cooling_until_game_min_ = -1.0;

    NearbyPoiInfo last_nearby_poi_{};
    PlayerContextFlags last_player_context_{};
    Vec3 last_player_pos_{};
    OnboardingPersistedState onboarding_{};
    std::deque<UiTradeReceipt> recent_receipts_;
    std::vector<TargetWaypointRequest> pending_waypoints_;
    std::vector<FibEscalationEvent> extra_escalations_;

    mutable std::mutex engine_mutex_;
    mutable std::mutex cmd_mutex_;
    std::queue<UiCommand> cmd_queue_;
    static constexpr size_t kMaxQueuedCommands = 64;

    mutable std::mutex snap_mutex_;
    std::shared_ptr<const UiSnapshot> published_snapshot_;
    std::atomic<uint64_t> revision_{0};
};

} // namespace hoodwink
