#pragma once

#include "hoodwink/config.hpp"
#include "hoodwink/types.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace hoodwink {

// Snapshot of a single nearby vehicle observed from GTA VI's entity pool.
struct ObservedVehicle {
    uint64_t handle_id = 0;
    uint64_t model_hash = 0;
    Vec3 pos{};
    int32_t health = 1000;
    bool is_dead = false;
    bool is_on_fire = false;
    bool player_driving = false;
    bool had_npc_driver = false;
    float engine_health = 1.0f; // normalized GTA VI 1.0.2.1 [0..1]
    bool is_driveable = true;
    bool player_jacking = false;
};

// Snapshot of a single nearby NPC ped observed from GTA VI's ped pool.
struct ObservedPed {
    uint64_t handle_id = 0;
    Vec3 pos{};
    int32_t health = 100;
    bool is_dead = false;
    bool is_armed = false;
    bool is_shooting = false;
};

// Pure-data world observation passed into WorldEventDetector on every poll tick.
// Platform-independent so the entire GTA event-detection pipeline is 100% unit-testable offline!
struct WorldObservation {
    double real_seconds = 0.0;
    double game_minutes = 0.0;
    bool game_ready = false;
    bool in_mission_or_cutscene = false;
    bool game_paused = false;

    // Active GTA VI story/contact mission metadata (empty when in free roam).
    uint32_t active_mission_node = 0;
    std::string active_mission_id;
    std::string active_mission_title;

    uint32_t protagonist_hash = 0;
    bool character_swap_active = false;

    Vec3 player_pos{};
    uint32_t current_zone_hash = 0;
    int32_t wanted_level = 0;
    int32_t law_pursuers = 0;
    bool law_incident_active = false;
    bool witnesses_active = false;
    bool player_shooting = false;
    bool player_dead = false;
    bool player_arrested = false;
    bool player_in_vehicle = false;
    bool player_jacking = false;

    int64_t wallet_cash_usd = 0;
    bool wallet_valid = false;

    // Active explosion & fire sensors near player
    bool explosion_near_player = false;
    int32_t fires_near_player = 0;

    // Weather state (JOAAT32 hashes: THUNDER=0xB677829F, HAIL=0x75A9E268, RAIN=0x54A69840)
    uint32_t weather_hash = 0;
    bool is_night_time = false;

    // Nearby vehicles & NPC peds observed from entity pools
    std::vector<ObservedVehicle> nearby_vehicles;
    std::vector<ObservedPed> nearby_peds;
};

// Detected, attributed gameplay catalyst ready for MarketEngine::schedule_catalyst_shock.
struct DetectedCatalyst {
    TickerId ticker = kInvalidTicker;
    TickerId secondary_ticker = kInvalidTicker;
    CatalystKind kind = CatalystKind::Explosion;
    double signed_return_impact = 0.0; // negative for sabotage/crash, positive for boost
    double secondary_impact = 0.0;
    double news_delay_seconds = 20.0;
    bool player_caused = true;
    std::string label;
};

class WorldEventDetector {
public:
    WorldEventDetector() = default;

    void initialize(const EngineConfig& config,
                    const MarketCatalog& market,
                    const WorldCatalystCatalog& catalysts);
    void update_config(const EngineConfig& config,
                       const MarketCatalog& market,
                       const WorldCatalystCatalog& catalysts);

    void reset() noexcept;

    // Consumes one WorldObservation frame and emits any newly detected catalysts.
    std::vector<DetectedCatalyst> process(const WorldObservation& obs);

    // Live nearby corporate facility & district/turf radar + closest facility lookup for GPS routing.
    [[nodiscard]] NearbyPoiInfo nearest_poi_info() const { return last_nearby_poi_; }
    [[nodiscard]] const std::vector<PoiAnchor>& poi_anchors() const noexcept { return catalysts_.poi_anchors; }
    [[nodiscard]] std::optional<PoiAnchor> find_poi_by_id(std::string_view poi_id) const;
    [[nodiscard]] std::optional<PoiAnchor> find_nearest_poi_for_symbol(std::string_view sym,
                                                                       const Vec3& from_pos) const;
    [[nodiscard]] std::optional<PoiAnchor> find_nearest_route_poi_for_symbol(std::string_view sym,
                                                                             const Vec3& from_pos) const;

    // Drains structured playtest diagnostic lines (attributed catalysts & unmapped vehicle hashes).
    [[nodiscard]] std::vector<std::string> drain_diagnostic_logs();

private:
    struct TrackedVehicleState {
        uint64_t model_hash = 0;
        bool was_alive = true;
        bool started_driveable = true;
        bool was_player_driving = false;
        bool had_npc_driver = false;
        bool wreck_reported = false;
        bool hijack_reported = false;
        double last_seen_real_sec = 0.0;
    };

    struct TrackedPedState {
        bool was_alive = true;
        bool was_armed = false;
        bool was_shooting = false;
        bool death_reported = false;
        double last_seen_real_sec = 0.0;
    };

    struct VehicleAttribution {
        TickerId ticker = kInvalidTicker;
        const PoiAnchor* matched_poi = nullptr;
        const RegionAffinityRule* matched_region = nullptr;
        const ZoneAffinityRule* matched_zone = nullptr;
    };

    const PoiAnchor* find_nearest_poi(const Vec3& pos) const noexcept;
    const PoiAnchor* find_nearest_poi_for_kinds(const Vec3& pos,
                                                const std::vector<std::string>& kinds) const noexcept;
    const ZoneAffinityRule* find_zone_rule(uint32_t zone_hash) const noexcept;
    const RegionAffinityRule* find_region_rule(const Vec3& pos) const noexcept;
    const VehicleCatalystGroup* find_vehicle_group(uint64_t model_hash) const noexcept;
    VehicleAttribution resolve_vehicle_attribution(const VehicleCatalystGroup& grp,
                                                   const ObservedVehicle& veh,
                                                   const WorldObservation& obs) const noexcept;
    TickerId resolve_safe_secondary(TickerId primary_tid,
                                    std::string_view sec_sym,
                                    double secondary_impact) const noexcept;
    TickerId resolve_ticker(std::string_view sym) const noexcept;

    EngineConfig config_{};
    MarketCatalog market_{};
    WorldCatalystCatalog catalysts_{};

    bool has_prev_obs_ = false;
    bool has_wallet_baseline_ = false;
    bool prev_fire_active_ = false;
    bool prev_in_mission_ = false;
    uint32_t last_mission_node_ = 0;
    std::string last_mission_id_;
    std::string last_mission_title_;
    double last_mission_spillover_sec_ = -999.0;
    uint32_t prev_protagonist_hash_ = 0;
    int64_t prev_wallet_cash_ = 0;
    int32_t prev_wanted_level_ = 0;
    double last_explosion_emit_sec_ = -999.0;
    double last_fire_emit_sec_ = -999.0;
    double last_vehicle_wreck_real_sec_ = -999.0;
    double last_pileup_emit_sec_ = -999.0;
    double last_shootout_emit_sec_ = -999.0;
    double last_robbery_emit_sec_ = -999.0;
    double last_patronage_emit_sec_ = -999.0;
    double pursuit_accum_sec_ = 0.0;
    double last_pursuit_emit_sec_ = -999.0;
    double local_pursuit_accum_sec_ = 0.0;
    double last_local_pursuit_emit_sec_ = -999.0;
    double storm_accum_sec_ = 0.0;
    double last_storm_emit_sec_ = -999.0;
    double mild_weather_accum_sec_ = 0.0;
    double last_mild_weather_emit_sec_ = -999.0;
    double last_player_shot_real_sec_ = -999.0;
    double last_obs_real_sec_ = 0.0;
    std::vector<double> recent_civilian_wrecks_;
    std::vector<double> recent_armed_kills_;
    std::vector<double> recent_total_kills_;
    Vec3 last_combat_kill_pos_{};
    bool has_last_combat_kill_pos_ = false;
    std::vector<double> recent_fuel_port_hits_;
    std::vector<double> recent_gang_hits_;
    double last_fuel_crunch_sec_ = -999.0;
    double last_turf_war_sec_ = -999.0;
    NearbyPoiInfo last_nearby_poi_{};
    std::vector<std::string> diagnostic_logs_;

    std::unordered_map<uint64_t, TrackedVehicleState> tracked_vehicles_;
    std::unordered_map<uint64_t, TrackedPedState> tracked_peds_;
};

} // namespace hoodwink
