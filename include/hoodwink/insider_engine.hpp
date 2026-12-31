#pragma once

#include "hoodwink/config.hpp"
#include "hoodwink/market_engine.hpp"
#include "hoodwink/types.hpp"

#include <deque>
#include <string>
#include <unordered_map>
#include <vector>

namespace hoodwink {

struct TradeActivityRecord {
    double game_minutes = 0.0;
    TickerId ticker = kInvalidTicker;
    std::string symbol;
    uint64_t position_id = 0;
    bool is_option = false;
    bool is_bearish = false; // true for Long Put, Short Covered Call, or Share Dump
    bool is_closed = false;
    double notional_usd = 0.0;
    bool flagged_by_fib = false; // Prevent re-attributing the exact same trade across repeated alerts
};

struct InsiderAssessment {
    bool is_insider_play = false;
    double matched_notional_usd = 0.0;
    double heat_added = 0.0;
    bool raid_alert_triggered = false;
};

enum class FibHeatTier : uint8_t {
    Clean = 0,
    Watchlist = 1,
    Scrutiny = 2,
    HighAlert = 3,
};

[[nodiscard]] inline const char* fib_heat_tier_str(FibHeatTier tier) noexcept
{
    switch (tier) {
    case FibHeatTier::Clean: return "Clean";
    case FibHeatTier::Watchlist: return "Watchlist";
    case FibHeatTier::Scrutiny: return "Scrutiny";
    case FibHeatTier::HighAlert: return "FIB Alert";
    }
    return "Clean";
}

class InsiderEngine {
public:
    InsiderEngine() = default;

    void initialize(const EngineConfig& config, const MarketCatalog& catalog);
    void update_config(const EngineConfig& config);

    // Records a newly opened player position so we can:
    //  1) Emit "@ViceOptionsFlow" Unusual Options Activity posts on big prints
    //  2) Attribute pre-crime positioning when a player-caused catalyst hits
    void record_player_open(double game_minutes,
                            double real_seconds,
                            TickerId ticker,
                            bool is_option,
                            OptionKind kind,
                            double strike,
                            double expiry_hours,
                            int32_t quantity,
                            double notional_usd,
                            OptionSide side = OptionSide::Long,
                            uint64_t position_id = 0);

    // Records a pre-crime share liquidation so dumping $50k shares before bombing is tracked too.
    void record_player_share_dump(double game_minutes,
                                  TickerId ticker,
                                  double notional_usd);

    // Marks an option position closed so long-closed losing trades aren't falsely flagged hours later.
    void mark_position_closed(uint64_t position_id) noexcept;
    // Marks open share purchases for a ticker closed when shares are sold.
    void mark_ticker_shares_closed(TickerId ticker) noexcept;
    // Reduces FIB heat cleanly after a paid disgorgement settlement or broker fixer action.
    double reduce_heat_from_settlement(double amount, double real_seconds, const std::string& reason);

    // QA / Test Lab helper: adjusts FIB heat and/or queues an immediate FIB Scrutiny call.
    void debug_set_fib_heat(double value, bool absolute, bool trigger_call,
                            const std::string& symbol, double game_minutes, double real_seconds);

    // Rewards clean, unmanipulated rebound / Wheel trading with a small FIB Heat cooldown bonus.
    double record_clean_trade_relief(TickerId ticker,
                                     double realized_pnl,
                                     double game_minutes,
                                     double real_seconds);

    // Evaluates a breaking market headline event for insider correlation, updates FIB Heat,
    // and emits X Finance Feed posts + HUD alert notifications.
    InsiderAssessment process_headline(const MarketHeadlineEvent& evt,
                                       const MarketEngine& market,
                                       double real_seconds);

    // Decays FIB heat smoothly over elapsed game time.
    void step(double elapsed_game_minutes, double real_seconds = 0.0);

    // Emits a custom feed post directly (e.g., startup or trade confirmation).
    void push_feed_post(double game_minutes,
                        FeedCategory category,
                        std::string author_name,
                        std::string author_handle,
                        std::string primary_symbol,
                        std::string secondary_symbol,
                        std::string headline,
                        double observed_pct_move = 0.0,
                        bool insider_flagged = false);

    void push_hud_alert(FeedCategory category,
                        std::string symbol,
                        std::string message,
                        double real_seconds);

    // Dynamic market friction driven by FIB Heat (Light Realism).
    [[nodiscard]] double current_extra_spread_pct() const noexcept;
    [[nodiscard]] double same_ticker_shock_dampen(TickerId ticker) const noexcept;
    [[nodiscard]] double fib_heat() const noexcept { return fib_heat_; }
    [[nodiscard]] FibHeatTier heat_tier() const noexcept;
    [[nodiscard]] bool consume_pending_raid_wanted() noexcept;
    [[nodiscard]] std::vector<FibEscalationEvent> drain_escalation_events();
    [[nodiscard]] std::vector<std::string> scrutinized_symbols() const;
    [[nodiscard]] const std::unordered_map<TickerId, double>& ticker_scrutiny() const noexcept { return ticker_scrutiny_; }

    [[nodiscard]] const std::deque<FeedPost>& feed() const noexcept { return feed_; }
    [[nodiscard]] const std::deque<HudAlert>& hud_alerts() const noexcept { return alerts_; }
    [[nodiscard]] const std::deque<TradeActivityRecord>& recent_trades() const noexcept { return recent_trades_; }

    // Persistence hooks
    void restore_state(double fib_heat,
                       TickerId last_flagged_ticker,
                       std::deque<FeedPost> feed,
                       uint64_t next_post_id);
    void restore_extended_state(std::deque<TradeActivityRecord> recent_trades,
                                std::unordered_map<TickerId, double> ticker_scrutiny);
    [[nodiscard]] TickerId last_flagged_ticker() const noexcept { return last_flagged_ticker_; }
    [[nodiscard]] uint64_t next_post_id() const noexcept { return next_post_id_; }

private:
    void seed_initial_feed();
    void check_tier_transition(FibHeatTier old_tier,
                               const std::string& sym,
                               double game_minutes,
                               double real_seconds);

    EngineConfig config_{};
    MarketCatalog catalog_{};

    double fib_heat_ = 0.0;
    TickerId last_flagged_ticker_ = kInvalidTicker;
    std::unordered_map<TickerId, double> ticker_scrutiny_; // per-ticker heat scrutiny [0..100]
    FibHeatTier last_announced_tier_ = FibHeatTier::Clean;
    bool pending_raid_wanted_ = false;
    double last_raid_real_sec_ = -9999.0;
    double last_sms_real_sec_ = -9999.0;
    double last_call_real_sec_ = -9999.0;
    double last_clean_relief_game_min_ = -9999.0;
    uint64_t next_post_id_ = 1;
    uint64_t next_alert_id_ = 1;

    std::deque<TradeActivityRecord> recent_trades_;
    std::deque<FeedPost> feed_;
    std::deque<HudAlert> alerts_;
    std::vector<FibEscalationEvent> pending_escalations_;
};

} // namespace hoodwink
