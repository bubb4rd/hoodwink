#pragma once

#include "hoodwink/config.hpp"
#include "hoodwink/insider_engine.hpp"
#include "hoodwink/json_lite.hpp"
#include "hoodwink/market_engine.hpp"
#include "hoodwink/portfolio_engine.hpp"
#include "hoodwink/types.hpp"

#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace hoodwink {

// ============================================================================
// Engine <-> UI Contract
//
// Designed so ANY UI (in-process DX12 phone/expanded overlay, ImGui panel,
// Luau UI, or external companion) can render Hoodwink cleanly without touching
// engine internals.
//
// Data flow:
//   Engine (script thread) --publishes immutable--> std::shared_ptr<const UiSnapshot>
//   UI (render / input thread) --enqueues--> UiCommand
// ============================================================================

struct UiRivalSummary {
    TickerId ticker = kInvalidTicker;
    std::string symbol;
    double price = 0.0;
    double change_pct = 0.0;
    double weight = 0.0;
};

struct UiPoiView {
    std::string id;
    std::string label;
    std::string ticker;
    std::string kind;
    Vec3 pos{};
    float distance_m = 0.0f;
    double severity_mult = 1.0;
};

struct UiTickerView {
    TickerId id = kInvalidTicker;
    std::string symbol;
    std::string name;
    std::string sector;
    std::string accent_hex;
    double price = 0.0;
    double session_open = 0.0;
    double day_high = 0.0;
    double day_low = 0.0;
    double fair_value = 0.0;
    double liquidity_usd = 0.0;
    double change_amt = 0.0;
    double change_pct = 0.0;
    double current_iv = 0.35;
    double base_iv = 0.35;
    bool iv_elevated = false;
    double operational_health = 1.0;
    double recovery_progress_pct = 100.0;
    bool is_disrupted = false;
    bool rebound_opportunity = false; // true when damaged & depressed below fair value
    bool watchlisted = false;
    bool has_poi = false;             // true when ticker (or ETF constituent) has a mapped GPS POI
    int32_t poi_count = 0;            // count of direct POIs (or constituent POIs for ETFs)
    bool is_etf = false;
    bool is_multi_brand = false;      // true when ticker owns 2+ distinct storefront brands or is an ETF
    double weekly_dividend_yield_pct = 0.0;
    bool is_turf_yield = false;
    std::string catalyst_hint;
    ActiveCatalystSummary active_catalyst{};
    std::vector<std::string> etf_constituents; // constituent symbols for ETFs
    std::vector<std::string> parent_etfs;      // ETFs tracking this ticker
    std::vector<UiRivalSummary> rivals;
    std::vector<UiRivalSummary> downstream;
    std::vector<double> sparkline; // last ~24 closes for fast line sparklines
    std::vector<Candle> candles_1h;
    std::vector<Candle> candles_1d;
    std::vector<Candle> candles_1w;
    std::vector<Candle> candles_1m;
};

struct UiSharePositionView {
    TickerId ticker = kInvalidTicker;
    std::string symbol;
    int32_t quantity = 0;
    int32_t locked_for_calls = 0;
    int32_t unlocked_quantity = 0;
    int32_t max_covered_calls = 0;
    double avg_cost = 0.0;
    double current_price = 0.0;
    double market_value = 0.0;
    double unrealized_pnl = 0.0;
    double unrealized_pnl_pct = 0.0;
};

struct UiOptionPositionView {
    uint64_t id = 0;
    TickerId ticker = kInvalidTicker;
    std::string symbol;
    OptionKind kind = OptionKind::Call;
    OptionSide side = OptionSide::Long;
    double strike = 0.0;
    double hours_remaining = 0.0;
    int32_t contracts = 0;
    int32_t multiplier = 100;
    double avg_entry_contract_cost = 0.0;
    double current_contract_bid = 0.0;
    double current_contract_ask = 0.0;
    double locked_cash_collateral = 0.0;
    double market_value = 0.0;
    double cost_basis = 0.0;
    double unrealized_pnl = 0.0;
    double unrealized_pnl_pct = 0.0;
    double live_iv = 0.35;
    double breakeven = 0.0;
    bool in_the_money = false;
    double intrinsic_value = 0.0;
    double extrinsic_value = 0.0;
    bool expiring_soon = false;   // < 2h remaining
    bool assignment_risk = false; // short option ITM or within 3% of strike
    OptionGreeks greeks{};
};

struct UiOptionChainView {
    TickerId ticker = kInvalidTicker;
    std::string symbol;
    double spot_price = 0.0;
    double base_iv = 0.35;
    bool iv_elevated = false;
    OptionKind kind = OptionKind::Call;
    double expiry_hours = 24.0;
    std::vector<double> available_expiries;
    std::vector<OptionQuote> strikes;
};

struct UiSnapshot {
    uint64_t revision = 0;
    double game_minutes = 0.0;
    double real_seconds = 0.0;
    MarketRegime regime = MarketRegime::Calm;

    // Hero portfolio numbers
    double total_equity = 0.0;
    double cash_available = 0.0;
    double locked_collateral_usd = 0.0;
    double shares_value = 0.0;
    double options_value = 0.0;
    double unrealized_pnl = 0.0;
    double realized_pnl = 0.0;
    double pending_credit_usd = 0.0;
    bool phase2_writing_enabled = true;

    // Insider / FIB status
    double fib_heat = 0.0;
    FibHeatTier fib_tier = FibHeatTier::Clean;
    double active_extra_spread_pct = 0.0;
    bool fib_wanted_enabled = false;
    double fib_cooling_remaining_min = 0.0;
    std::vector<std::string> scrutinized_symbols;

    // World context & nearby corporate target radar
    Vec3 player_pos{};
    NearbyPoiInfo nearby_poi{};
    PlayerContextFlags player_context{};
    std::vector<UiPoiView> pois; // all mapped routable POIs sorted by distance from player

    // Interactive onboarding & notification preference state
    bool onboarding_completed = false;
    std::string onboarding_hustle;
    std::string onboarding_tip_symbol;
    int32_t sms_digest_interval_minutes = 0;
    bool live_hud_widget_enabled = false;
    bool native_phone_hud_enabled = false;
    bool fib_sms_and_calls_enabled = true;
    bool mirror_to_vise_social = false;
    bool in_hand_3d_phone_enabled = true;
    bool play_phone_sound = true;

    UiPortfolioAnalytics analytics{};
    std::vector<std::string> sectors;
    std::vector<PendingOrder> pending_orders;
    std::vector<ScheduledCatalyst> upcoming_catalysts;

    std::vector<double> expiry_hours;
    std::vector<EquitySample> equity_curve;
    std::vector<UiTickerView> tickers;
    std::vector<UiSharePositionView> share_positions;
    std::vector<UiOptionPositionView> option_positions;
    std::vector<FeedPost> feed;
    std::vector<HudAlert> recent_alerts;
    std::vector<ClosedTradeRecord> trade_history;
    std::vector<UiTradeReceipt> recent_receipts;
};

// ---------------- Commands sent by any UI into the engine ----------------

struct CmdBuyShares {
    std::string symbol;
    int32_t quantity = 0;
    uint64_t client_order_id = 0;
    double max_slippage_pct = 0.0;
};

struct CmdSellShares {
    std::string symbol;
    int32_t quantity = 0; // 0 = sell all
    uint64_t client_order_id = 0;
    double max_slippage_pct = 0.0;
};

struct CmdBuyOption {
    std::string symbol;
    OptionKind kind = OptionKind::Put;
    double strike = 0.0;
    double expiry_hours = 24.0;
    int32_t contracts = 1;
    uint64_t client_order_id = 0;
    double max_slippage_pct = 0.0;
};

struct CmdSellCoveredCall {
    std::string symbol;
    double strike = 0.0;
    double expiry_hours = 24.0;
    int32_t contracts = 1;
    uint64_t client_order_id = 0;
    double max_slippage_pct = 0.0;
};

struct CmdSellCashSecuredPut {
    std::string symbol;
    double strike = 0.0;
    double expiry_hours = 24.0;
    int32_t contracts = 1;
    uint64_t client_order_id = 0;
    double max_slippage_pct = 0.0;
};

struct CmdCloseOption {
    uint64_t position_id = 0;
    int32_t contracts = 0; // 0 = close all
    uint64_t client_order_id = 0;
    double max_slippage_pct = 0.0;
};

struct CmdToggleWatchlist {
    std::string symbol;
};

struct CmdTriggerDebugSabotage {
    std::string symbol = "RON";
    double drop_fraction = 0.14;
    std::string label = "Debug depot sabotage";
};

struct CmdTriggerDebugRebound {
    double heal_fraction = 0.72;
};

struct CmdSetDebugFibHeat {
    double value = 25.0;       // delta when absolute=false; target [0..100] when absolute=true
    bool absolute = false;
    bool trigger_call = false; // immediately queues a ScrutinyCall escalation for QA testing
    std::string symbol = "FLC";
};

struct CmdReloadConfig {};

struct CmdSetFibWantedEnabled {
    bool enabled = false;
};

struct CmdSetTargetWaypoint {
    std::string symbol;
    std::string poi_id; // optional: route directly to a specific mapped POI id
};

struct CmdCompleteOnboarding {
    std::string hustle;
    std::string tip_symbol;
};

struct CmdResetOnboarding {};

struct CmdSetNotificationFlag {
    std::string key;
    bool enabled = true;
};

struct CmdSetSmsDigestInterval {
    int32_t minutes = 0; // 0 = off (silent); 1..1440 = periodic broker SMS text
};

struct CmdPlacePendingOrder {
    PendingOrderKind kind = PendingOrderKind::ShareTakeProfit;
    std::string symbol;
    uint64_t option_position_id = 0;
    int32_t quantity = 0;
    double trigger_price = 0.0;
    uint64_t client_order_id = 0;
};

struct CmdCancelPendingOrder {
    uint64_t order_id = 0;
};

struct CmdRollOption {
    uint64_t position_id = 0;
    double new_strike = 0.0;
    double new_expiry_hours = 24.0;
    uint64_t client_order_id = 0;
};

struct CmdBuyStraddle {
    std::string symbol;
    double strike = 0.0; // 0 = auto-ATM nearest strike
    double expiry_hours = 24.0;
    int32_t contracts = 1; // Contracts per leg (1 = 1 Call + 1 Put)
    uint64_t client_order_id = 0;
};

struct CmdRetainFibCounsel {};

struct CmdStartFibCoolingOff {};

using UiCommand = std::variant<
    CmdBuyShares,
    CmdSellShares,
    CmdBuyOption,
    CmdSellCoveredCall,
    CmdSellCashSecuredPut,
    CmdCloseOption,
    CmdToggleWatchlist,
    CmdTriggerDebugSabotage,
    CmdTriggerDebugRebound,
    CmdSetDebugFibHeat,
    CmdReloadConfig,
    CmdSetFibWantedEnabled,
    CmdSetTargetWaypoint,
    CmdCompleteOnboarding,
    CmdResetOnboarding,
    CmdSetNotificationFlag,
    CmdSetSmsDigestInterval,
    CmdPlacePendingOrder,
    CmdCancelPendingOrder,
    CmdRollOption,
    CmdBuyStraddle,
    CmdRetainFibCounsel,
    CmdStartFibCoolingOff>;

class WorldEventDetector;

// Builds an immutable UI snapshot from current engine state.
[[nodiscard]] std::shared_ptr<const UiSnapshot> build_ui_snapshot(
    uint64_t revision,
    const MarketEngine& market,
    const PortfolioEngine& portfolio,
    const InsiderEngine& insider,
    const NearbyPoiInfo* nearby_poi = nullptr,
    const PlayerContextFlags* player_context = nullptr,
    const std::vector<UiTradeReceipt>* recent_receipts = nullptr,
    bool onboarding_completed = false,
    std::string_view onboarding_hustle = {},
    std::string_view onboarding_tip_symbol = {},
    const WorldEventDetector* world_detector = nullptr,
    double fib_cooling_remaining_min = 0.0,
    const Vec3* player_pos = nullptr);

// Builds an on-demand option chain view for any ticker / option kind / expiry.
[[nodiscard]] UiOptionChainView build_option_chain_view(
    const MarketEngine& market,
    const InsiderEngine& insider,
    TickerId ticker,
    OptionKind kind,
    double expiry_hours,
    int32_t half_strike_count = 4);

// JSON serializers for external UIs / VISE event bus ("hoodwink:snapshot" / "hoodwink:cmd").
[[nodiscard]] JsonValue snapshot_to_json(const UiSnapshot& snap);
// Fits a single event, returning an empty string only if even the summary cannot fit.
[[nodiscard]] std::string snapshot_event_payload(const UiSnapshot& snap, size_t byte_limit);
[[nodiscard]] JsonValue option_chain_to_json(const UiOptionChainView& chain);
[[nodiscard]] std::optional<UiCommand> parse_ui_command_json(std::string_view json_text,
                                                             std::string* error_out = nullptr);

} // namespace hoodwink
