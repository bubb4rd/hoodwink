#pragma once

#include "hoodwink/insider_engine.hpp"
#include "hoodwink/market_engine.hpp"
#include "hoodwink/portfolio_engine.hpp"

#include <filesystem>
#include <string>

namespace hoodwink {

struct OnboardingPersistedState {
    bool completed = false;
    std::string hustle;
    std::string tip_symbol;
    double bank_fingerprint_usd = -1.0;

    // Optional in-game notification preference overrides (-1 = defer to config/hoodwink.json)
    int32_t sms_digest_interval_minutes = -1;
    int32_t live_hud_widget_override = -1;     // -1=unset, 0=off, 1=on
    int32_t native_phone_hud_override = -1;    // -1=unset, 0=off, 1=on
    int32_t fib_sms_and_calls_override = -1;   // -1=unset, 0=off, 1=on
    int32_t in_hand_3d_phone_override = -1;    // -1=unset, 0=off, 1=on
    int32_t fib_wanted_override = -1;          // -1=unset, 0=off, 1=on
    int32_t mirror_to_vise_social_override = -1; // -1=unset, 0=off, 1=on
    int32_t play_phone_sound_override = -1;    // -1=unset, 0=off, 1=on
    int32_t last_dividend_week = -1;           // -1=unset (initialized from loaded game clock)
};

// Atomic JSON persistence for Hoodwink state (portfolio, options, realized P&L,
// active shocks, ticker states, FIB heat, recent insider trades, onboarding, and X Finance feed).
// Avoids VISE's 16x4 KiB shared story-save ceiling while keeping saves human-inspectable.
class PersistenceManager {
public:
    static constexpr int32_t kSaveSchemaVersion = 3;

    static bool save_state(const std::filesystem::path& path,
                           const MarketEngine& market,
                           const PortfolioEngine& portfolio,
                           const InsiderEngine& insider,
                           std::string* error_out = nullptr,
                           const OnboardingPersistedState* onboarding = nullptr);

    static bool load_state(const std::filesystem::path& path,
                           MarketEngine& market,
                           PortfolioEngine& portfolio,
                           InsiderEngine& insider,
                           std::string* error_out = nullptr,
                           OnboardingPersistedState* onboarding_out = nullptr);
};

} // namespace hoodwink
