#pragma once

#include "hoodwink/config.hpp"
#include "hoodwink/market_engine.hpp"
#include "hoodwink/options_math.hpp"
#include "hoodwink/types.hpp"

#include <deque>
#include <functional>
#include <string>
#include <vector>

namespace hoodwink {

// Abstraction over GTA VI BuckMe bank (or offline simulated wallet in unit tests).
class IBankAdapter {
public:
    virtual ~IBankAdapter() = default;
    [[nodiscard]] virtual bool available() const noexcept = 0;
    [[nodiscard]] virtual double get_balance() const noexcept = 0;
    // Returns true if whole-dollar debit succeeded.
    virtual bool debit(int64_t whole_dollars, std::string* error_out = nullptr) = 0;
    // Returns true if whole-dollar credit succeeded (or was queued safely).
    virtual bool credit(int64_t whole_dollars, std::string* error_out = nullptr) = 0;
    // Credits up to `whole_dollars` in a single transaction, returning the exact whole
    // dollars credited (0 if full/busy/error). Avoids chunked drips when near bank cap.
    virtual int64_t credit_up_to(int64_t whole_dollars, std::string* error_out = nullptr)
    {
        if (whole_dollars <= 0)
            return 0;
        return credit(whole_dollars, error_out) ? whole_dollars : 0;
    }
};

class OfflineBankAdapter final : public IBankAdapter {
public:
    explicit OfflineBankAdapter(double initial_cash = 25000.0) noexcept : balance_(initial_cash) {}

    [[nodiscard]] bool available() const noexcept override { return true; }
    [[nodiscard]] double get_balance() const noexcept override { return balance_; }
    bool debit(int64_t whole_dollars, std::string* error_out = nullptr) override;
    bool credit(int64_t whole_dollars, std::string* error_out = nullptr) override;

    void set_balance(double dollars) noexcept { balance_ = dollars; }

private:
    double balance_ = 25000.0;
};

struct EquitySample {
    double game_minutes = 0.0;
    double total_equity = 0.0;
};

struct PositionValuation {
    double market_value = 0.0;
    double cost_basis = 0.0;
    double unrealized_pnl = 0.0;
    double unrealized_pnl_pct = 0.0;
    OptionQuote live_quote{};
};

class PortfolioEngine {
public:
    PortfolioEngine() = default;

    void initialize(const EngineConfig& config, IBankAdapter* bank);
    void update_config(const EngineConfig& config);
    void set_bank_adapter(IBankAdapter* bank) noexcept { bank_ = bank; }

    // Spot share operations
    TradeResult buy_shares(MarketEngine& market,
                           TickerId ticker,
                           int32_t quantity,
                           double extra_spread_pct = 0.0);

    TradeResult sell_shares(MarketEngine& market,
                            TickerId ticker,
                            int32_t quantity,
                            double extra_spread_pct = 0.0);

    // Phase-1 Lean Options: Long Calls & Long Puts (buy to open, sell to close anytime)
    TradeResult buy_option(MarketEngine& market,
                           TickerId ticker,
                           OptionKind kind,
                           double strike,
                           double expiry_hours,
                           int32_t contracts,
                           double extra_spread_pct = 0.0);

    struct StraddleResult {
        TradeResult combined;
        TradeResult call;
        TradeResult put;
    };
    StraddleResult buy_straddle(MarketEngine& market, TickerId ticker, double strike,
                                double expiry_hours, int32_t contracts, double extra_spread_pct);

    // Phase-2 Option Writing: Covered Calls & Cash-Secured Puts (sell to open, buy to close anytime,
    // physical assignment on ITM expiry for full "Wheel" crash-and-rebound income loops!)
    TradeResult write_covered_call(MarketEngine& market,
                                   TickerId ticker,
                                   double strike,
                                   double expiry_hours,
                                   int32_t contracts,
                                   double extra_spread_pct = 0.0);

    TradeResult write_cash_secured_put(MarketEngine& market,
                                       TickerId ticker,
                                       double strike,
                                       double expiry_hours,
                                       int32_t contracts,
                                       double extra_spread_pct = 0.0);

    // Closes any open Long (Sell-to-Close) or Short (Buy-to-Close) option position.
    TradeResult close_option(MarketEngine& market,
                             uint64_t position_id,
                             int32_t contracts_to_close = 0, // 0 = close all
                             double extra_spread_pct = 0.0);

    // Resting orders: Limit Buy, Share Take-Profit / Stop-Loss, Option Take-Profit / Stop-Loss.
    TradeResult place_pending_order(const MarketEngine& market,
                                    PendingOrderKind kind,
                                    TickerId ticker,
                                    uint64_t option_position_id,
                                    int32_t quantity,
                                    double trigger_price);
    bool cancel_pending_order(uint64_t order_id);

    struct TriggeredOrderExecution {
        PendingOrder order{};
        TradeResult result{};
    };
    std::vector<TriggeredOrderExecution> process_pending_orders(MarketEngine& market,
                                                                double extra_spread_pct = 0.0);

    // Pays periodic cash dividends on qualifying blue-chip share positions.
    struct DividendPayout {
        TickerId ticker = kInvalidTicker;
        std::string symbol;
        int32_t shares = 0;
        double payout_usd = 0.0;
    };
    [[nodiscard]] static double weekly_dividend_yield(const MarketEngine& market,
                                                      TickerId ticker,
                                                      bool* is_turf_yield_out = nullptr) noexcept;
    std::vector<DividendPayout> pay_weekly_dividends(const MarketEngine& market);

    // Processes expired option contracts at current market quotes:
    //  - Long ITM: auto cash settlement
    //  - Short Covered Call ITM: physical share delivery at strike (called away)
    //  - Short Cash-Secured Put ITM: physical share assignment at strike (locked cash -> shares)
    std::vector<ClosedTradeRecord> process_expirations(const MarketEngine& market);

    // Attempts to settle any pending whole-dollar BuckMe credits/carry cents.
    // Returns true if any balance/pending credit changed (so caller can mark save dirty).
    bool flush_pending_settlements();

    // Debits an SEC/FIB civil disgorgement fine on Busted at high FIB heat.
    // Returns actual USD collected.
    double apply_fib_disgorgement_fine(double fine_usd, std::string* error_out = nullptr);

    // Optional counsel requires the full quoted fee. Returns zero on rejection.
    double pay_fib_counsel(std::string* error_out = nullptr);

    // Records a periodic point for the Robinhood-style portfolio equity line chart.
    void sample_equity(const MarketEngine& market, double extra_spread_pct = 0.0);

    // Reconciles collateral invariants (locked_for_calls & locked_cash_collateral) after restore.
    void reconcile_collateral_invariants() noexcept;

    // Live valuations
    [[nodiscard]] PositionValuation value_option(const OptionPosition& pos,
                                                 const MarketEngine& market,
                                                 double extra_spread_pct = 0.0) const noexcept;
    [[nodiscard]] double cash_available() const noexcept;
    [[nodiscard]] double locked_collateral_usd() const noexcept;
    [[nodiscard]] int32_t max_covered_call_contracts(TickerId ticker) const noexcept;
    [[nodiscard]] double shares_market_value(const MarketEngine& market) const noexcept;
    [[nodiscard]] double options_market_value(const MarketEngine& market,
                                              double extra_spread_pct = 0.0) const noexcept;
    [[nodiscard]] double total_equity(const MarketEngine& market,
                                      double extra_spread_pct = 0.0) const noexcept;
    [[nodiscard]] double realized_pnl_total() const noexcept { return realized_pnl_total_; }
    [[nodiscard]] double carry_cents() const noexcept { return carry_cents_; }
    [[nodiscard]] double pending_credit_usd() const noexcept { return pending_credit_usd_; }

    [[nodiscard]] const std::vector<SharePosition>& share_positions() const noexcept { return shares_; }
    [[nodiscard]] const std::vector<OptionPosition>& option_positions() const noexcept { return options_; }
    [[nodiscard]] const std::vector<PendingOrder>& pending_orders() const noexcept { return pending_orders_; }
    [[nodiscard]] const std::deque<ClosedTradeRecord>& trade_history() const noexcept { return history_; }
    [[nodiscard]] const std::deque<EquitySample>& equity_history() const noexcept { return equity_history_; }
    [[nodiscard]] const std::vector<std::string>& watchlist() const noexcept { return watchlist_; }

    void toggle_watchlist(const std::string& symbol);
    void set_watchlist(std::vector<std::string> symbols) { watchlist_ = std::move(symbols); }

    // Persistence hooks
    void restore_state(std::vector<SharePosition> shares,
                       std::vector<OptionPosition> options,
                       std::deque<ClosedTradeRecord> history,
                       std::deque<EquitySample> equity_history,
                       std::vector<std::string> watchlist,
                       double realized_pnl,
                       double carry_cents,
                       double pending_credit_usd,
                       uint64_t next_id,
                       bool watchlist_explicit = false);
    void restore_pending_orders(std::vector<PendingOrder> orders);
    [[nodiscard]] uint64_t next_id() const noexcept { return next_id_; }

private:
    struct LongOptionPlan {
        OptionPosition position;
        size_t index = 0;
    };
    TradeResult prepare_long_option(const MarketEngine& market, TickerId ticker, OptionKind kind,
                                    double strike, double expiry_hours, int32_t contracts,
                                    double extra_spread_pct, LongOptionPlan& plan) const;
    void commit_long_option(MarketEngine& market, LongOptionPlan&& plan, TradeResult& fill);
    bool debit_with_carry(double exact_dollars, std::string* error_out);
    void credit_with_carry(double exact_dollars);
    void push_history(ClosedTradeRecord rec);

    EngineConfig config_{};
    IBankAdapter* bank_ = nullptr;

    std::vector<SharePosition> shares_;
    std::vector<OptionPosition> options_;
    std::vector<PendingOrder> pending_orders_;
    std::deque<ClosedTradeRecord> history_;
    std::deque<EquitySample> equity_history_;
    std::vector<std::string> watchlist_{"RON", "LTD", "FLC", "GRP", "BSH", "GP", "VIC"};

    double realized_pnl_total_ = 0.0;
    double carry_cents_ = 0.0;         // Sub-dollar remainder carried across BuckMe integer settlements
    double pending_credit_usd_ = 0.0;  // Deferred credits if BuckMe temporarily rejects credit
    double last_equity_sample_min_ = -9999.0;
    uint64_t next_id_ = 1;
};

} // namespace hoodwink
