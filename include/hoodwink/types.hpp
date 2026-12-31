#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace hoodwink {

using TickerId = int32_t;
inline constexpr TickerId kInvalidTicker = -1;

// Case-insensitive JOAAT32 hash (matches GTA/RAGE zone & model name hashing).
[[nodiscard]] constexpr uint32_t joaat32_lower(std::string_view text) noexcept
{
    uint32_t hash = 0u;
    for (const char raw : text) {
        uint8_t c = static_cast<uint8_t>(raw);
        if (c >= 'A' && c <= 'Z')
            c = static_cast<uint8_t>(c + ('a' - 'A'));
        hash += c;
        hash += (hash << 10u);
        hash ^= (hash >> 6u);
    }
    hash += (hash << 3u);
    hash ^= (hash >> 11u);
    hash += (hash << 15u);
    return hash;
}

// Exact GTA VI 1.0.2.1 64-bit MurmurHash3_x64_128 (seed 0, low 64 bits, lowercase + '\\' -> '/').
// Matches CModelInfo::GetBaseModelInfoFromHashKey and vise::game::model_hash64 bit-for-bit!
[[nodiscard]] constexpr uint64_t model_hash64(std::string_view text) noexcept
{
    auto model_lower = [](char ch) constexpr noexcept -> uint8_t {
        if (ch == '\\')
            return static_cast<uint8_t>('/');
        const auto u = static_cast<uint8_t>(static_cast<unsigned char>(ch));
        if (u >= static_cast<uint8_t>('A') && u <= static_cast<uint8_t>('Z'))
            return static_cast<uint8_t>(u + static_cast<uint8_t>('a' - 'A'));
        return u;
    };
    auto rotl64 = [](uint64_t x, uint32_t r) constexpr noexcept -> uint64_t {
        return (x << r) | (x >> (64u - r));
    };
    auto fmix64 = [](uint64_t k) constexpr noexcept -> uint64_t {
        k ^= k >> 33u;
        k *= 0xff51afd7ed558ccdULL;
        k ^= k >> 33u;
        k *= 0xc4ceb9fe1a85ec53ULL;
        k ^= k >> 33u;
        return k;
    };

    constexpr uint64_t c1 = 0x87c37b91114253d5ULL;
    constexpr uint64_t c2 = 0x4cf5ad432745937fULL;

    const std::size_t len = text.size();
    const std::size_t nblocks = len / 16u;
    uint64_t h1 = 0u;
    uint64_t h2 = 0u;

    for (std::size_t i = 0u; i < nblocks; ++i) {
        uint64_t k1 = 0u;
        uint64_t k2 = 0u;
        const std::size_t base = i * 16u;
        for (std::size_t b = 0u; b < 8u; ++b) {
            k1 |= static_cast<uint64_t>(model_lower(text[base + b])) << (b * 8u);
            k2 |= static_cast<uint64_t>(model_lower(text[base + 8u + b])) << (b * 8u);
        }

        k1 *= c1;
        k1 = rotl64(k1, 31u);
        k1 *= c2;
        h1 ^= k1;

        h1 = rotl64(h1, 27u);
        h1 += h2;
        h1 = h1 * 5u + 0x52dce729ULL;

        k2 *= c2;
        k2 = rotl64(k2, 33u);
        k2 *= c1;
        h2 ^= k2;

        h2 = rotl64(h2, 31u);
        h2 += h1;
        h2 = h2 * 5u + 0x38495ab5ULL;
    }

    const std::size_t tail = nblocks * 16u;
    uint64_t k1 = 0u;
    uint64_t k2 = 0u;

    switch (len & 15u) {
    case 15u: k2 ^= static_cast<uint64_t>(model_lower(text[tail + 14u])) << 48u; [[fallthrough]];
    case 14u: k2 ^= static_cast<uint64_t>(model_lower(text[tail + 13u])) << 40u; [[fallthrough]];
    case 13u: k2 ^= static_cast<uint64_t>(model_lower(text[tail + 12u])) << 32u; [[fallthrough]];
    case 12u: k2 ^= static_cast<uint64_t>(model_lower(text[tail + 11u])) << 24u; [[fallthrough]];
    case 11u: k2 ^= static_cast<uint64_t>(model_lower(text[tail + 10u])) << 16u; [[fallthrough]];
    case 10u: k2 ^= static_cast<uint64_t>(model_lower(text[tail + 9u])) << 8u; [[fallthrough]];
    case 9u:
        k2 ^= static_cast<uint64_t>(model_lower(text[tail + 8u]));
        k2 *= c2;
        k2 = rotl64(k2, 33u);
        k2 *= c1;
        h2 ^= k2;
        [[fallthrough]];
    case 8u: k1 ^= static_cast<uint64_t>(model_lower(text[tail + 7u])) << 56u; [[fallthrough]];
    case 7u: k1 ^= static_cast<uint64_t>(model_lower(text[tail + 6u])) << 48u; [[fallthrough]];
    case 6u: k1 ^= static_cast<uint64_t>(model_lower(text[tail + 5u])) << 40u; [[fallthrough]];
    case 5u: k1 ^= static_cast<uint64_t>(model_lower(text[tail + 4u])) << 32u; [[fallthrough]];
    case 4u: k1 ^= static_cast<uint64_t>(model_lower(text[tail + 3u])) << 24u; [[fallthrough]];
    case 3u: k1 ^= static_cast<uint64_t>(model_lower(text[tail + 2u])) << 16u; [[fallthrough]];
    case 2u: k1 ^= static_cast<uint64_t>(model_lower(text[tail + 1u])) << 8u; [[fallthrough]];
    case 1u:
        k1 ^= static_cast<uint64_t>(model_lower(text[tail + 0u]));
        k1 *= c1;
        k1 = rotl64(k1, 31u);
        k1 *= c2;
        h1 ^= k1;
        break;
    default:
        break;
    }

    h1 ^= static_cast<uint64_t>(len);
    h2 ^= static_cast<uint64_t>(len);

    h1 += h2;
    h2 += h1;

    h1 = fmix64(h1);
    h2 = fmix64(h2);

    h1 += h2;
    return h1;
}

[[nodiscard]] constexpr uint64_t fnv1a64_lower(std::string_view text) noexcept
{
    uint64_t h = 14695981039346656037ull;
    for (const char raw : text) {
        uint8_t c = static_cast<uint8_t>(raw);
        if (c >= 'A' && c <= 'Z')
            c = static_cast<uint8_t>(c + ('a' - 'A'));
        h ^= c;
        h *= 1099511628211ull;
    }
    return h;
}

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;

    [[nodiscard]] float dist_sq(const Vec3& o) const noexcept
    {
        const float dx = x - o.x;
        const float dy = y - o.y;
        const float dz = z - o.z;
        return dx * dx + dy * dy + dz * dz;
    }

    [[nodiscard]] float dist_sq_2d(const Vec3& o) const noexcept
    {
        const float dx = x - o.x;
        const float dy = y - o.y;
        return dx * dx + dy * dy;
    }
};

enum class OptionKind : uint8_t {
    Call = 0,
    Put = 1,
};

// Phase 1 ships Long Calls & Long Puts. ShortCovered and ShortCashSecured are
// pre-wired in the contract schema for Phase 2 without breaking saves or UI APIs.
enum class OptionSide : uint8_t {
    Long = 0,
    ShortCovered = 1,
    ShortCashSecured = 2,
};

enum class MarketRegime : uint8_t {
    Calm = 0,
    BullExpansion = 1,
    RiskOffPullback = 2,
    HighVolatility = 3,
};

enum class Timeframe : uint8_t {
    H1 = 0,
    D1 = 1,
    W1 = 2,
    M1 = 3,
};

enum class FeedCategory : uint8_t {
    Market = 0,
    Breaking = 1,
    UnusualFlow = 2,
    RivalMove = 3,
    SupplyChain = 4,
    Recovery = 5,
    FibWatch = 6,
    TradeFill = 7,
};

enum class CatalystKind : uint8_t {
    Explosion = 0,
    Fire = 1,
    Robbery = 2,
    VehicleWreck = 3,
    VehicleHijack = 4,
    PursuitChaos = 5,
    SevereWeather = 6,
    Patronage = 7,
    DebugInjected = 8,
    AmbientNews = 9,
    Shootout = 10,
};

enum class ShockPhase : uint8_t {
    None = 0,
    Rumor = 1,
    Breaking = 2,
    Delivering = 3,
    Rebounding = 4,
};

struct Candle {
    double game_minutes = 0.0;
    double open = 0.0;
    double high = 0.0;
    double low = 0.0;
    double close = 0.0;
    double volume = 0.0;
};

struct OptionGreeks {
    double delta = 0.0; // dV / dS
    double gamma = 0.0; // d2V / dS2
    double theta = 0.0; // dV / d(game_day)
    double vega = 0.0;  // dV per +1% (+0.01) IV
};

struct OptionQuote {
    TickerId ticker = kInvalidTicker;
    OptionKind kind = OptionKind::Call;
    double strike = 0.0;
    double expiry_game_minutes = 0.0;
    double hours_to_expiry = 0.0;
    double effective_iv = 0.35;
    double mid_per_share = 0.0;
    double bid_per_share = 0.0;
    double ask_per_share = 0.0;
    double contract_ask = 0.0; // ask_per_share * multiplier
    double contract_bid = 0.0; // bid_per_share * multiplier
    double breakeven = 0.0;
    double pct_to_breakeven = 0.0;
    double writer_breakeven = 0.0;
    double writer_pct_to_breakeven = 0.0;
    bool in_the_money = false;
    OptionGreeks greeks{};
};

struct SharePosition {
    TickerId ticker = kInvalidTicker;
    std::string symbol;
    int32_t quantity = 0;
    int32_t locked_for_calls = 0; // Phase-2 Covered Call collateral reservation
    double avg_cost = 0.0;
    double opened_game_minutes = 0.0;
};

struct OptionPosition {
    uint64_t id = 0;
    TickerId ticker = kInvalidTicker;
    std::string symbol;
    OptionKind kind = OptionKind::Call;
    OptionSide side = OptionSide::Long;
    double strike = 0.0;
    double opened_game_minutes = 0.0;
    double expiry_game_minutes = 0.0;
    int32_t contracts = 0;
    int32_t multiplier = 100;
    double avg_entry_contract_cost = 0.0; // per contract
    double entry_iv = 0.35;
    double entry_spot = 0.0;
    double locked_cash_collateral = 0.0; // Phase-2 Cash-Secured Put collateral
};

struct ClosedTradeRecord {
    uint64_t id = 0;
    uint64_t source_position_id = 0; // Original OptionPosition::id (0 for shares)
    double game_minutes = 0.0;
    std::string symbol;
    bool is_option = false;
    OptionKind option_kind = OptionKind::Call;
    OptionSide option_side = OptionSide::Long;
    double strike = 0.0;
    int32_t quantity = 0;
    double entry_value = 0.0;
    double exit_value = 0.0;
    double realized_pnl = 0.0;
    std::string reason; // "sell", "sell_to_close", "buy_to_close", "expiry_itm", "expiry_otm", "assigned_call", "assigned_put"
};

struct FeedPost {
    uint64_t id = 0;
    double game_minutes = 0.0;
    FeedCategory category = FeedCategory::Market;
    std::string author_name;
    std::string author_handle;
    std::string primary_symbol;
    std::string secondary_symbol;
    std::string headline;
    double observed_pct_move = 0.0;
    bool is_insider_flagged = false;
    bool player_caused = false;
};

struct HudAlert {
    uint64_t id = 0;
    FeedCategory category = FeedCategory::Market;
    std::string badge;
    std::string symbol;
    std::string message;
    double created_real_seconds = 0.0;
};

struct TradeResult {
    bool ok = false;
    std::string error;
    uint64_t position_id = 0;
    uint64_t client_order_id = 0;
    int32_t filled_quantity = 0;
    double cash_delta = 0.0; // negative on buy, positive on sell
    double realized_pnl = 0.0;
    double fill_price = 0.0;
    double slippage_pct = 0.0;
};

struct ActiveCatalystSummary {
    ShockPhase phase = ShockPhase::None;
    CatalystKind kind = CatalystKind::Explosion;
    std::string label;
    double delay_remaining_sec = 0.0;
    double expected_move_pct = 0.0;
    float delivery_progress = 0.0f;
    bool player_caused = false;
};

struct UiTradeReceipt {
    uint64_t receipt_seq = 0;
    uint64_t client_order_id = 0;
    bool ok = false;
    std::string error;
    std::string symbol;
    std::string instrument;
    uint64_t position_id = 0;
    int32_t filled_quantity = 0;
    double fill_price = 0.0;
    double cash_delta = 0.0;
    double realized_pnl = 0.0;
    double slippage_pct = 0.0;
    double real_seconds = 0.0;
};

struct NearbyPoiInfo {
    bool valid = false;
    bool is_district_fallback = false;
    std::string poi_id;
    std::string label;
    std::string symbol;
    std::string kind;
    std::string region_label;
    std::string gang_symbol;
    Vec3 pos{};
    float distance_m = 0.0f;
};

struct PlayerContextFlags {
    bool game_ready = false;
    bool in_mission_or_cutscene = false;
    bool game_paused = false;
    bool player_dead = false;
    bool player_arrested = false;
    bool player_in_combat = false;
    bool player_driving = false;
    std::string protagonist_name; // "Lucia", "Jason", or empty when unknown/offline
};

enum class FibEscalationKind : uint8_t {
    None = 0,
    WatchlistSms = 1,
    ScrutinyCall = 2,
    RaidSwat = 3,
    DisgorgementFine = 4,
};

struct FibEscalationEvent {
    FibEscalationKind kind = FibEscalationKind::None;
    std::string symbol;
    double heat = 0.0;
    double fine_usd = 0.0;
    int32_t wanted_stars = 2;
};

struct TargetWaypointRequest {
    std::string symbol;
    std::string label;
    Vec3 pos{};
    bool set_blip = true;
};

enum class UiFeedbackCueKind : uint8_t {
    Click = 0,
    Tab = 1,
    FillSuccess = 2,
    FillPayday = 3,
    OrderRejected = 4,
    BreakingAlert = 5,
    FibSpike = 6,
};

struct UiFeedbackCue {
    UiFeedbackCueKind kind = UiFeedbackCueKind::Click;
    float intensity = 0.5f;
};

enum class PendingOrderKind : uint8_t {
    ShareLimitBuy = 0,
    ShareTakeProfit = 1,
    ShareStopLoss = 2,
    OptionTakeProfit = 3,
    OptionStopLoss = 4,
    PriceAlertAbove = 5,
    PriceAlertBelow = 6,
};

struct PendingOrder {
    uint64_t id = 0;
    PendingOrderKind kind = PendingOrderKind::ShareTakeProfit;
    TickerId ticker = kInvalidTicker;
    std::string symbol;
    uint64_t option_position_id = 0; // Only used for OptionTakeProfit / OptionStopLoss
    int32_t quantity = 0;            // Shares or contracts (0 = close all)
    double trigger_price = 0.0;      // Share price (shares) or contract bid/ask price (options)
    double created_game_minutes = 0.0;
};

struct ScheduledCatalyst {
    uint64_t id = 0;
    TickerId ticker = kInvalidTicker;
    std::string symbol;
    std::string title;
    double trigger_game_minutes = 0.0;
    bool is_earnings = true;
    double pre_iv_ramp_applied = 0.0;
};

struct UiPortfolioAnalytics {
    double net_delta_shares = 0.0;
    double net_gamma = 0.0;
    double net_theta_per_day = 0.0;
    double net_vega_per_pct = 0.0;
    double buying_power_used_pct = 0.0;
    int32_t total_closed_trades = 0;
    int32_t winning_trades = 0;
    double win_rate_pct = 0.0;
    double profit_factor = 0.0;
    double best_trade_pnl = 0.0;
    double worst_trade_pnl = 0.0;
};

[[nodiscard]] inline const char* pending_order_kind_str(PendingOrderKind k) noexcept
{
    switch (k) {
    case PendingOrderKind::ShareLimitBuy: return "LIMIT_BUY";
    case PendingOrderKind::ShareTakeProfit: return "SHARE_TP";
    case PendingOrderKind::ShareStopLoss: return "SHARE_SL";
    case PendingOrderKind::OptionTakeProfit: return "OPT_TP";
    case PendingOrderKind::OptionStopLoss: return "OPT_SL";
    case PendingOrderKind::PriceAlertAbove: return "ALERT_ABOVE";
    case PendingOrderKind::PriceAlertBelow: return "ALERT_BELOW";
    }
    return "ORDER";
}

[[nodiscard]] inline const char* option_kind_str(OptionKind k) noexcept
{
    return k == OptionKind::Call ? "CALL" : "PUT";
}

[[nodiscard]] inline const char* option_side_str(OptionSide s) noexcept
{
    switch (s) {
    case OptionSide::Long: return "LONG";
    case OptionSide::ShortCovered: return "COVERED_CALL";
    case OptionSide::ShortCashSecured: return "CASH_SECURED_PUT";
    }
    return "LONG";
}

[[nodiscard]] inline bool is_short_option(OptionSide s) noexcept
{
    return s == OptionSide::ShortCovered || s == OptionSide::ShortCashSecured;
}

[[nodiscard]] inline const char* regime_str(MarketRegime r) noexcept
{
    switch (r) {
    case MarketRegime::Calm: return "Calm";
    case MarketRegime::BullExpansion: return "Bull";
    case MarketRegime::RiskOffPullback: return "Risk-Off";
    case MarketRegime::HighVolatility: return "High-Vol";
    }
    return "Calm";
}

[[nodiscard]] inline const char* feed_category_badge(FeedCategory c) noexcept
{
    switch (c) {
    case FeedCategory::Market: return "MARKET";
    case FeedCategory::Breaking: return "BREAKING";
    case FeedCategory::UnusualFlow: return "UNUSUAL FLOW";
    case FeedCategory::RivalMove: return "RIVAL";
    case FeedCategory::SupplyChain: return "SUPPLY CHAIN";
    case FeedCategory::Recovery: return "RECOVERY";
    case FeedCategory::FibWatch: return "FIB WATCH";
    case FeedCategory::TradeFill: return "FILLED";
    }
    return "MARKET";
}

[[nodiscard]] inline const char* catalyst_kind_str(CatalystKind k) noexcept
{
    switch (k) {
    case CatalystKind::Explosion: return "explosion";
    case CatalystKind::Fire: return "fire";
    case CatalystKind::Robbery: return "robbery";
    case CatalystKind::VehicleWreck: return "vehicle_wreck";
    case CatalystKind::VehicleHijack: return "vehicle_hijack";
    case CatalystKind::PursuitChaos: return "pursuit_chaos";
    case CatalystKind::SevereWeather: return "severe_weather";
    case CatalystKind::Patronage: return "patronage";
    case CatalystKind::DebugInjected: return "debug";
    case CatalystKind::AmbientNews: return "ambient_news";
    case CatalystKind::Shootout: return "shootout";
    }
    return "unknown";
}

} // namespace hoodwink
