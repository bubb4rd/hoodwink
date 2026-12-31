#pragma once

#include "hoodwink/types.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace hoodwink {

struct WeightedLink {
    std::string symbol;
    TickerId target_id = kInvalidTicker;
    double weight = 0.0;
};

struct TickerDefinition {
    TickerId id = kInvalidTicker;
    std::string symbol;
    std::string name;
    std::string sector;
    int32_t sector_index = 0;
    std::string accent_hex = "#00C805";
    double base_price = 50.0;
    double base_iv = 0.35;
    double market_beta = 1.0;
    double sector_beta = 1.0;
    double liquidity_usd = 200000.0;
    double mean_reversion_rate = 0.08;
    double recovery_half_life_hours = 5.5;
    std::vector<WeightedLink> rivals;
    std::vector<WeightedLink> downstream;
    std::string catalyst_hint;

    // Accurate constituent-tracked ETF fields (empty/false for normal equities).
    bool is_etf = false;
    bool etf_all_equities = false; // If true, auto-weights all non-ETF equities by liquidity_usd
    std::vector<WeightedLink> etf_constituents;
    double etf_intra_correlation = 0.55; // Pairwise intra-basket correlation for exact portfolio IV
};

struct VehicleCatalystGroup {
    std::string id;
    std::string label;
    std::string ticker;
    std::string secondary_ticker;
    double wreck_severity = 0.10;
    double hijack_severity = 0.05;
    // Optional facility POI kinds (e.g. "refinery", "gas_station", "warehouse") that override
    // the default ticker when a generic/shared fleet vehicle is wrecked or hijacked there.
    std::vector<std::string> poi_override_kinds;
    // When true and no compatible POI matched, a zone/region whose explosion_ticker belongs to
    // the same market sector as `ticker` (e.g. Fuel: XRO/GLO/LTD/RON) overrides attribution.
    bool region_override_same_sector = false;
    std::vector<std::string> model_names;
    std::vector<uint64_t> model_hashes_64;
    std::vector<uint32_t> model_hashes_32;
};

struct ZoneAffinityRule {
    std::string zone_name;
    uint32_t zone_hash = 0;
    std::string explosion_ticker;
    std::string robbery_ticker;
    std::string gang_ticker;
    std::string label;
};

// Coordinate bounding-box fallback for Leonida districts when runtime RPF zone hashes
// are absent or unmapped (aligned to binary-verified GTA VI 1.0.2.1 Leonida map bounds).
struct RegionAffinityRule {
    std::string id;
    std::string label;
    float min_x = 0.0f;
    float max_x = 0.0f;
    float min_y = 0.0f;
    float max_y = 0.0f;
    std::string explosion_ticker;
    std::string robbery_ticker;
    std::string gang_ticker;
};

struct PoiAnchor {
    std::string id;
    std::string label;
    std::string ticker;
    std::string kind;
    Vec3 pos{};
    float radius_m = 90.0f;
    double severity_mult = 1.0;
};

struct MacroDeltaRule {
    std::string symbol;
    double delta = 0.0;
};

struct MacroEventRules {
    int32_t pursuit_wanted_stars_min = 3;
    double pursuit_duration_real_seconds = 18.0;
    std::vector<MacroDeltaRule> pursuit_boost;
    std::vector<MacroDeltaRule> pursuit_hurt;

    double storm_duration_real_seconds = 30.0;
    std::vector<MacroDeltaRule> storm_hurt;
    std::vector<MacroDeltaRule> storm_boost;

    std::string fallback_explosion_ticker = "ESP";
    std::string fallback_robbery_ticker = "PAWN";
};

struct SimulationConfig {
    double tick_interval_real_seconds = 2.0;
    int32_t max_catchup_game_minutes = 720;
    uint64_t rng_seed = 0;
    double annualized_game_days = 30.0;
    double risk_free_rate = 0.04;
    double market_factor_vol = 0.0042;
    double sector_factor_vol = 0.0036;
    double regime_switch_prob_per_hour = 0.035;
    double panic_overshoot_multiplier = 1.38;
    double iv_drop_leverage = 2.4;
    double iv_decay_half_life_game_hours = 10.0;
    double min_operational_health = 0.28;
    double shock_diminishing_exponent = 0.65;
    int32_t max_propagation_hops = 2;
    bool ambient_catalysts_enabled = true;
    double ambient_catalyst_interval_game_hours = 1.5;
};

struct OptionsConfig {
    int32_t contract_multiplier = 100;
    bool enable_phase2_writing = true;
    double min_option_price_per_share = 0.05;
    double base_half_spread_pct = 0.015;
    double iv_spread_scaling = 0.03;
    double otm_put_skew = 0.18;
    double otm_call_skew = 0.10;
    double large_order_slippage_factor = 0.04;
    double unusual_flow_notional_usd = 1500.0;
    int32_t max_open_option_positions = 24;
    int32_t max_open_share_positions = 64;
    std::vector<double> expiry_hours = {6.0, 24.0, 72.0, 168.0};
};

struct WorldEventConfig {
    double poll_interval_real_seconds = 0.35;
    double rumor_lead_real_seconds = 4.0;
    double default_news_delay_real_seconds = 15.0;
    double min_news_delay_real_seconds = 8.0;
    double max_news_delay_real_seconds = 40.0;
    double per_ticker_shock_cooldown_real_seconds = 28.0;
    int32_t max_active_shocks = 32;
    int64_t wallet_robbery_min_gain_usd = 120;
    float explosion_scan_radius_m = 95.0f;
    float vehicle_scan_radius_m = 140.0f;
    float poi_match_radius_m = 95.0f;
    bool log_world_catalysts = false;
};

struct InsiderFibConfig {
    bool enabled = true;
    double pre_event_lookback_game_hours = 6.0;
    double heat_decay_per_game_hour = 3.5;
    double heat_watchlist_threshold = 40.0;
    double heat_scrutiny_threshold = 70.0;
    double heat_raid_threshold = 92.0;
    double heat_scrutiny_extra_spread_pct = 0.015;
    double heat_scrutiny_same_ticker_dampen = 0.65;
    bool fib_heat_wanted_enabled = false;
    int32_t fib_raid_wanted_stars = 2;
    bool fib_sms_and_calls_enabled = true;
    double fib_disgorgement_pct = 0.08;
    double fib_clean_trade_heat_relief = 5.0;
    double fib_raid_cooldown_real_seconds = 120.0;
    bool allow_debug_hotkeys = false;
};

struct SettlementConfig {
    bool use_buckme_bank = true;
    double starting_offline_cash_usd = 25000.0;
    double autosave_interval_real_seconds = 20.0;
    bool export_ui_snapshot_json = false;
    double ui_snapshot_export_interval_seconds = 0.5;
};

struct HotReloadConfig {
    bool enabled = true;
    double check_interval_real_seconds = 2.0;
};

struct NotificationsConfig {
    bool live_hud_widget_enabled = false;
    int32_t sms_digest_interval_minutes = 0; // 0 = off (silent); 1..1440 = periodic broker SMS text
    bool native_phone_hud_enabled = false;
    bool play_phone_sound = true;
    uint32_t duration_ms = 3200;
    double min_interval_real_seconds = 5.0;
    bool notify_breaking = true;
    bool notify_rival_and_supply = false;
    bool notify_unusual_flow = true;
    bool notify_recovery = true;
    bool notify_fib_watch = true;
    bool notify_trade_fills = true;
    bool mirror_to_vise_social = false;
};

struct Phone3DConfig {
    bool in_hand_rendering_enabled = true;
    bool d3d12_probe_enabled = false;
};

struct EngineConfig {
    SimulationConfig sim;
    OptionsConfig options;
    WorldEventConfig world;
    InsiderFibConfig insider;
    SettlementConfig settlement;
    HotReloadConfig hot_reload;
    NotificationsConfig notifications;
    Phone3DConfig phone_3d;
};

struct MarketCatalog {
    std::vector<std::string> sectors;
    std::vector<TickerDefinition> tickers;
    std::unordered_map<std::string, TickerId> symbol_to_id;

    [[nodiscard]] TickerId find_id(std::string_view sym) const noexcept;
    [[nodiscard]] const TickerDefinition* find(std::string_view sym) const noexcept;
    [[nodiscard]] const TickerDefinition* by_id(TickerId id) const noexcept;
};

struct WorldCatalystCatalog {
    std::vector<VehicleCatalystGroup> vehicle_groups;
    std::vector<ZoneAffinityRule> zone_affinities;
    std::vector<RegionAffinityRule> region_affinities;
    std::vector<PoiAnchor> poi_anchors;
    MacroEventRules macro;

    // Fast model hash -> group index lookup built during load.
    // Primary: GTA VI 1.0.2.1 64-bit MM3-64 hash; secondary: legacy 32-bit JOAAT32 fallback.
    std::unordered_map<uint64_t, size_t> model64_to_group;
    std::unordered_map<uint32_t, size_t> model32_to_group;
    std::unordered_map<uint32_t, size_t> zone_hash_to_rule;
};

struct LoadedBundle {
    EngineConfig config;
    MarketCatalog market;
    WorldCatalystCatalog catalysts;
};

// Loads config/hoodwink.json, config/market_catalog.json, config/world_catalysts.json.
// Falls back cleanly to built-in curated defaults when any file is absent.
LoadedBundle load_config_bundle(const std::filesystem::path& config_dir,
                                std::vector<std::string>* warnings = nullptr);

// Built-in fallback defaults so tests & zero-config deployments always work.
EngineConfig default_engine_config();
MarketCatalog default_market_catalog();
WorldCatalystCatalog default_world_catalyst_catalog();

} // namespace hoodwink
