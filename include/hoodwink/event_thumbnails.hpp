#pragma once

#include "hoodwink/types.hpp"

#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>

namespace hoodwink {

// 3-tier event thumbnail resolver backed by `config/event_thumbnails.json`.
// Resolves:
//   1) ticker_event    ("RON:Explosion", with day/night clock routing)
//   2) poi_kind_event  ("gas_station:Fire")
//   3) catalyst_kind   ("PursuitChaos")
//   4) default         ("weazel_news_van.jpg")
// Returns a normalized LogoAtlas key ("EVT_<UPPER_STEM>"), e.g. "EVT_RON_DEPOT_BLAST".
class EventThumbnailCatalog {
public:
    struct DayNightPair {
        std::string day_key;
        std::string night_key;
    };

    EventThumbnailCatalog() = default;

    // Loads `config/event_thumbnails.json`. Returns true if parsed cleanly.
    bool load_from_file(const std::filesystem::path& path);

    [[nodiscard]] bool loaded() const noexcept { return loaded_; }
    [[nodiscard]] size_t rule_count() const noexcept {
        return ticker_event_.size() + poi_kind_event_.size() + catalyst_kind_.size();
    }

    [[nodiscard]] bool is_night_hour(double game_minutes) const noexcept;

    // Resolves the best LogoAtlas key ("EVT_...") for a live market catalyst / feed item.
    [[nodiscard]] std::string resolve_key(std::string_view symbol,
                                          CatalystKind kind,
                                          std::string_view poi_kind,
                                          double game_minutes,
                                          bool positive_move = false) const;

    // Convenience helper for FeedPost items (maps FeedCategory -> appropriate catalyst/FIB/bullish key).
    [[nodiscard]] std::string resolve_for_feed(FeedCategory category,
                                               std::string_view symbol,
                                               double observed_move_pct,
                                               double game_minutes) const;

    // Converts a filename like "ron_depot_blast.jpg" into "EVT_RON_DEPOT_BLAST".
    [[nodiscard]] static std::string filename_to_atlas_key(std::string_view filename);

private:
    static std::string to_upper_ascii(std::string_view s);
    static std::string to_lower_ascii(std::string_view s);
    static std::string catalyst_json_name(CatalystKind kind);
    static const std::string& pick_pair(const DayNightPair& pair, bool night) noexcept;

    bool loaded_ = false;
    int night_start_hour_ = 19;
    int night_end_hour_ = 6;
    std::unordered_map<std::string, DayNightPair> ticker_event_;
    std::unordered_map<std::string, DayNightPair> poi_kind_event_;
    std::unordered_map<std::string, DayNightPair> catalyst_kind_;
    std::string default_key_ = "EVT_WEAZEL_NEWS_VAN";
};

} // namespace hoodwink
