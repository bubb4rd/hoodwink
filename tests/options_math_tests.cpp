#include "hoodwink/options_math.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {

int g_failures = 0;

void expect(bool cond, const char* msg)
{
    if (!cond) {
        std::fprintf(stderr, "[FAIL] %s\n", msg);
        ++g_failures;
    }
}

void test_put_call_parity_and_greeks()
{
    hoodwink::OptionsConfig cfg;
    cfg.otm_put_skew = 0.0;
    cfg.otm_call_skew = 0.0;

    hoodwink::OptionPricingInputs call_in;
    call_in.spot = 100.0;
    call_in.strike = 100.0;
    call_in.hours_to_expiry = 72.0; // 3 game days
    call_in.base_iv = 0.40;
    call_in.risk_free_rate = 0.04;
    call_in.annualized_game_days = 30.0;
    call_in.kind = hoodwink::OptionKind::Call;
    call_in.multiplier = 100;

    auto put_in = call_in;
    put_in.kind = hoodwink::OptionKind::Put;

    const auto cq = hoodwink::price_option(call_in, cfg);
    const auto pq = hoodwink::price_option(put_in, cfg);

    // Put-Call Parity: C - P = S - K * exp(-rT)
    const double T = (72.0 / 24.0) / 30.0;
    const double lhs = cq.mid_per_share - pq.mid_per_share;
    const double rhs = call_in.spot - call_in.strike * std::exp(-call_in.risk_free_rate * T);
    expect(std::abs(lhs - rhs) < 1e-4, "put-call parity holds within 1e-4");

    // Greeks sanity
    expect(cq.greeks.delta > 0.45 && cq.greeks.delta < 0.65, "ATM call delta near 0.5");
    expect(pq.greeks.delta < -0.35 && pq.greeks.delta > -0.55, "ATM put delta near -0.5");
    expect(std::abs((cq.greeks.delta - pq.greeks.delta) - 1.0) < 1e-4, "call delta - put delta == 1");
    expect(cq.greeks.gamma > 0.0 && std::abs(cq.greeks.gamma - pq.greeks.gamma) < 1e-5, "positive symmetric gamma");
    expect(cq.greeks.vega > 0.0 && std::abs(cq.greeks.vega - pq.greeks.vega) < 1e-5, "positive symmetric vega");
    expect(cq.greeks.theta < 0.0, "call theta decays with time");

    // Finite-difference delta check
    auto up_in = call_in;
    up_in.spot += 0.05;
    auto dn_in = call_in;
    dn_in.spot -= 0.05;
    const double fd_delta = (hoodwink::price_option(up_in, cfg).mid_per_share -
                             hoodwink::price_option(dn_in, cfg).mid_per_share) / 0.10;
    expect(std::abs(fd_delta - cq.greeks.delta) < 1e-3, "finite-difference call delta matches analytic");
}

void test_insider_otm_put_payoff_with_iv_spike()
{
    hoodwink::OptionsConfig cfg;

    // Pre-sabotage calm OTM Put on $RON ($48.20 spot, $44 Put, 24H, 36% IV)
    hoodwink::OptionPricingInputs pre;
    pre.spot = 48.20;
    pre.strike = 44.0;
    pre.hours_to_expiry = 24.0;
    pre.base_iv = 0.36;
    pre.kind = hoodwink::OptionKind::Put;
    const auto q_pre = hoodwink::price_option(pre, cfg);

    // Post-sabotage crash (-15% drop to $40.97 + IV spike to 85%)
    auto post = pre;
    post.spot = 40.97;
    post.base_iv = 0.85;
    post.hours_to_expiry = 23.0;
    const auto q_post = hoodwink::price_option(post, cfg);

    const double multiple = q_post.contract_bid / q_pre.contract_ask;
    expect(multiple >= 3.0, "pre-crime OTM put achieves >= 3x return on -15% crash + IV surge");
    expect(q_pre.effective_iv > pre.base_iv, "OTM put receives crash skew");
}

void test_strike_ladder_slippage_and_settlement()
{
    const auto ladder = hoodwink::generate_strike_ladder(48.20, 3);
    expect(ladder.size() == 7, "strike ladder generates 2*half+1 strikes");
    expect(ladder[3] == 48.0, "strike ladder centers on nearest clean $2 increment");

    const double small_slip = hoodwink::compute_liquidity_slippage(500.0, 200000.0, 0.04);
    const double whale_slip = hoodwink::compute_liquidity_slippage(150000.0, 200000.0, 0.04);
    expect(whale_slip > small_slip * 10.0, "whale orders incur meaningfully higher slippage");

    expect(hoodwink::intrinsic_settlement_per_contract(40.0, 46.0, hoodwink::OptionKind::Put, 100) == 600.0,
           "ITM put settles at exact intrinsic * multiplier");
    expect(hoodwink::intrinsic_settlement_per_contract(50.0, 46.0, hoodwink::OptionKind::Put, 100) == 0.0,
           "OTM put settles to zero");
}

} // namespace

int main()
{
    test_put_call_parity_and_greeks();
    test_insider_otm_put_payoff_with_iv_spike();
    test_strike_ladder_slippage_and_settlement();
    if (g_failures > 0) {
        std::fprintf(stderr, "options_math_tests: %d failure(s)\n", g_failures);
        return EXIT_FAILURE;
    }
    std::printf("options_math_tests: ALL PASSED\n");
    return EXIT_SUCCESS;
}
