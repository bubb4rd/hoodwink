#pragma once

#include "hoodwink/config.hpp"
#include "hoodwink/types.hpp"

#include <vector>

namespace hoodwink {

struct OptionPricingInputs {
    double spot = 50.0;
    double strike = 50.0;
    double hours_to_expiry = 24.0;
    double base_iv = 0.35;
    double risk_free_rate = 0.04;
    double annualized_game_days = 30.0;
    double extra_spread_pct = 0.0; // e.g., from FIB scrutiny
    OptionKind kind = OptionKind::Call;
    int32_t multiplier = 100;
};

// Standard normal PDF / CDF.
[[nodiscard]] double normal_pdf(double x) noexcept;
[[nodiscard]] double normal_cdf(double x) noexcept;

// Computes strike-skewed Implied Volatility (realistic OTM put/call smile).
[[nodiscard]] double compute_skewed_iv(double spot,
                                       double strike,
                                       double base_iv,
                                       OptionKind kind,
                                       const OptionsConfig& cfg) noexcept;

// Black-Scholes-Merton pricing + Greeks + bid/ask/breakeven quote.
[[nodiscard]] OptionQuote price_option(const OptionPricingInputs& in,
                                       const OptionsConfig& cfg,
                                       TickerId ticker = kInvalidTicker,
                                       double expiry_game_minutes = 0.0) noexcept;

// Generates a clean Robinhood-style vertical strike ladder centered around spot.
[[nodiscard]] std::vector<double> generate_strike_ladder(double spot,
                                                         int32_t half_count = 4);

// Computes soft liquidity slippage % for an order notional vs ticker liquidity.
[[nodiscard]] double compute_liquidity_slippage(double notional_usd,
                                                double ticker_liquidity_usd,
                                                double slippage_factor) noexcept;

// Computes intrinsic cash settlement value per contract at expiration.
[[nodiscard]] double intrinsic_settlement_per_contract(double spot,
                                                       double strike,
                                                       OptionKind kind,
                                                       int32_t multiplier) noexcept;

} // namespace hoodwink
