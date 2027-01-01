#include "hoodwink/portfolio_engine.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace hoodwink {

namespace {

constexpr int32_t kMaxShareOrderQty = 1000000;
constexpr int32_t kMaxOptionContracts = 50000;

double round2(double v) noexcept
{
    return std::round(v * 100.0) / 100.0;
}

struct ShareBuyQuote {
    double price;
    double slippage;
};

ShareBuyQuote quote_share_buy(double spot, int32_t quantity, double liquidity,
                             double slippage_factor, double extra_spread_pct) noexcept
{
    const double slip = compute_liquidity_slippage(spot * quantity, liquidity, slippage_factor);
    return {round2(spot * (1.0 + slip + std::max(0.0, extra_spread_pct * 0.25))), slip};
}

} // namespace

bool OfflineBankAdapter::debit(int64_t whole_dollars, std::string* error_out)
{
    if (whole_dollars < 0) {
        if (error_out)
            *error_out = "invalid negative debit";
        return false;
    }
    if (whole_dollars == 0)
        return true;
    if (balance_ + 1e-6 < static_cast<double>(whole_dollars)) {
        if (error_out)
            *error_out = "insufficient funds";
        return false;
    }
    balance_ -= static_cast<double>(whole_dollars);
    return true;
}

bool OfflineBankAdapter::credit(int64_t whole_dollars, std::string* error_out)
{
    if (whole_dollars < 0) {
        if (error_out)
            *error_out = "invalid negative credit";
        return false;
    }
    balance_ += static_cast<double>(whole_dollars);
    return true;
}

void PortfolioEngine::initialize(const EngineConfig& config, IBankAdapter* bank)
{
    config_ = config;
    bank_ = bank;
    shares_.clear();
    options_.clear();
    pending_orders_.clear();
    history_.clear();
    equity_history_.clear();
    realized_pnl_total_ = 0.0;
    carry_cents_ = 0.0;
    pending_credit_usd_ = 0.0;
    last_equity_sample_min_ = -9999.0;
    next_id_ = 1;
}

void PortfolioEngine::update_config(const EngineConfig& config)
{
    config_ = config;
}

bool PortfolioEngine::debit_with_carry(double exact_dollars, std::string* error_out)
{
    if (exact_dollars <= 0.0)
        return true;

    // Draw from deferred BuckMe credits FIRST, then sub-dollar carry, then live BuckMe bank.
    // Do not mutate pending_credit_usd_ / carry_cents_ unless the entire debit succeeds.
    double remaining = exact_dollars;
    const double use_pending = std::min(std::max(0.0, pending_credit_usd_), remaining);
    remaining = round2(remaining - use_pending);

    const double use_carry = std::min(std::max(0.0, carry_cents_), remaining);
    remaining = round2(remaining - use_carry);

    if (remaining <= 1e-9) {
        pending_credit_usd_ = std::max(0.0, round2(pending_credit_usd_ - use_pending));
        carry_cents_ = std::max(0.0, round2(carry_cents_ - use_carry));
        return true;
    }

    if (!bank_ || !bank_->available()) {
        if (error_out)
            *error_out = "BuckMe bank unavailable";
        return false;
    }

    const int64_t whole_debit = static_cast<int64_t>(std::ceil(remaining - 1e-9));
    if (!bank_->debit(whole_debit, error_out)) {
        return false;
    }

    pending_credit_usd_ = std::max(0.0, round2(pending_credit_usd_ - use_pending));
    const double remaining_carry = std::max(0.0, round2(carry_cents_ - use_carry));
    const double change_cents = std::max(0.0, round2(static_cast<double>(whole_debit) - remaining));
    carry_cents_ = round2(remaining_carry + change_cents);
    return true;
}

void PortfolioEngine::credit_with_carry(double exact_dollars)
{
    if (exact_dollars <= 0.0)
        return;

    const double total = exact_dollars + carry_cents_;
    const int64_t whole = static_cast<int64_t>(std::floor(total + 1e-9));
    const double rem = round2(total - static_cast<double>(whole));
    carry_cents_ = std::max(0.0, rem);

    if (whole > 0) {
        int64_t paid = 0;
        if (bank_ && bank_->available()) {
            paid = std::clamp(bank_->credit_up_to(whole), int64_t{0}, whole);
        }
        const int64_t deferred = whole - paid;
        if (deferred > 0) {
            // Bank full or temporarily busy: preserve remaining dollars safely until flush_pending_settlements().
            pending_credit_usd_ = round2(pending_credit_usd_ + static_cast<double>(deferred));
        }
    }
}

bool PortfolioEngine::flush_pending_settlements()
{
    bool changed = false;

    // Normalize any sub-dollar remainder out of pending_credit_usd_ into carry_cents_.
    if (pending_credit_usd_ > 0.0) {
        const double whole_p = std::floor(pending_credit_usd_ + 1e-9);
        const double frac_p = round2(pending_credit_usd_ - whole_p);
        if (frac_p > 1e-6) {
            pending_credit_usd_ = std::max(0.0, round2(whole_p));
            carry_cents_ = round2(carry_cents_ + frac_p);
            changed = true;
        }
    }

    if (!bank_ || !bank_->available())
        return changed;

    const int64_t whole_carry = (carry_cents_ >= 1.0 - 1e-9)
                                    ? static_cast<int64_t>(std::floor(carry_cents_ + 1e-9))
                                    : 0;
    const int64_t whole_pending = static_cast<int64_t>(std::floor(pending_credit_usd_ + 1e-9));
    const int64_t total_due = whole_carry + whole_pending;
    if (total_due <= 0)
        return changed;

    // Settle all available BuckMe room in one single transaction (no $50k chunk drips).
    const int64_t paid = std::clamp(bank_->credit_up_to(total_due), int64_t{0}, total_due);
    if (paid > 0) {
        const int64_t from_pending = std::min(paid, whole_pending);
        const int64_t from_carry = paid - from_pending;
        if (from_pending > 0)
            pending_credit_usd_ = std::max(0.0, round2(pending_credit_usd_ - static_cast<double>(from_pending)));
        if (from_carry > 0)
            carry_cents_ = std::max(0.0, round2(carry_cents_ - static_cast<double>(from_carry)));
        return true;
    }

    return changed;
}

double PortfolioEngine::apply_fib_disgorgement_fine(double fine_usd, std::string* error_out)
{
    if (fine_usd <= 0.0)
        return 0.0;

    const double avail = std::max(0.0, round2(cash_available() + pending_credit_usd_));
    if (avail <= 0.0) {
        if (error_out)
            *error_out = "No available cash for FIB disgorgement fine";
        return 0.0;
    }

    double collectible = round2(std::min(fine_usd, avail));
    if (collectible <= 0.0)
        return 0.0;

    if (!debit_with_carry(collectible, error_out)) {
        const double floored = std::floor(collectible);
        if (floored < 1.0 || !debit_with_carry(floored, error_out)) {
            return 0.0;
        }
        collectible = floored;
    }

    realized_pnl_total_ = round2(realized_pnl_total_ - collectible);
    return collectible;
}

double PortfolioEngine::pay_fib_counsel(std::string* error_out)
{
    const double cash = cash_available();
    const double fee = std::round(std::clamp(cash * 0.05, 1500.0, 15000.0));
    if (cash < fee) {
        if (error_out)
            *error_out = "Need at least $1,500 BuckMe cash to retain counsel";
        return 0.0;
    }
    if (!debit_with_carry(fee, error_out))
        return 0.0;
    realized_pnl_total_ = round2(realized_pnl_total_ - fee);
    return fee;
}

void PortfolioEngine::push_history(ClosedTradeRecord rec)
{
    history_.push_front(std::move(rec));
    while (history_.size() > 256)
        history_.pop_back();
}

TradeResult PortfolioEngine::buy_shares(MarketEngine& market,
                                        TickerId ticker,
                                        int32_t quantity,
                                        double extra_spread_pct)
{
    TradeResult res;
    if (quantity <= 0 || quantity > kMaxShareOrderQty) {
        res.error = "Quantity must be between 1 and 1,000,000";
        return res;
    }
    const auto* st = market.state(ticker);
    const auto* def = market.catalog().by_id(ticker);
    if (!st || !def) {
        res.error = "Unknown ticker";
        return res;
    }

    auto it = std::find_if(shares_.begin(), shares_.end(),
                           [ticker](const SharePosition& p) { return p.ticker == ticker; });
    if (it == shares_.end() &&
        static_cast<int32_t>(shares_.size()) >= config_.options.max_open_share_positions) {
        res.error = "Maximum share positions reached";
        return res;
    }
    if (it != shares_.end() &&
        (static_cast<int64_t>(it->quantity) + static_cast<int64_t>(quantity)) > int64_t{10000000}) {
        res.error = "Share position size limit exceeded";
        return res;
    }

    const auto [fill_px, slip] = quote_share_buy(st->price, quantity, def->liquidity_usd,
                                                config_.options.large_order_slippage_factor, extra_spread_pct);
    const double total_cost = round2(fill_px * static_cast<double>(quantity));

    std::string bank_err;
    if (!debit_with_carry(total_cost, &bank_err)) {
        res.error = bank_err.empty() ? "Insufficient BuckMe funds" : bank_err;
        return res;
    }

    if (it != shares_.end()) {
        const double prev_cost = it->avg_cost * static_cast<double>(it->quantity);
        it->quantity += quantity;
        it->avg_cost = round2((prev_cost + total_cost) / static_cast<double>(it->quantity));
    } else {
        SharePosition pos;
        pos.ticker = ticker;
        pos.symbol = def->symbol;
        pos.quantity = quantity;
        pos.avg_cost = fill_px;
        pos.opened_game_minutes = market.game_minutes();
        shares_.push_back(std::move(pos));
    }

    market.record_order_flow(ticker, total_cost, true, false);

    res.ok = true;
    res.filled_quantity = quantity;
    res.cash_delta = -total_cost;
    res.fill_price = fill_px;
    res.slippage_pct = slip * 100.0;
    return res;
}

TradeResult PortfolioEngine::sell_shares(MarketEngine& market,
                                         TickerId ticker,
                                         int32_t quantity,
                                         double extra_spread_pct)
{
    TradeResult res;
    if (quantity < 0 || quantity > kMaxShareOrderQty) {
        res.error = "Quantity must be between 0 (all) and 1,000,000";
        return res;
    }
    auto it = std::find_if(shares_.begin(), shares_.end(),
                           [ticker](const SharePosition& p) { return p.ticker == ticker; });
    if (it == shares_.end() || it->quantity <= 0) {
        res.error = "No shares held for ticker";
        return res;
    }
    const auto* st = market.state(ticker);
    const auto* def = market.catalog().by_id(ticker);
    if (!st || !def) {
        res.error = "Unknown ticker";
        return res;
    }

    const int32_t sellable = std::max(0, it->quantity - it->locked_for_calls);
    const int32_t qty = (quantity == 0) ? sellable : std::min(quantity, sellable);
    if (qty <= 0) {
        res.error = "Shares are locked as option collateral";
        return res;
    }

    const double raw_notional = st->price * static_cast<double>(qty);
    const double slip = compute_liquidity_slippage(
        raw_notional, def->liquidity_usd, config_.options.large_order_slippage_factor);
    const double fill_px = std::max(0.01, round2(st->price * (1.0 - slip - std::max(0.0, extra_spread_pct * 0.25))));
    const double proceeds = round2(fill_px * static_cast<double>(qty));
    const double cost_basis = round2(it->avg_cost * static_cast<double>(qty));
    const double pnl = round2(proceeds - cost_basis);

    credit_with_carry(proceeds);
    realized_pnl_total_ = round2(realized_pnl_total_ + pnl);

    ClosedTradeRecord rec;
    rec.id = next_id_++;
    rec.game_minutes = market.game_minutes();
    rec.symbol = def->symbol;
    rec.is_option = false;
    rec.quantity = qty;
    rec.entry_value = cost_basis;
    rec.exit_value = proceeds;
    rec.realized_pnl = pnl;
    rec.reason = "sell";
    push_history(std::move(rec));

    it->quantity -= qty;
    if (it->quantity <= 0) {
        shares_.erase(it);
    }

    market.record_order_flow(ticker, proceeds, false, false);

    res.ok = true;
    res.filled_quantity = qty;
    res.cash_delta = proceeds;
    res.realized_pnl = pnl;
    res.fill_price = fill_px;
    res.slippage_pct = slip * 100.0;
    return res;
}

TradeResult PortfolioEngine::buy_option(MarketEngine& market,
                                        TickerId ticker,
                                        OptionKind kind,
                                        double strike,
                                        double expiry_hours,
                                        int32_t contracts,
                                        double extra_spread_pct)
{
    LongOptionPlan plan;
    auto fill = prepare_long_option(market, ticker, kind, strike, expiry_hours, contracts, extra_spread_pct, plan);
    if (!fill.ok)
        return fill;
    TradeResult failure;
    if (!debit_with_carry(-fill.cash_delta, &failure.error)) {
        if (failure.error.empty())
            failure.error = "Insufficient BuckMe funds for option premium";
        return failure;
    }
    commit_long_option(market, std::move(plan), fill);
    return fill;
}

PortfolioEngine::StraddleResult PortfolioEngine::buy_straddle(
    MarketEngine& market, TickerId ticker, double strike, double expiry_hours,
    int32_t contracts, double extra_spread_pct)
{
    // Both legs use the same pre-trade market. No compensating sale can undo
    // a merged call without also changing its cost basis and expiry.
    LongOptionPlan call_plan, put_plan;
    StraddleResult result;
    auto& combined = result.combined;
    auto call = prepare_long_option(market, ticker, OptionKind::Call, strike, expiry_hours,
                                    contracts, extra_spread_pct, call_plan);
    auto put = prepare_long_option(market, ticker, OptionKind::Put, strike, expiry_hours,
                                   contracts, extra_spread_pct, put_plan);
    if (!call.ok || !put.ok) {
        combined.error = !call.ok ? call.error : put.error;
        return result;
    }
    const size_t slots = options_.size() + (call_plan.position.id == 0) + (put_plan.position.id == 0);
    if (slots > static_cast<size_t>(config_.options.max_open_option_positions)) {
        combined.error = "Maximum open option positions reached";
        return result;
    }
    options_.reserve(slots);
    const double cost = round2(-call.cash_delta - put.cash_delta);
    if (!debit_with_carry(cost, &combined.error)) {
        if (combined.error.empty())
            combined.error = "Insufficient BuckMe funds for both straddle legs";
        return result;
    }
    commit_long_option(market, std::move(call_plan), call);
    commit_long_option(market, std::move(put_plan), put);
    combined.ok = true;
    combined.position_id = call.position_id;
    combined.filled_quantity = contracts;
    combined.fill_price = round2(call.fill_price + put.fill_price);
    combined.cash_delta = -cost;
    result.call = std::move(call);
    result.put = std::move(put);
    return result;
}

TradeResult PortfolioEngine::prepare_long_option(
    const MarketEngine& market, TickerId ticker, OptionKind kind, double strike,
    double expiry_hours, int32_t contracts, double extra_spread_pct, LongOptionPlan& plan) const
{
    TradeResult res;
    if (contracts <= 0 || contracts > kMaxOptionContracts) {
        res.error = "Contract count must be between 1 and 50,000";
        return res;
    }
    if (!std::isfinite(strike) || !std::isfinite(expiry_hours) ||
        strike < 0.50 || strike > 100000.0 || expiry_hours <= 0.0 || expiry_hours > 720.0) {
        res.error = "Invalid strike or expiration";
        return res;
    }
    const auto* st = market.state(ticker);
    const auto* def = market.catalog().by_id(ticker);
    if (!st || !def) {
        res.error = "Unknown ticker";
        return res;
    }

    const int32_t mult = std::max(1, config_.options.contract_multiplier);
    const int64_t shares_equiv = static_cast<int64_t>(contracts) * static_cast<int64_t>(mult);
    if (shares_equiv <= 0 || shares_equiv > std::numeric_limits<int32_t>::max()) {
        res.error = "Contract share count overflow";
        return res;
    }

    const double expiry_min = market.game_minutes() + expiry_hours * 60.0;
    OptionPricingInputs pin;
    pin.spot = st->price;
    pin.strike = strike;
    pin.hours_to_expiry = expiry_hours;
    pin.base_iv = st->current_iv;
    pin.risk_free_rate = config_.sim.risk_free_rate;
    pin.annualized_game_days = config_.sim.annualized_game_days;
    pin.extra_spread_pct = extra_spread_pct;
    pin.kind = kind;
    pin.multiplier = mult;

    const OptionQuote quote = price_option(pin, config_.options, ticker, expiry_min);
    const double raw_notional = quote.contract_ask * static_cast<double>(contracts);
    const double slip = compute_liquidity_slippage(
        raw_notional * 3.0, def->liquidity_usd, config_.options.large_order_slippage_factor);
    const double fill_contract_cost = round2(quote.contract_ask * (1.0 + slip));
    const double total_cost = round2(fill_contract_cost * static_cast<double>(contracts));

    // Merge into an existing identical contract slot if opened within a tight 15m expiry bucket.
    auto existing = std::find_if(
        options_.begin(), options_.end(),
        [&](const OptionPosition& o) {
            return o.ticker == ticker && o.kind == kind && o.side == OptionSide::Long &&
                   std::abs(o.strike - strike) < 0.01 &&
                   std::abs(o.expiry_game_minutes - expiry_min) < 15.0 &&
                   o.multiplier == mult;
        });

    if (existing == options_.end() &&
        static_cast<int32_t>(options_.size()) >= config_.options.max_open_option_positions) {
        res.error = "Maximum open option positions reached";
        return res;
    }
    if (existing != options_.end() &&
        (static_cast<int64_t>(existing->contracts) + static_cast<int64_t>(contracts)) > kMaxOptionContracts) {
        res.error = "Merged contract count exceeds maximum (50,000)";
        return res;
    }

    auto& pos = plan.position;
    if (existing != options_.end()) {
        plan.index = static_cast<size_t>(existing - options_.begin());
        pos = *existing;
        const int32_t prev_contracts = existing->contracts;
        const double prev_cost = existing->avg_entry_contract_cost * static_cast<double>(prev_contracts);
        const double new_total = static_cast<double>(prev_contracts + contracts);
        pos.contracts = prev_contracts + contracts;
        pos.avg_entry_contract_cost = round2((prev_cost + total_cost) / new_total);
        // Weighted average expiry prevents rolling a large stack forward by adding 1 contract.
        pos.expiry_game_minutes =
            (existing->expiry_game_minutes * static_cast<double>(prev_contracts) +
             expiry_min * static_cast<double>(contracts)) /
            new_total;
        pos.entry_iv = (existing->entry_iv * prev_contracts + quote.effective_iv * contracts) / new_total;
        pos.entry_spot = round2((existing->entry_spot * prev_contracts + st->price * contracts) / new_total);
    } else {
        pos.ticker = ticker;
        pos.symbol = def->symbol;
        pos.kind = kind;
        pos.side = OptionSide::Long;
        pos.strike = strike;
        pos.opened_game_minutes = market.game_minutes();
        pos.expiry_game_minutes = expiry_min;
        pos.contracts = contracts;
        pos.multiplier = mult;
        pos.avg_entry_contract_cost = fill_contract_cost;
        pos.entry_iv = quote.effective_iv;
        pos.entry_spot = st->price;
    }

    res.ok = true;
    res.filled_quantity = contracts;
    res.cash_delta = -total_cost;
    res.fill_price = fill_contract_cost;
    res.slippage_pct = slip * 100.0;
    return res;
}

void PortfolioEngine::commit_long_option(MarketEngine& market, LongOptionPlan&& plan, TradeResult& fill)
{
    auto& pos = plan.position;
    market.record_order_flow(pos.ticker, -fill.cash_delta, pos.kind == OptionKind::Call, true);
    if (pos.id == 0) {
        pos.id = next_id_++;
        fill.position_id = pos.id;
        options_.push_back(std::move(pos));
    } else {
        fill.position_id = pos.id;
        options_[plan.index] = std::move(pos);
    }
}

TradeResult PortfolioEngine::write_covered_call(MarketEngine& market,
                                                TickerId ticker,
                                                double strike,
                                                double expiry_hours,
                                                int32_t contracts,
                                                double extra_spread_pct)
{
    TradeResult res;
    if (!config_.options.enable_phase2_writing) {
        res.error = "Phase-2 option writing is disabled in config";
        return res;
    }
    if (contracts <= 0 || contracts > kMaxOptionContracts) {
        res.error = "Contract count must be between 1 and 50,000";
        return res;
    }
    if (!std::isfinite(strike) || !std::isfinite(expiry_hours) ||
        strike < 0.50 || strike > 100000.0 || expiry_hours <= 0.0 || expiry_hours > 720.0) {
        res.error = "Invalid strike or expiration";
        return res;
    }
    const auto* st = market.state(ticker);
    const auto* def = market.catalog().by_id(ticker);
    if (!st || !def) {
        res.error = "Unknown ticker";
        return res;
    }

    const int32_t mult = std::max(1, config_.options.contract_multiplier);
    const int64_t shares_needed = static_cast<int64_t>(contracts) * static_cast<int64_t>(mult);
    if (shares_needed <= 0 || shares_needed > std::numeric_limits<int32_t>::max()) {
        res.error = "Contract share count overflow";
        return res;
    }

    auto share_it = std::find_if(shares_.begin(), shares_.end(),
                                 [ticker](const SharePosition& p) { return p.ticker == ticker; });
    if (share_it == shares_.end() ||
        (static_cast<int64_t>(share_it->quantity) - static_cast<int64_t>(share_it->locked_for_calls)) < shares_needed) {
        res.error = "Insufficient unlocked shares for Covered Call collateral";
        return res;
    }

    const double expiry_min = market.game_minutes() + expiry_hours * 60.0;
    OptionPricingInputs pin;
    pin.spot = st->price;
    pin.strike = strike;
    pin.hours_to_expiry = expiry_hours;
    pin.base_iv = st->current_iv;
    pin.risk_free_rate = config_.sim.risk_free_rate;
    pin.annualized_game_days = config_.sim.annualized_game_days;
    pin.extra_spread_pct = extra_spread_pct;
    pin.kind = OptionKind::Call;
    pin.multiplier = mult;

    const OptionQuote quote = price_option(pin, config_.options, ticker, expiry_min);
    const double raw_notional = quote.contract_bid * static_cast<double>(contracts);
    const double slip = compute_liquidity_slippage(
        raw_notional * 2.5, def->liquidity_usd, config_.options.large_order_slippage_factor);
    const double fill_contract_credit = std::max(
        round2(0.01 * static_cast<double>(mult)),
        round2(quote.contract_bid * (1.0 - slip)));
    const double total_premium = round2(fill_contract_credit * static_cast<double>(contracts));

    auto existing = std::find_if(
        options_.begin(), options_.end(),
        [&](const OptionPosition& o) {
            return o.ticker == ticker && o.kind == OptionKind::Call &&
                   o.side == OptionSide::ShortCovered &&
                   std::abs(o.strike - strike) < 0.01 &&
                   std::abs(o.expiry_game_minutes - expiry_min) < 15.0 &&
                   o.multiplier == mult;
        });

    if (existing == options_.end() &&
        static_cast<int32_t>(options_.size()) >= config_.options.max_open_option_positions) {
        res.error = "Maximum open option positions reached";
        return res;
    }
    if (existing != options_.end() &&
        (static_cast<int64_t>(existing->contracts) + static_cast<int64_t>(contracts)) > kMaxOptionContracts) {
        res.error = "Merged contract count exceeds maximum (50,000)";
        return res;
    }

    // Reserve underlying shares as collateral and credit option premium into BuckMe immediately!
    share_it->locked_for_calls += static_cast<int32_t>(shares_needed);
    credit_with_carry(total_premium);

    uint64_t pos_id = 0;
    if (existing != options_.end()) {
        const int32_t prev_contracts = existing->contracts;
        const double prev_credit = existing->avg_entry_contract_cost * static_cast<double>(prev_contracts);
        const double new_total = static_cast<double>(prev_contracts + contracts);
        existing->contracts = prev_contracts + contracts;
        existing->avg_entry_contract_cost = round2((prev_credit + total_premium) / new_total);
        existing->expiry_game_minutes =
            (existing->expiry_game_minutes * static_cast<double>(prev_contracts) +
             expiry_min * static_cast<double>(contracts)) /
            new_total;
        existing->entry_iv = (existing->entry_iv * static_cast<double>(prev_contracts) +
                              quote.effective_iv * static_cast<double>(contracts)) /
                             new_total;
        existing->entry_spot = round2((existing->entry_spot * static_cast<double>(prev_contracts) +
                                       st->price * static_cast<double>(contracts)) /
                                      new_total);
        pos_id = existing->id;
    } else {
        OptionPosition pos;
        pos.id = next_id_++;
        pos.ticker = ticker;
        pos.symbol = def->symbol;
        pos.kind = OptionKind::Call;
        pos.side = OptionSide::ShortCovered;
        pos.strike = strike;
        pos.opened_game_minutes = market.game_minutes();
        pos.expiry_game_minutes = expiry_min;
        pos.contracts = contracts;
        pos.multiplier = mult;
        pos.avg_entry_contract_cost = fill_contract_credit;
        pos.entry_iv = quote.effective_iv;
        pos.entry_spot = st->price;
        pos.locked_cash_collateral = 0.0;
        pos_id = pos.id;
        options_.push_back(std::move(pos));
    }

    market.record_order_flow(ticker, total_premium, false, true, true);

    res.ok = true;
    res.position_id = pos_id;
    res.filled_quantity = contracts;
    res.cash_delta = total_premium;
    res.fill_price = fill_contract_credit;
    res.slippage_pct = slip * 100.0;
    return res;
}

TradeResult PortfolioEngine::write_cash_secured_put(MarketEngine& market,
                                                    TickerId ticker,
                                                    double strike,
                                                    double expiry_hours,
                                                    int32_t contracts,
                                                    double extra_spread_pct)
{
    TradeResult res;
    if (!config_.options.enable_phase2_writing) {
        res.error = "Phase-2 option writing is disabled in config";
        return res;
    }
    if (contracts <= 0 || contracts > kMaxOptionContracts) {
        res.error = "Contract count must be between 1 and 50,000";
        return res;
    }
    if (!std::isfinite(strike) || !std::isfinite(expiry_hours) ||
        strike < 0.50 || strike > 100000.0 || expiry_hours <= 0.0 || expiry_hours > 720.0) {
        res.error = "Invalid strike or expiration";
        return res;
    }
    const auto* st = market.state(ticker);
    const auto* def = market.catalog().by_id(ticker);
    if (!st || !def) {
        res.error = "Unknown ticker";
        return res;
    }

    const int32_t mult = std::max(1, config_.options.contract_multiplier);
    const int64_t shares_equiv = static_cast<int64_t>(contracts) * static_cast<int64_t>(mult);
    if (shares_equiv <= 0 || shares_equiv > std::numeric_limits<int32_t>::max()) {
        res.error = "Contract share count overflow";
        return res;
    }

    const double expiry_min = market.game_minutes() + expiry_hours * 60.0;

    OptionPricingInputs pin;
    pin.spot = st->price;
    pin.strike = strike;
    pin.hours_to_expiry = expiry_hours;
    pin.base_iv = st->current_iv;
    pin.risk_free_rate = config_.sim.risk_free_rate;
    pin.annualized_game_days = config_.sim.annualized_game_days;
    pin.extra_spread_pct = extra_spread_pct;
    pin.kind = OptionKind::Put;
    pin.multiplier = mult;

    const OptionQuote quote = price_option(pin, config_.options, ticker, expiry_min);
    const double collateral_per_contract = round2(strike * static_cast<double>(mult));
    const double total_collateral = round2(collateral_per_contract * static_cast<double>(contracts));

    const double raw_notional = quote.contract_bid * static_cast<double>(contracts);
    const double slip = compute_liquidity_slippage(
        raw_notional * 2.5, def->liquidity_usd, config_.options.large_order_slippage_factor);
    const double max_sane_credit = round2(collateral_per_contract * 0.95);
    const double fill_contract_credit = std::min(
        max_sane_credit,
        std::max(round2(0.01 * static_cast<double>(mult)),
                 round2(quote.contract_bid * (1.0 - slip))));
    const double total_premium = round2(fill_contract_credit * static_cast<double>(contracts));

    auto existing = std::find_if(
        options_.begin(), options_.end(),
        [&](const OptionPosition& o) {
            return o.ticker == ticker && o.kind == OptionKind::Put &&
                   o.side == OptionSide::ShortCashSecured &&
                   std::abs(o.strike - strike) < 0.01 &&
                   std::abs(o.expiry_game_minutes - expiry_min) < 15.0 &&
                   o.multiplier == mult;
        });

    if (existing == options_.end() &&
        static_cast<int32_t>(options_.size()) >= config_.options.max_open_option_positions) {
        res.error = "Maximum open option positions reached";
        return res;
    }
    if (existing != options_.end() &&
        (static_cast<int64_t>(existing->contracts) + static_cast<int64_t>(contracts)) > kMaxOptionContracts) {
        res.error = "Merged contract count exceeds maximum (50,000)";
        return res;
    }

    // Escrow full strike collateral minus collected upfront premium from BuckMe so the player
    // cannot spend reserved collateral externally in GTA VI while the short put is open.
    const double net_escrow_debit = std::max(0.0, round2(total_collateral - total_premium));
    std::string bank_err;
    if (!debit_with_carry(net_escrow_debit, &bank_err)) {
        res.error = bank_err.empty() ? "Insufficient BuckMe funds for Cash-Secured Put collateral" : bank_err;
        return res;
    }

    uint64_t pos_id = 0;
    if (existing != options_.end()) {
        const int32_t prev_contracts = existing->contracts;
        const double prev_credit = existing->avg_entry_contract_cost * static_cast<double>(prev_contracts);
        const double new_total = static_cast<double>(prev_contracts + contracts);
        existing->contracts = prev_contracts + contracts;
        existing->avg_entry_contract_cost = round2((prev_credit + total_premium) / new_total);
        existing->expiry_game_minutes =
            (existing->expiry_game_minutes * static_cast<double>(prev_contracts) +
             expiry_min * static_cast<double>(contracts)) /
            new_total;
        existing->entry_iv = (existing->entry_iv * static_cast<double>(prev_contracts) +
                              quote.effective_iv * static_cast<double>(contracts)) /
                             new_total;
        existing->entry_spot = round2((existing->entry_spot * static_cast<double>(prev_contracts) +
                                       st->price * static_cast<double>(contracts)) /
                                      new_total);
        existing->locked_cash_collateral = round2(existing->locked_cash_collateral + total_collateral);
        pos_id = existing->id;
    } else {
        OptionPosition pos;
        pos.id = next_id_++;
        pos.ticker = ticker;
        pos.symbol = def->symbol;
        pos.kind = OptionKind::Put;
        pos.side = OptionSide::ShortCashSecured;
        pos.strike = strike;
        pos.opened_game_minutes = market.game_minutes();
        pos.expiry_game_minutes = expiry_min;
        pos.contracts = contracts;
        pos.multiplier = mult;
        pos.avg_entry_contract_cost = fill_contract_credit;
        pos.entry_iv = quote.effective_iv;
        pos.entry_spot = st->price;
        pos.locked_cash_collateral = total_collateral;
        pos_id = pos.id;
        options_.push_back(std::move(pos));
    }

    market.record_order_flow(ticker, total_premium, true, true, true);

    res.ok = true;
    res.position_id = pos_id;
    res.filled_quantity = contracts;
    res.cash_delta = -net_escrow_debit;
    res.fill_price = fill_contract_credit;
    res.slippage_pct = slip * 100.0;
    return res;
}

TradeResult PortfolioEngine::close_option(MarketEngine& market,
                                          uint64_t position_id,
                                          int32_t contracts_to_close,
                                          double extra_spread_pct)
{
    TradeResult res;
    if (contracts_to_close < 0 || contracts_to_close > kMaxOptionContracts) {
        res.error = "Invalid contract quantity";
        return res;
    }
    auto it = std::find_if(options_.begin(), options_.end(),
                           [position_id](const OptionPosition& o) { return o.id == position_id; });
    if (it == options_.end()) {
        res.error = "Option position not found";
        return res;
    }

    const int32_t qty = (contracts_to_close == 0) ? it->contracts
                                                  : std::min(contracts_to_close, it->contracts);
    if (qty <= 0) {
        res.error = "Invalid contract quantity";
        return res;
    }

    const PositionValuation val = value_option(*it, market, extra_spread_pct);
    const auto* def = market.catalog().by_id(it->ticker);
    const TickerId tid = it->ticker;
    const OptionKind kind = it->kind;
    const OptionSide side = it->side;

    if (!is_short_option(side)) {
        // Phase-1 Long Option: Sell-to-Close at bid
        const double raw_proceeds = val.live_quote.contract_bid * static_cast<double>(qty);
        const double slip = def ? compute_liquidity_slippage(
                                      raw_proceeds * 2.0, def->liquidity_usd,
                                      config_.options.large_order_slippage_factor)
                                : 0.0;
        const double exit_per_contract = std::max(0.01, round2(val.live_quote.contract_bid * (1.0 - slip)));
        const double proceeds = round2(exit_per_contract * static_cast<double>(qty));
        const double entry_cost = round2(it->avg_entry_contract_cost * static_cast<double>(qty));
        const double pnl = round2(proceeds - entry_cost);

        credit_with_carry(proceeds);
        realized_pnl_total_ = round2(realized_pnl_total_ + pnl);

        ClosedTradeRecord rec;
        rec.id = next_id_++;
        rec.source_position_id = position_id;
        rec.game_minutes = market.game_minutes();
        rec.symbol = it->symbol;
        rec.is_option = true;
        rec.option_kind = kind;
        rec.option_side = side;
        rec.strike = it->strike;
        rec.quantity = qty;
        rec.entry_value = entry_cost;
        rec.exit_value = proceeds;
        rec.realized_pnl = pnl;
        rec.reason = "sell_to_close";
        push_history(std::move(rec));

        it->contracts -= qty;
        if (it->contracts <= 0) {
            options_.erase(it);
        }

        market.record_order_flow(tid, proceeds, kind == OptionKind::Put, true, true);

        res.ok = true;
        res.position_id = position_id;
        res.filled_quantity = qty;
        res.cash_delta = proceeds;
        res.realized_pnl = pnl;
        res.fill_price = exit_per_contract;
        res.slippage_pct = slip * 100.0;
        return res;
    }

    // Phase-2 Short Option (Covered Call / Cash-Secured Put): Buy-to-Close at ask!
    const int32_t mult = std::max(1, it->multiplier);
    const double raw_buyback = val.live_quote.contract_ask * static_cast<double>(qty);
    const double slip = def ? compute_liquidity_slippage(
                                  raw_buyback * 2.0, def->liquidity_usd,
                                  config_.options.large_order_slippage_factor)
                            : 0.0;
    double exit_per_contract = std::max(0.01, round2(val.live_quote.contract_ask * (1.0 + slip)));
    if (side == OptionSide::ShortCashSecured) {
        // Enforce Put buyback ceiling <= strike * multiplier so slippage can never exceed 100% cash collateral.
        const double effective_ask_per_share = std::min(val.live_quote.ask_per_share * (1.0 + slip), it->strike);
        const double max_contract_buyback = round2(it->strike * static_cast<double>(mult));
        exit_per_contract = std::max(
            0.01,
            std::min(max_contract_buyback, round2(effective_ask_per_share * static_cast<double>(mult))));
    }
    const double buyback_cost = round2(exit_per_contract * static_cast<double>(qty));
    const double entry_credit = round2(it->avg_entry_contract_cost * static_cast<double>(qty));
    const double pnl = round2(entry_credit - buyback_cost);

    double cash_delta = 0.0;
    if (side == OptionSide::ShortCovered) {
        std::string bank_err;
        if (!debit_with_carry(buyback_cost, &bank_err)) {
            res.error = bank_err.empty() ? "Insufficient BuckMe funds to Buy-to-Close Covered Call" : bank_err;
            return res;
        }
        cash_delta = -buyback_cost;

        // Release reserved shares on underlying SharePosition.
        auto share_it = std::find_if(shares_.begin(), shares_.end(),
                                     [tid](const SharePosition& p) { return p.ticker == tid; });
        if (share_it != shares_.end()) {
            const int64_t unlock_shares = static_cast<int64_t>(qty) * static_cast<int64_t>(mult);
            share_it->locked_for_calls = static_cast<int32_t>(
                std::max<int64_t>(0, static_cast<int64_t>(share_it->locked_for_calls) - unlock_shares));
        }
    } else {
        // ShortCashSecured: release proportional cash collateral net of buyback cost.
        const double released_collateral =
            (qty >= it->contracts)
                ? it->locked_cash_collateral
                : std::min(it->locked_cash_collateral,
                           round2(it->locked_cash_collateral *
                                  (static_cast<double>(qty) / static_cast<double>(it->contracts))));
        const double net_cash = round2(released_collateral - buyback_cost);
        if (net_cash >= 0.0) {
            credit_with_carry(net_cash);
        } else {
            std::string bank_err;
            if (!debit_with_carry(-net_cash, &bank_err)) {
                res.error = bank_err.empty() ? "Insufficient BuckMe funds to cover buyback deficit" : bank_err;
                return res;
            }
        }
        it->locked_cash_collateral = std::max(0.0, round2(it->locked_cash_collateral - released_collateral));
        cash_delta = net_cash;
    }

    realized_pnl_total_ = round2(realized_pnl_total_ + pnl);

    ClosedTradeRecord rec;
    rec.id = next_id_++;
    rec.game_minutes = market.game_minutes();
    rec.symbol = it->symbol;
    rec.is_option = true;
    rec.option_kind = kind;
    rec.option_side = side;
    rec.strike = it->strike;
    rec.quantity = qty;
    rec.entry_value = entry_credit;
    rec.exit_value = buyback_cost;
    rec.realized_pnl = pnl;
    rec.reason = "buy_to_close";
    push_history(std::move(rec));

    it->contracts -= qty;
    if (it->contracts <= 0) {
        options_.erase(it);
    }

    market.record_order_flow(tid, buyback_cost, kind == OptionKind::Call, true, true);

    res.ok = true;
    res.position_id = position_id;
    res.filled_quantity = qty;
    res.cash_delta = cash_delta;
    res.realized_pnl = pnl;
    res.fill_price = exit_per_contract;
    res.slippage_pct = slip * 100.0;
    return res;
}

TradeResult PortfolioEngine::place_pending_order(const MarketEngine& market,
                                                 PendingOrderKind kind,
                                                 TickerId ticker,
                                                 uint64_t option_position_id,
                                                 int32_t quantity,
                                                 double trigger_price)
{
    TradeResult res;
    if (pending_orders_.size() >= 32) {
        res.error = "Maximum resting orders (32) reached";
        return res;
    }
    if (!std::isfinite(trigger_price) || trigger_price > 1000000.0 || round2(trigger_price) <= 0.0) {
        res.error = "Invalid trigger price";
        return res;
    }

    PendingOrder ord;
    ord.id = next_id_++;
    ord.kind = kind;
    ord.trigger_price = round2(trigger_price);
    ord.created_game_minutes = market.game_minutes();

    if (kind == PendingOrderKind::OptionTakeProfit || kind == PendingOrderKind::OptionStopLoss) {
        const auto it = std::find_if(
            options_.begin(), options_.end(),
            [option_position_id](const OptionPosition& o) { return o.id == option_position_id; });
        if (it == options_.end()) {
            res.error = "Option position not found for resting order";
            return res;
        }
        ord.ticker = it->ticker;
        ord.symbol = it->symbol;
        ord.option_position_id = it->id;
        ord.quantity = (quantity <= 0) ? it->contracts : std::min(quantity, it->contracts);
    } else {
        const auto* def = market.catalog().by_id(ticker);
        if (!def) {
            res.error = "Unknown ticker for resting order";
            return res;
        }
        if (kind == PendingOrderKind::PriceAlertAbove || kind == PendingOrderKind::PriceAlertBelow) {
            ord.quantity = 0;
        } else if (kind == PendingOrderKind::ShareLimitBuy) {
            if (quantity <= 0 || quantity > kMaxShareOrderQty) {
                res.error = "Limit buy quantity must be positive";
                return res;
            }
            ord.quantity = quantity;
        } else {
            const auto it = std::find_if(
                shares_.begin(), shares_.end(),
                [ticker](const SharePosition& s) { return s.ticker == ticker; });
            if (it == shares_.end() || (it->quantity - it->locked_for_calls) <= 0) {
                res.error = "No unlocked shares held for Take-Profit / Stop-Loss";
                return res;
            }
            const int32_t sellable = std::max(0, it->quantity - it->locked_for_calls);
            ord.quantity = (quantity <= 0) ? sellable : std::min(quantity, sellable);
        }
        ord.ticker = ticker;
        ord.symbol = def->symbol;
    }

    const uint64_t oid = ord.id;
    pending_orders_.push_back(std::move(ord));
    res.ok = true;
    res.position_id = oid;
    res.filled_quantity = 0;
    res.fill_price = round2(trigger_price);
    return res;
}

bool PortfolioEngine::cancel_pending_order(uint64_t order_id)
{
    const auto it = std::find_if(
        pending_orders_.begin(), pending_orders_.end(),
        [order_id](const PendingOrder& o) { return o.id == order_id; });
    if (it == pending_orders_.end())
        return false;
    pending_orders_.erase(it);
    return true;
}

std::vector<PortfolioEngine::TriggeredOrderExecution> PortfolioEngine::process_pending_orders(
    MarketEngine& market, double extra_spread_pct)
{
    std::vector<TriggeredOrderExecution> executed;
    if (pending_orders_.empty())
        return executed;

    for (auto it = pending_orders_.begin(); it != pending_orders_.end();) {
        const PendingOrder ord = *it;
        bool drop_order = false;
        bool trigger = false;

        if (ord.kind == PendingOrderKind::PriceAlertAbove || ord.kind == PendingOrderKind::PriceAlertBelow) {
            const auto* st = market.state(ord.ticker);
            if (!st) {
                drop_order = true;
            } else if (ord.kind == PendingOrderKind::PriceAlertAbove && st->price >= ord.trigger_price - 1e-6) {
                trigger = true;
            } else if (ord.kind == PendingOrderKind::PriceAlertBelow && st->price <= ord.trigger_price + 1e-6) {
                trigger = true;
            }
        } else if (ord.kind == PendingOrderKind::ShareLimitBuy) {
            const auto* st = market.state(ord.ticker);
            const auto* def = market.catalog().by_id(ord.ticker);
            if (!st || !def) {
                drop_order = true;
            } else {
                const auto quote = quote_share_buy(st->price, ord.quantity, def->liquidity_usd,
                                                  config_.options.large_order_slippage_factor, extra_spread_pct);
                trigger = quote.price <= ord.trigger_price;
            }
        } else if (ord.kind == PendingOrderKind::ShareTakeProfit ||
                   ord.kind == PendingOrderKind::ShareStopLoss) {
            const auto sit = std::find_if(
                shares_.begin(), shares_.end(),
                [tid = ord.ticker](const SharePosition& s) { return s.ticker == tid; });
            const auto* st = market.state(ord.ticker);
            if (sit == shares_.end() || !st || (sit->quantity - sit->locked_for_calls) <= 0) {
                drop_order = true;
            } else if (ord.kind == PendingOrderKind::ShareTakeProfit && st->price >= ord.trigger_price - 1e-6) {
                trigger = true;
            } else if (ord.kind == PendingOrderKind::ShareStopLoss && st->price <= ord.trigger_price + 1e-6) {
                trigger = true;
            }
        } else {
            const auto oit = std::find_if(
                options_.begin(), options_.end(),
                [pid = ord.option_position_id](const OptionPosition& o) { return o.id == pid; });
            if (oit == options_.end()) {
                drop_order = true;
            } else {
                const PositionValuation val = value_option(*oit, market, extra_spread_pct);
                const bool is_short = is_short_option(oit->side);
                const double live_px = is_short ? val.live_quote.contract_ask : val.live_quote.contract_bid;
                if (ord.kind == PendingOrderKind::OptionTakeProfit) {
                    // Long TP: contract bid rises >= trigger; Short TP: buyback ask drops <= trigger.
                    trigger = is_short ? (live_px <= ord.trigger_price + 1e-6)
                                       : (live_px >= ord.trigger_price - 1e-6);
                } else {
                    // Long SL: contract bid drops <= trigger; Short SL: buyback ask rises >= trigger.
                    trigger = is_short ? (live_px >= ord.trigger_price - 1e-6)
                                       : (live_px <= ord.trigger_price + 1e-6);
                }
            }
        }

        if (drop_order) {
            it = pending_orders_.erase(it);
            continue;
        }
        if (!trigger) {
            ++it;
            continue;
        }

        TradeResult tr;
        if (ord.kind == PendingOrderKind::PriceAlertAbove || ord.kind == PendingOrderKind::PriceAlertBelow) {
            const auto* st = market.state(ord.ticker);
            tr.ok = true;
            tr.position_id = ord.id;
            tr.filled_quantity = 0;
            tr.fill_price = st ? st->price : ord.trigger_price;
        } else if (ord.kind == PendingOrderKind::ShareLimitBuy) {
            tr = buy_shares(market, ord.ticker, ord.quantity, extra_spread_pct);
        } else if (ord.kind == PendingOrderKind::ShareTakeProfit ||
                   ord.kind == PendingOrderKind::ShareStopLoss) {
            tr = sell_shares(market, ord.ticker, ord.quantity, extra_spread_pct);
        } else {
            tr = close_option(market, ord.option_position_id, ord.quantity, extra_spread_pct);
        }

        executed.push_back(TriggeredOrderExecution{ord, std::move(tr)});
        it = pending_orders_.erase(it);
    }
    return executed;
}

double PortfolioEngine::weekly_dividend_yield(const MarketEngine& market,
                                              TickerId ticker,
                                              bool* is_turf_yield_out) noexcept
{
    if (is_turf_yield_out)
        *is_turf_yield_out = false;
    auto is_blue_chip = [](const TickerDefinition& d) noexcept {
        return d.sector == "Fuel" || d.sector == "Banking" ||
               d.sector == "Logistics" || d.sector == "Insurance" ||
               d.sector == "Security" || d.sector == "Retail" ||
               d.sector == "Auto" || d.sector == "Utilities" ||
               d.sector == "Beverages";
    };
    auto is_gang_coin = [](const TickerDefinition& d) noexcept {
        return d.symbol == "BIKR" || d.symbol == "YAYO" ||
               d.symbol == "GATR" || d.symbol == "GELL";
    };

    const auto* def = market.catalog().by_id(ticker);
    const auto* st = market.state(ticker);
    if (!def || !st)
        return 0.0;

    if (def->is_etf) {
        if (def->symbol == "GANG")
            return 0.0;
        double yield = 0.0;
        for (const auto& c : def->etf_constituents) {
            const auto* cdef = market.catalog().by_id(c.target_id);
            const auto* cst = market.state(c.target_id);
            if (cdef && cst && is_blue_chip(*cdef) && cst->operational_health >= 0.80) {
                yield += c.weight * 0.0035;
            }
        }
        return yield;
    }
    if (is_gang_coin(*def)) {
        if (is_turf_yield_out)
            *is_turf_yield_out = true;
        return (st->operational_health >= 0.92) ? 0.0055 : 0.0;
    }
    if (is_blue_chip(*def)) {
        return (st->operational_health >= 0.80) ? 0.0035 : 0.0;
    }
    return 0.0;
}

std::vector<PortfolioEngine::DividendPayout> PortfolioEngine::pay_weekly_dividends(
    const MarketEngine& market)
{
    std::vector<DividendPayout> payouts;
    for (const auto& sp : shares_) {
        if (sp.quantity <= 0)
            continue;
        const auto* def = market.catalog().by_id(sp.ticker);
        const auto* st = market.state(sp.ticker);
        if (!def || !st)
            continue;

        bool is_turf = false;
        const double yield = weekly_dividend_yield(market, sp.ticker, &is_turf);
        if (yield <= 1e-6)
            continue;
        const double payout = round2(st->price * static_cast<double>(sp.quantity) * yield);
        if (payout < 1.0)
            continue;
        credit_with_carry(payout);
        realized_pnl_total_ = round2(realized_pnl_total_ + payout);

        ClosedTradeRecord rec;
        rec.id = next_id_++;
        rec.game_minutes = market.game_minutes();
        rec.symbol = def->symbol;
        rec.is_option = false;
        rec.quantity = sp.quantity;
        rec.entry_value = 0.0;
        rec.exit_value = payout;
        rec.realized_pnl = payout;
        rec.reason = is_turf ? "turf_yield" : "dividend";
        push_history(std::move(rec));

        payouts.push_back(DividendPayout{sp.ticker, def->symbol, sp.quantity, payout});
    }
    return payouts;
}

void PortfolioEngine::restore_pending_orders(std::vector<PendingOrder> orders)
{
    pending_orders_ = std::move(orders);
    for (const auto& o : pending_orders_) {
        next_id_ = std::max(next_id_, o.id + 1);
    }
}

std::vector<ClosedTradeRecord> PortfolioEngine::process_expirations(const MarketEngine& market)
{
    std::vector<ClosedTradeRecord> settled;
    const double now_min = market.game_minutes();

    for (auto it = options_.begin(); it != options_.end();) {
        if (now_min < it->expiry_game_minutes) {
            ++it;
            continue;
        }
        const auto* st = market.state(it->ticker);
        const double spot = st ? st->price : it->entry_spot;
        const int32_t mult = std::max(1, it->multiplier);
        const int64_t total_shares_64 = static_cast<int64_t>(it->contracts) * static_cast<int64_t>(mult);
        const int32_t total_shares = static_cast<int32_t>(
            std::min<int64_t>(total_shares_64, static_cast<int64_t>(std::numeric_limits<int32_t>::max())));

        if (it->side == OptionSide::Long) {
            const double settle_per_contract = intrinsic_settlement_per_contract(
                spot, it->strike, it->kind, mult);
            const double proceeds = round2(settle_per_contract * static_cast<double>(it->contracts));
            const double entry_cost = round2(it->avg_entry_contract_cost * static_cast<double>(it->contracts));
            const double pnl = round2(proceeds - entry_cost);

            if (proceeds > 0.0) {
                credit_with_carry(proceeds);
            }
            realized_pnl_total_ = round2(realized_pnl_total_ + pnl);

            ClosedTradeRecord rec;
            rec.id = next_id_++;
            rec.source_position_id = it->id;
            rec.game_minutes = now_min;
            rec.symbol = it->symbol;
            rec.is_option = true;
            rec.option_kind = it->kind;
            rec.option_side = OptionSide::Long;
            rec.strike = it->strike;
            rec.quantity = it->contracts;
            rec.entry_value = entry_cost;
            rec.exit_value = proceeds;
            rec.realized_pnl = pnl;
            rec.reason = (proceeds > 0.0) ? "expiry_itm" : "expiry_otm";

            push_history(rec);
            settled.push_back(std::move(rec));
            it = options_.erase(it);
            continue;
        }

        const double entry_credit = round2(it->avg_entry_contract_cost * static_cast<double>(it->contracts));

        if (it->side == OptionSide::ShortCovered) {
            // Covered Call expiration
            auto share_it = std::find_if(
                shares_.begin(), shares_.end(),
                [tid = it->ticker](const SharePosition& p) { return p.ticker == tid; });

            const bool itm = spot > it->strike + 1e-6;
            if (!itm) {
                // Expired OTM: unlock shares, writer keeps 100% of premium!
                if (share_it != shares_.end()) {
                    share_it->locked_for_calls = std::max(0, share_it->locked_for_calls - total_shares);
                }
                realized_pnl_total_ = round2(realized_pnl_total_ + entry_credit);

                ClosedTradeRecord rec;
                rec.id = next_id_++;
                rec.game_minutes = now_min;
                rec.symbol = it->symbol;
                rec.is_option = true;
                rec.option_kind = OptionKind::Call;
                rec.option_side = OptionSide::ShortCovered;
                rec.strike = it->strike;
                rec.quantity = it->contracts;
                rec.entry_value = entry_credit;
                rec.exit_value = 0.0;
                rec.realized_pnl = entry_credit;
                rec.reason = "expiry_otm";

                push_history(rec);
                settled.push_back(std::move(rec));
            } else if (share_it != shares_.end() &&
                       static_cast<int64_t>(share_it->quantity) >= total_shares_64) {
                // ITM Physical Assignment: shares called away at strike price!
                const double assignment_proceeds = round2(it->strike * static_cast<double>(total_shares_64));
                const double share_cost_basis = round2(share_it->avg_cost * static_cast<double>(total_shares_64));
                const double share_pnl = round2(assignment_proceeds - share_cost_basis);

                credit_with_carry(assignment_proceeds);
                share_it->locked_for_calls = static_cast<int32_t>(
                    std::max<int64_t>(0, static_cast<int64_t>(share_it->locked_for_calls) - total_shares_64));
                share_it->quantity -= total_shares;
                if (share_it->quantity <= 0) {
                    shares_.erase(share_it);
                }

                realized_pnl_total_ = round2(realized_pnl_total_ + share_pnl + entry_credit);

                ClosedTradeRecord sh_rec;
                sh_rec.id = next_id_++;
                sh_rec.game_minutes = now_min;
                sh_rec.symbol = it->symbol;
                sh_rec.is_option = false;
                sh_rec.quantity = total_shares;
                sh_rec.entry_value = share_cost_basis;
                sh_rec.exit_value = assignment_proceeds;
                sh_rec.realized_pnl = share_pnl;
                sh_rec.reason = "assigned_call_shares";
                push_history(std::move(sh_rec));

                ClosedTradeRecord opt_rec;
                opt_rec.id = next_id_++;
                opt_rec.source_position_id = it->id;
                opt_rec.game_minutes = now_min;
                opt_rec.symbol = it->symbol;
                opt_rec.is_option = true;
                opt_rec.option_kind = OptionKind::Call;
                opt_rec.option_side = OptionSide::ShortCovered;
                opt_rec.strike = it->strike;
                opt_rec.quantity = it->contracts;
                opt_rec.entry_value = entry_credit;
                opt_rec.exit_value = assignment_proceeds;
                opt_rec.realized_pnl = entry_credit;
                opt_rec.reason = "assigned_call";

                push_history(opt_rec);
                settled.push_back(std::move(opt_rec));
            } else {
                // Defensive fallback if shares were externally altered: cash-settle intrinsic obligation.
                const double intrinsic_total = round2(
                    intrinsic_settlement_per_contract(spot, it->strike, OptionKind::Call, mult) *
                    static_cast<double>(it->contracts));

                double settled_cash = intrinsic_total;
                if (intrinsic_total > 0.0 && !debit_with_carry(intrinsic_total, nullptr)) {
                    // If BuckMe bank isn't online yet, keep position intact to settle once bank becomes available.
                    if (!bank_ || !bank_->available()) {
                        ++it;
                        continue;
                    }
                    // Bank is available but short of full obligation: settle up to available cash + pending credit.
                    const double avail = std::max(0.0, round2(cash_available() + pending_credit_usd_));
                    settled_cash = std::min(intrinsic_total, avail);
                    if (settled_cash > 0.0 && !debit_with_carry(settled_cash, nullptr)) {
                        const double floor_cash = std::floor(settled_cash);
                        if (floor_cash >= 1.0 && debit_with_carry(floor_cash, nullptr)) {
                            settled_cash = floor_cash;
                        } else {
                            settled_cash = 0.0;
                        }
                    }
                }

                if (share_it != shares_.end()) {
                    share_it->locked_for_calls = static_cast<int32_t>(
                        std::max<int64_t>(0, static_cast<int64_t>(share_it->locked_for_calls) - total_shares_64));
                }
                const double pnl = round2(entry_credit - settled_cash);
                realized_pnl_total_ = round2(realized_pnl_total_ + pnl);

                ClosedTradeRecord rec;
                rec.id = next_id_++;
                rec.game_minutes = now_min;
                rec.symbol = it->symbol;
                rec.is_option = true;
                rec.option_kind = OptionKind::Call;
                rec.option_side = OptionSide::ShortCovered;
                rec.strike = it->strike;
                rec.quantity = it->contracts;
                rec.entry_value = entry_credit;
                rec.exit_value = settled_cash;
                rec.realized_pnl = pnl;
                rec.reason = "assigned_cash_settled";

                push_history(rec);
                settled.push_back(std::move(rec));
            }

            it = options_.erase(it);
            continue;
        }

        // ShortCashSecured (Cash-Secured Put) expiration
        const double collateral = it->locked_cash_collateral;
        const bool itm = spot < it->strike - 1e-6;
        if (!itm) {
            // Expired OTM: release full collateral back to BuckMe, writer keeps 100% of premium!
            credit_with_carry(collateral);
            realized_pnl_total_ = round2(realized_pnl_total_ + entry_credit);

            ClosedTradeRecord rec;
            rec.id = next_id_++;
            rec.source_position_id = it->id;
            rec.game_minutes = now_min;
            rec.symbol = it->symbol;
            rec.is_option = true;
            rec.option_kind = OptionKind::Put;
            rec.option_side = OptionSide::ShortCashSecured;
            rec.strike = it->strike;
            rec.quantity = it->contracts;
            rec.entry_value = entry_credit;
            rec.exit_value = 0.0;
            rec.realized_pnl = entry_credit;
            rec.reason = "expiry_otm";

            push_history(rec);
            settled.push_back(std::move(rec));
        } else {
            auto share_it = std::find_if(
                shares_.begin(), shares_.end(),
                [tid = it->ticker](const SharePosition& p) { return p.ticker == tid; });
            const bool within_share_cap =
                (share_it != shares_.end())
                    ? (static_cast<int64_t>(share_it->quantity) + total_shares_64 <= int64_t{10000000})
                    : (total_shares_64 <= int64_t{10000000});
            const bool can_assign_shares =
                within_share_cap &&
                ((share_it != shares_.end()) ||
                 (static_cast<int32_t>(shares_.size()) < config_.options.max_open_share_positions));

            if (can_assign_shares) {
                // ITM Physical Assignment: escrowed collateral purchases shares at strike!
                // Now the player owns dip shares and can immediately sell Covered Calls ("The Wheel")!
                const double purchase_cost = round2(it->strike * static_cast<double>(total_shares));
                if (collateral > purchase_cost + 0.01) {
                    credit_with_carry(round2(collateral - purchase_cost));
                }

                if (share_it != shares_.end()) {
                    const double prev_cost = share_it->avg_cost * static_cast<double>(share_it->quantity);
                    share_it->quantity += total_shares;
                    share_it->avg_cost = round2((prev_cost + purchase_cost) / static_cast<double>(share_it->quantity));
                } else {
                    SharePosition pos;
                    pos.ticker = it->ticker;
                    pos.symbol = it->symbol;
                    pos.quantity = total_shares;
                    pos.avg_cost = it->strike;
                    pos.opened_game_minutes = now_min;
                    shares_.push_back(std::move(pos));
                }

                realized_pnl_total_ = round2(realized_pnl_total_ + entry_credit);

                ClosedTradeRecord rec;
                rec.id = next_id_++;
                rec.game_minutes = now_min;
                rec.symbol = it->symbol;
                rec.is_option = true;
                rec.option_kind = OptionKind::Put;
                rec.option_side = OptionSide::ShortCashSecured;
                rec.strike = it->strike;
                rec.quantity = it->contracts;
                rec.entry_value = entry_credit;
                rec.exit_value = purchase_cost;
                rec.realized_pnl = entry_credit;
                rec.reason = "assigned_put";

                push_history(rec);
                settled.push_back(std::move(rec));
            } else {
                // Portfolio share slots completely full -> cash-settle intrinsic obligation cleanly.
                const double intrinsic_total = round2(
                    intrinsic_settlement_per_contract(spot, it->strike, OptionKind::Put, mult) *
                    static_cast<double>(it->contracts));
                const double refund = std::max(0.0, round2(collateral - intrinsic_total));
                credit_with_carry(refund);
                const double pnl = round2(entry_credit - intrinsic_total);
                realized_pnl_total_ = round2(realized_pnl_total_ + pnl);

                ClosedTradeRecord rec;
                rec.id = next_id_++;
                rec.game_minutes = now_min;
                rec.symbol = it->symbol;
                rec.is_option = true;
                rec.option_kind = OptionKind::Put;
                rec.option_side = OptionSide::ShortCashSecured;
                rec.strike = it->strike;
                rec.quantity = it->contracts;
                rec.entry_value = entry_credit;
                rec.exit_value = intrinsic_total;
                rec.realized_pnl = pnl;
                rec.reason = "assigned_cash_settled";

                push_history(rec);
                settled.push_back(std::move(rec));
            }
        }

        it = options_.erase(it);
    }
    return settled;
}

void PortfolioEngine::sample_equity(const MarketEngine& market, double extra_spread_pct)
{
    const double now = market.game_minutes();
    if (!equity_history_.empty() && (now - last_equity_sample_min_) < 15.0)
        return;

    last_equity_sample_min_ = now;
    equity_history_.push_back(EquitySample{now, total_equity(market, extra_spread_pct)});
    while (equity_history_.size() > 64)
        equity_history_.pop_front();
}

PositionValuation PortfolioEngine::value_option(const OptionPosition& pos,
                                                const MarketEngine& market,
                                                double extra_spread_pct) const noexcept
{
    PositionValuation v{};
    const auto* st = market.state(pos.ticker);
    const double spot = st ? st->price : pos.entry_spot;
    const double iv = st ? st->current_iv : pos.entry_iv;
    const double hours_rem = std::max(0.0, (pos.expiry_game_minutes - market.game_minutes()) / 60.0);

    OptionPricingInputs pin;
    pin.spot = spot;
    pin.strike = pos.strike;
    pin.hours_to_expiry = hours_rem;
    pin.base_iv = iv;
    pin.risk_free_rate = config_.sim.risk_free_rate;
    pin.annualized_game_days = config_.sim.annualized_game_days;
    pin.extra_spread_pct = extra_spread_pct;
    pin.kind = pos.kind;
    pin.multiplier = pos.multiplier;

    v.live_quote = price_option(pin, config_.options, pos.ticker, pos.expiry_game_minutes);
    v.cost_basis = round2(pos.avg_entry_contract_cost * static_cast<double>(pos.contracts));
    if (!is_short_option(pos.side)) {
        v.market_value = round2(v.live_quote.contract_bid * static_cast<double>(pos.contracts));
        v.unrealized_pnl = round2(v.market_value - v.cost_basis);
    } else {
        // Short option is a liability priced at Buy-to-Close ask; unrealized P&L = credit - buyback.
        const double buyback = round2(v.live_quote.contract_ask * static_cast<double>(pos.contracts));
        v.market_value = -buyback;
        v.unrealized_pnl = round2(v.cost_basis - buyback);

        // Reflect writer's net Greeks (positive Theta, flipped Delta/Gamma/Vega) & entry breakeven.
        v.live_quote.greeks.delta = -v.live_quote.greeks.delta;
        v.live_quote.greeks.gamma = -v.live_quote.greeks.gamma;
        v.live_quote.greeks.theta = -v.live_quote.greeks.theta;
        v.live_quote.greeks.vega = -v.live_quote.greeks.vega;
        const double entry_per_share =
            pos.avg_entry_contract_cost / static_cast<double>(std::max(1, pos.multiplier));
        v.live_quote.breakeven = (pos.kind == OptionKind::Call)
                                     ? round2(pos.strike + entry_per_share)
                                     : std::max(0.01, round2(pos.strike - entry_per_share));
        v.live_quote.pct_to_breakeven = ((v.live_quote.breakeven - spot) / std::max(spot, 0.01)) * 100.0;
    }
    v.unrealized_pnl_pct = v.cost_basis > 1e-6 ? (v.unrealized_pnl / v.cost_basis) * 100.0 : 0.0;
    return v;
}

double PortfolioEngine::cash_available() const noexcept
{
    const double bank_bal = (bank_ && bank_->available()) ? bank_->get_balance() : 0.0;
    return round2(bank_bal + carry_cents_);
}

double PortfolioEngine::locked_collateral_usd() const noexcept
{
    double total = 0.0;
    for (const auto& o : options_) {
        if (o.side == OptionSide::ShortCashSecured)
            total += o.locked_cash_collateral;
    }
    return round2(total);
}

int32_t PortfolioEngine::max_covered_call_contracts(TickerId ticker) const noexcept
{
    const int32_t mult = std::max(1, config_.options.contract_multiplier);
    const auto it = std::find_if(shares_.begin(), shares_.end(),
                                 [ticker](const SharePosition& p) { return p.ticker == ticker; });
    if (it == shares_.end())
        return 0;
    const int32_t unlocked = std::max(0, it->quantity - it->locked_for_calls);
    return unlocked / mult;
}

double PortfolioEngine::shares_market_value(const MarketEngine& market) const noexcept
{
    double total = 0.0;
    for (const auto& s : shares_) {
        const auto* st = market.state(s.ticker);
        const double px = st ? st->price : s.avg_cost;
        total += px * static_cast<double>(s.quantity);
    }
    return round2(total);
}

double PortfolioEngine::options_market_value(const MarketEngine& market,
                                             double extra_spread_pct) const noexcept
{
    double total = 0.0;
    for (const auto& o : options_) {
        total += value_option(o, market, extra_spread_pct).market_value;
    }
    return round2(total);
}

double PortfolioEngine::total_equity(const MarketEngine& market,
                                     double extra_spread_pct) const noexcept
{
    return round2(cash_available() + locked_collateral_usd() + pending_credit_usd_ +
                  shares_market_value(market) + options_market_value(market, extra_spread_pct));
}

void PortfolioEngine::toggle_watchlist(const std::string& symbol)
{
    const auto it = std::find(watchlist_.begin(), watchlist_.end(), symbol);
    if (it != watchlist_.end()) {
        watchlist_.erase(it);
    } else {
        watchlist_.push_back(symbol);
    }
}

void PortfolioEngine::reconcile_collateral_invariants() noexcept
{
    carry_cents_ = std::max(0.0, round2(carry_cents_));
    pending_credit_usd_ = std::max(0.0, round2(pending_credit_usd_));

    uint64_t max_id = 0;
    for (auto& op : options_) {
        op.multiplier = std::max(1, op.multiplier);
        op.strike = std::max(0.50, op.strike);
        op.contracts = std::clamp(op.contracts, 1, kMaxOptionContracts);
        if (op.side == OptionSide::ShortCashSecured) {
            const double min_collateral = round2(
                op.strike * static_cast<double>(op.contracts) * static_cast<double>(op.multiplier));
            op.locked_cash_collateral = std::max(round2(op.locked_cash_collateral), min_collateral);
        } else {
            op.locked_cash_collateral = 0.0;
        }
        max_id = std::max(max_id, op.id);
    }

    for (const auto& rec : history_) {
        max_id = std::max(max_id, rec.id);
    }

    for (auto& sp : shares_) {
        sp.quantity = std::max(0, sp.quantity);
        int64_t locked_sum = 0;
        for (const auto& op : options_) {
            if (op.side == OptionSide::ShortCovered && op.ticker == sp.ticker) {
                locked_sum += static_cast<int64_t>(op.contracts) * static_cast<int64_t>(op.multiplier);
            }
        }
        sp.locked_for_calls = static_cast<int32_t>(
            std::min<int64_t>(static_cast<int64_t>(sp.quantity), std::max<int64_t>(0, locked_sum)));
    }

    if (next_id_ <= max_id) {
        next_id_ = max_id + 1;
    }
    next_id_ = std::max<uint64_t>(1, next_id_);
}

void PortfolioEngine::restore_state(std::vector<SharePosition> shares,
                                    std::vector<OptionPosition> options,
                                    std::deque<ClosedTradeRecord> history,
                                    std::deque<EquitySample> equity_history,
                                    std::vector<std::string> watchlist,
                                    double realized_pnl,
                                    double carry_cents,
                                    double pending_credit_usd,
                                    uint64_t next_id,
                                    bool watchlist_explicit)
{
    shares_ = std::move(shares);
    options_ = std::move(options);
    history_ = std::move(history);
    equity_history_ = std::move(equity_history);
    if (watchlist_explicit || !watchlist.empty())
        watchlist_ = std::move(watchlist);
    realized_pnl_total_ = realized_pnl;
    carry_cents_ = carry_cents;
    pending_credit_usd_ = pending_credit_usd;
    next_id_ = std::max<uint64_t>(1, next_id);
    reconcile_collateral_invariants();
    if (!equity_history_.empty())
        last_equity_sample_min_ = equity_history_.back().game_minutes;
}

} // namespace hoodwink
