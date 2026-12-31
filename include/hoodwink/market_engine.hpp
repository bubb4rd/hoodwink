#pragma once

#include "hoodwink/config.hpp"
#include "hoodwink/types.hpp"

#include <deque>
#include <random>
#include <string>
#include <vector>

namespace hoodwink {

// Scheduled world shock waiting for realistic news delay or multi-tick impulse delivery.
struct ActiveShock {
    uint64_t id = 0;
    TickerId ticker = kInvalidTicker;
    CatalystKind kind = CatalystKind::Explosion;
    std::string label;
    bool player_caused = false;
    bool is_rival_spillover = false;
    bool is_downstream_ripple = false;
    int32_t hop_depth = 0;

    // Delay before the market reacts (in real seconds).
    double delay_remaining_sec = 0.0;
    double initial_delay_sec = 0.0;
    bool rumor_announced = false;
    bool announced = false;

    // Total target signed fractional move (e.g., -0.15 for a 15% crash, +0.08 for rival lift).
    double total_return_impulse = 0.0;
    // Operational health hit (negative for damage, e.g., -0.22). Heals gradually during rebound!
    double health_damage = 0.0;
    // Immediate Implied Volatility spike (e.g., +0.42).
    double iv_spike = 0.0;

    // Multi-tick delivery schedule so moves look organic on the chart (front-loaded curve).
    int32_t total_ticks = 8;
    int32_t ticks_delivered = 0;
    double delivered_return = 0.0;
};

struct TickerRuntimeState {
    TickerId id = kInvalidTicker;
    double price = 50.0;
    double session_open = 50.0;
    double day_high = 50.0;
    double day_low = 50.0;
    double fair_value = 50.0;
    double operational_health = 1.0; // [min_operational_health .. 1.0]
    double current_iv = 0.35;
    double realized_vol = 0.35;
    double last_return = 0.0;
    double cumulative_volume = 0.0;
    double pending_trade_volume = 0.0;

    // Rebound tracking: remembers lowest impaired health so we can emit a Recovery milestone
    // when operations cross back above recovery threshold!
    double worst_health_since_hit = 1.0;
    bool recovery_announced = true;
    double last_shock_real_time = -9999.0;

    // ETF direct catch-all sleeve (1.0 for pure index ETFs; temporarily deviates on direct
    // unbranded catch-all shocks for hybrid ETFs like PAWN/GRUB and mean-reverts back to NAV).
    double etf_direct_factor = 1.0;
    double etf_direct_iv_bump = 0.0;

    // Multi-timeframe candle ring buffers + fast sparkline series.
    std::deque<Candle> candles_1h; // 2-minute bars (up to 48)
    std::deque<Candle> candles_1d; // 30-minute bars (up to 48)
    std::deque<Candle> candles_1w; // 4-hour bars (up to 48)
    std::deque<Candle> candles_1m; // 12-hour bars (up to 64)
};

// Emitted by MarketEngine when a scheduled shock actually breaks onto the market
// or when an impaired company crosses a recovery milestone ("Ride the Rebound").
struct MarketHeadlineEvent {
    TickerId primary_ticker = kInvalidTicker;
    TickerId secondary_ticker = kInvalidTicker;
    FeedCategory category = FeedCategory::Breaking;
    CatalystKind catalyst_kind = CatalystKind::Explosion;
    std::string label;
    double expected_move_pct = 0.0;
    bool player_caused = false;
};

class MarketEngine {
public:
    MarketEngine();

    void initialize(const EngineConfig& config, const MarketCatalog& catalog);
    void update_config(const EngineConfig& config);

    // Advances the market by `elapsed_game_minutes` (and `elapsed_real_seconds` for shock delays).
    // Returns any breaking/rival/supply-chain/recovery headline events triggered during this step.
    std::vector<MarketHeadlineEvent> step(double elapsed_game_minutes,
                                          double elapsed_real_seconds,
                                          bool is_night_time = false,
                                          int32_t wanted_level = 0);

    // Fine-grained stepping primitives so callers (e.g. HoodwinkEngine on sleep/time-skip)
    // can interleave option expirations chronologically inside multi-hour catchup loops.
    void advance_shock_delays(double elapsed_real_seconds,
                              double elapsed_game_minutes,
                              bool is_time_skip);
    std::vector<MarketHeadlineEvent> step_substep(double step_game_minutes,
                                                  bool is_night_time = false,
                                                  int32_t wanted_level = 0);

    // Injects a world catalyst shock on `ticker`, automatically scheduling:
    //  1) Delayed front-loaded direct hit + IV spike + operational health impairment
    //  2) Rival demand spillover (positive lift on rival tickers)
    //  3) Downstream supply-chain ripple (up to max_propagation_hops)
    // Returns the scheduled shock ID (0 if ignored due to cooldown/invalid ticker).
    uint64_t schedule_catalyst_shock(TickerId ticker,
                                     CatalystKind kind,
                                     double raw_signed_return,
                                     double delay_real_seconds,
                                     bool player_caused,
                                     const std::string& label,
                                     double fib_dampen_mult = 1.0);

    // Soft order-flow impact when a player makes a large trade (nudges IV & next volume bar).
    // `is_write_or_close`: true for option writes (CC/CSP) and position closes so writing/closing
    // never self-inflates IV.
    void record_order_flow(TickerId ticker,
                           double notional_usd,
                           bool is_bullish,
                           bool is_option,
                           bool is_write_or_close = false);

    // Forces immediate operational recovery pulse (useful for tests & debug menu).
    std::vector<MarketHeadlineEvent> trigger_recovery_pulse(double heal_fraction = 0.72);

    [[nodiscard]] const MarketCatalog& catalog() const noexcept { return catalog_; }
    [[nodiscard]] const EngineConfig& config() const noexcept { return config_; }
    [[nodiscard]] MarketRegime regime() const noexcept { return regime_; }
    [[nodiscard]] double game_minutes() const noexcept { return game_minutes_; }
    [[nodiscard]] double real_seconds() const noexcept { return real_seconds_; }
    [[nodiscard]] size_t ticker_count() const noexcept { return states_.size(); }
    [[nodiscard]] const TickerRuntimeState* state(TickerId id) const noexcept;
    [[nodiscard]] TickerRuntimeState* mutable_state(TickerId id) noexcept;
    [[nodiscard]] const std::vector<TickerRuntimeState>& all_states() const noexcept { return states_; }
    [[nodiscard]] const std::vector<ActiveShock>& active_shocks() const noexcept { return shocks_; }
    [[nodiscard]] const std::vector<ScheduledCatalyst>& upcoming_catalysts() const noexcept { return upcoming_catalysts_; }
    [[nodiscard]] ActiveCatalystSummary active_catalyst_for(TickerId id) const;
    [[nodiscard]] int32_t current_day_index() const noexcept { return current_day_index_; }
    [[nodiscard]] bool is_regular_hours() const noexcept;
    [[nodiscard]] bool is_after_hours() const noexcept;
    [[nodiscard]] double session_spread_adjustment(TickerId id) const noexcept;

    // Persistence helpers
    void restore_clock_and_regime(double game_minutes, MarketRegime regime) noexcept;
    void restore_active_shocks(std::vector<ActiveShock> shocks);
    void restore_upcoming_catalysts(std::vector<ScheduledCatalyst> catalysts);
    [[nodiscard]] std::string serialize_rng_state() const;
    void restore_rng_state(std::string_view state_str);
    [[nodiscard]] const std::vector<double>& sector_momentum() const noexcept { return sector_momentum_; }
    void restore_sector_momentum(std::vector<double> momentum);

private:
    void step_one_minute(double step_game_minutes,
                         bool is_night_time,
                         int32_t wanted_level,
                         std::vector<MarketHeadlineEvent>& out_events);
    void sync_etfs(double dt_hours,
                   const std::vector<double>& shock_returns,
                   const std::vector<double>& equity_bar_vols,
                   bool append_candles);
    void maybe_spawn_ambient_catalyst(double step_game_minutes);
    void seed_upcoming_catalysts();
    void process_scheduled_catalysts(double step_game_minutes);
    void append_candle(std::deque<Candle>& buf,
                       double bucket_minutes,
                       size_t max_len,
                       double price,
                       double vol);
    void seed_indicative_history();
    double sample_normal();
    double sample_uniform();

    EngineConfig config_{};
    MarketCatalog catalog_{};
    std::vector<TickerRuntimeState> states_;
    std::vector<ActiveShock> shocks_;
    std::vector<ScheduledCatalyst> upcoming_catalysts_;
    std::vector<double> sector_momentum_;

    MarketRegime regime_ = MarketRegime::Calm;
    double game_minutes_ = 9.0 * 60.0; // Start at 09:00 Day 1
    int32_t current_day_index_ = 0;
    double ambient_accum_game_hours_ = 0.0;
    double real_seconds_ = 0.0;
    uint64_t next_shock_id_ = 1;
    std::mt19937_64 rng_{0x484F4F4457494E4Bull}; // "HOODWINK"
};

} // namespace hoodwink
