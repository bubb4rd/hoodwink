#include "hoodwink/engine.hpp"
#include "hoodwink/options_math.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <unordered_map>

namespace hoodwink {

namespace {

double round2(double v) noexcept
{
    return std::round(v * 100.0) / 100.0;
}

} // namespace

HoodwinkEngine::HoodwinkEngine() = default;

HoodwinkEngine::~HoodwinkEngine()
{
    shutdown();
}

void HoodwinkEngine::log_info(const std::string& msg) const
{
    if (logger_)
        logger_(false, msg);
}

void HoodwinkEngine::log_error(const std::string& msg) const
{
    if (logger_)
        logger_(true, msg);
}

uint64_t HoodwinkEngine::compute_file_stamp(const char* filename) const
{
    if (config_dir_.empty() || !filename)
        return 0;
    uint64_t hash = 14695981039346656037ull;
    std::error_code ec;
    const auto p = config_dir_ / filename;
    if (!std::filesystem::exists(p, ec))
        return 0;
    const auto wt = std::filesystem::last_write_time(p, ec);
    if (!ec) {
        hash ^= static_cast<uint64_t>(wt.time_since_epoch().count());
        hash *= 1099511628211ull;
    }
    const auto sz = std::filesystem::file_size(p, ec);
    if (!ec) {
        hash ^= static_cast<uint64_t>(sz);
        hash *= 1099511628211ull;
    }
    return hash;
}

uint64_t HoodwinkEngine::compute_config_stamp() const
{
    uint64_t hash = 14695981039346656037ull;
    const char* files[] = {"hoodwink.json", "hoodwink.user.json", "world_catalysts.json"};
    for (const char* f : files) {
        hash ^= compute_file_stamp(f);
        hash *= 1099511628211ull;
    }
    return hash;
}

void HoodwinkEngine::apply_persisted_prefs_locked()
{
    bool prefs_applied = false;
    if (onboarding_.sms_digest_interval_minutes >= 0) {
        bundle_.config.notifications.sms_digest_interval_minutes =
            std::clamp(onboarding_.sms_digest_interval_minutes, 0, 1440);
        prefs_applied = true;
    }
    if (onboarding_.live_hud_widget_override >= 0) {
        bundle_.config.notifications.live_hud_widget_enabled = (onboarding_.live_hud_widget_override != 0);
        prefs_applied = true;
    }
    if (onboarding_.native_phone_hud_override >= 0) {
        bundle_.config.notifications.native_phone_hud_enabled = (onboarding_.native_phone_hud_override != 0);
        prefs_applied = true;
    }
    if (onboarding_.fib_sms_and_calls_override >= 0) {
        bundle_.config.insider.fib_sms_and_calls_enabled = (onboarding_.fib_sms_and_calls_override != 0);
        prefs_applied = true;
    }
    if (onboarding_.in_hand_3d_phone_override >= 0) {
        bundle_.config.phone_3d.in_hand_rendering_enabled = (onboarding_.in_hand_3d_phone_override != 0);
        prefs_applied = true;
    }
    if (onboarding_.fib_wanted_override >= 0) {
        bundle_.config.insider.fib_heat_wanted_enabled = (onboarding_.fib_wanted_override != 0);
        prefs_applied = true;
    }
    if (onboarding_.mirror_to_vise_social_override >= 0) {
        bundle_.config.notifications.mirror_to_vise_social = (onboarding_.mirror_to_vise_social_override != 0);
        prefs_applied = true;
    }
    if (onboarding_.play_phone_sound_override >= 0) {
        bundle_.config.notifications.play_phone_sound = (onboarding_.play_phone_sound_override != 0);
        prefs_applied = true;
    }
    if (prefs_applied) {
        market_.update_config(bundle_.config);
        portfolio_.update_config(bundle_.config);
        insider_.update_config(bundle_.config);
    }
}

bool HoodwinkEngine::reload_config_locked(bool force)
{
    if (!initialized_ || config_dir_.empty())
        return false;
    const uint64_t stamp = compute_config_stamp();
    if (!force && stamp == last_config_stamp_)
        return false;
    const uint64_t hoodwink_cfg_stamp =
        compute_file_stamp("hoodwink.json") ^ (compute_file_stamp("hoodwink.user.json") << 1u);
    const bool core_cfg_changed = force || (hoodwink_cfg_stamp != last_hoodwink_cfg_stamp_);
    last_config_stamp_ = stamp;
    last_hoodwink_cfg_stamp_ = hoodwink_cfg_stamp;

    std::vector<std::string> warnings;
    LoadedBundle fresh = load_config_bundle(config_dir_, &warnings);
    for (const auto& w : warnings)
        log_info("[Hoodwink] hot-reload: " + w);

    bundle_.config = fresh.config;
    bundle_.catalysts = fresh.catalysts;
    if (core_cfg_changed) {
        onboarding_.sms_digest_interval_minutes = -1;
        onboarding_.live_hud_widget_override = -1;
        onboarding_.native_phone_hud_override = -1;
        onboarding_.fib_sms_and_calls_override = -1;
        onboarding_.in_hand_3d_phone_override = -1;
        onboarding_.fib_wanted_override = -1;
        onboarding_.mirror_to_vise_social_override = -1;
        onboarding_.play_phone_sound_override = -1;
        dirty_save_ = true;
    } else {
        apply_persisted_prefs_locked();
    }
    market_.update_config(bundle_.config);
    portfolio_.update_config(bundle_.config);
    insider_.update_config(bundle_.config);
    world_detector_.update_config(bundle_.config, market_.catalog(), bundle_.catalysts);

    log_info("[Hoodwink] Hot-reloaded engine & world catalyst configs.");
    publish_snapshot_locked();
    return true;
}

bool HoodwinkEngine::initialize(const std::filesystem::path& config_dir,
                                const std::filesystem::path& save_path,
                                IBankAdapter* bank_adapter,
                                LogCallback logger)
{
    std::lock_guard<std::mutex> lock(engine_mutex_);
    config_dir_ = config_dir;
    save_path_ = save_path;
    logger_ = std::move(logger);

    extra_escalations_.clear();

    std::vector<std::string> warnings;
    bundle_ = load_config_bundle(config_dir_, &warnings);
    for (const auto& w : warnings)
        log_info("[Hoodwink] " + w);

    fallback_bank_.set_balance(bundle_.config.settlement.starting_offline_cash_usd);
    active_bank_ = (bank_adapter && bundle_.config.settlement.use_buckme_bank)
                       ? bank_adapter
                       : &fallback_bank_;

    market_.initialize(bundle_.config, bundle_.market);
    portfolio_.initialize(bundle_.config, active_bank_);
    insider_.initialize(bundle_.config, bundle_.market);
    world_detector_.initialize(bundle_.config, bundle_.market, bundle_.catalysts);

    real_clock_sec_ = 0.0;
    market_accum_sec_ = 0.0;
    pending_game_min_delta_ = 0.0;
    autosave_accum_sec_ = 0.0;
    hot_reload_accum_sec_ = 0.0;
    snapshot_export_accum_sec_ = 0.0;
    last_world_game_min_ = -1.0;
    last_config_stamp_ = compute_config_stamp();
    last_hoodwink_cfg_stamp_ =
        compute_file_stamp("hoodwink.json") ^ (compute_file_stamp("hoodwink.user.json") << 1u);
    next_receipt_seq_ = 1;
    dirty_save_ = false;
    initial_equity_synced_ = false;
    was_arrested_ = false;
    last_is_night_ = false;
    last_wanted_level_ = 0;
    last_dividend_week_ = static_cast<int32_t>(std::floor(market_.game_minutes() / (7.0 * 1440.0)));
    fib_cooling_until_game_min_ = -1.0;
    last_nearby_poi_ = NearbyPoiInfo{};
    last_player_context_ = PlayerContextFlags{};
    last_player_pos_ = Vec3{};
    onboarding_ = OnboardingPersistedState{};
    recent_receipts_.clear();
    pending_waypoints_.clear();
    extra_escalations_.clear();

    if (!save_path_.empty() && std::filesystem::exists(save_path_)) {
        std::string err;
        if (PersistenceManager::load_state(save_path_, market_, portfolio_, insider_, &err, &onboarding_)) {
            log_info("[Hoodwink] Loaded persisted portfolio & market state from " + save_path_.string());
            apply_persisted_prefs_locked();
        } else {
            log_error("[Hoodwink] Failed to load save (" + err + "); starting fresh state.");
        }
    }

    // Initialize dividend week AFTER load_state() so saves past Day 7 never re-pay free weekly dividends on reload!
    const int32_t clock_week = static_cast<int32_t>(std::floor(market_.game_minutes() / (7.0 * 1440.0)));
    last_dividend_week_ = (onboarding_.last_dividend_week >= 0)
                              ? std::max(onboarding_.last_dividend_week, clock_week)
                              : clock_week;
    onboarding_.last_dividend_week = last_dividend_week_;

    // Avoid recording a misleading $0 startup equity sample before BuckMe becomes readable.
    if (active_bank_ && active_bank_->available()) {
        portfolio_.sample_equity(market_, insider_.current_extra_spread_pct());
        initial_equity_synced_ = true;
    }

    initialized_ = true;
    publish_snapshot_locked();
    return true;
}

void HoodwinkEngine::shutdown()
{
    std::lock_guard<std::mutex> lock(engine_mutex_);
    extra_escalations_.clear();
    if (!initialized_)
        return;
    if (!save_path_.empty()) {
        std::string err;
        if (!PersistenceManager::save_state(save_path_, market_, portfolio_, insider_, &err, &onboarding_)) {
            log_error("[Hoodwink] Shutdown save failed: " + err);
        }
    }
    initialized_ = false;
}

void HoodwinkEngine::sync_live_bank_baseline()
{
    std::lock_guard<std::mutex> lock(engine_mutex_);
    if (!initialized_ || initial_equity_synced_)
        return;
    if (!active_bank_ || !active_bank_->available())
        return;

    portfolio_.sample_equity(market_, insider_.current_extra_spread_pct());
    initial_equity_synced_ = true;
    publish_snapshot_locked();
}

void HoodwinkEngine::handle_game_save_reload()
{
    std::lock_guard<std::mutex> lock(engine_mutex_);
    if (!initialized_)
        return;
    world_detector_.reset();
    last_world_game_min_ = -1.0;
    pending_game_min_delta_ = 0.0;
    was_arrested_ = false;
    if (!save_path_.empty() && std::filesystem::exists(save_path_)) {
        std::string err;
        if (PersistenceManager::load_state(save_path_, market_, portfolio_, insider_, &err, &onboarding_)) {
            apply_persisted_prefs_locked();
            log_info("[Hoodwink] Re-synced persisted state after GTA save reload.");
        }
    }
    const int32_t clock_week = static_cast<int32_t>(std::floor(market_.game_minutes() / (7.0 * 1440.0)));
    last_dividend_week_ = (onboarding_.last_dividend_week >= 0)
                              ? std::max(onboarding_.last_dividend_week, clock_week)
                              : clock_week;
    onboarding_.last_dividend_week = last_dividend_week_;
    publish_snapshot_locked();
}

bool HoodwinkEngine::handle_fib_sms_reply(int32_t reply_index, std::string* response_msg)
{
    if (reply_index == 1) {
        const auto result = execute_command(CmdRetainFibCounsel{});
        if (response_msg) {
            if (result.ok) {
                char buf[160];
                std::snprintf(buf, sizeof(buf),
                              "Counsel paid ($%.0f). FIB scrutiny dropped sharply.", -result.cash_delta);
                *response_msg = buf;
            } else {
                *response_msg = result.error;
            }
        }
        return result.ok;
    }

    std::lock_guard<std::mutex> lock(engine_mutex_);
    if (!initialized_)
        return false;

    if (reply_index == 0) {
        fib_cooling_until_game_min_ = market_.game_minutes() + 120.0;
        const double cooled = insider_.reduce_heat_from_settlement(
            18.0, real_clock_sec_,
            "Voluntary cooling-off logged — FIB Heat reduced by -18%.");
        if (response_msg) {
            *response_msg = (cooled > 0.0)
                ? "Got it. Keeping it quiet for a couple hours — FIB cooled down."
                : "Your ledger already looks clean.";
        }
        dirty_save_ = true;
        publish_snapshot_locked();
        return true;
    }
    if (reply_index == 2) {
        if (response_msg)
            *response_msg = "Noted. Financial Crimes Unit will stay on your tape.";
        return true;
    }
    return false;
}

bool HoodwinkEngine::check_hot_reload(bool force)
{
    std::lock_guard<std::mutex> lock(engine_mutex_);
    return reload_config_locked(force);
}

void HoodwinkEngine::enqueue_command(UiCommand cmd)
{
    std::lock_guard<std::mutex> lock(cmd_mutex_);
    while (cmd_queue_.size() >= kMaxQueuedCommands) {
        cmd_queue_.pop();
    }
    cmd_queue_.push(std::move(cmd));
}

bool HoodwinkEngine::enqueue_command_json(std::string_view json_text, std::string* error_out)
{
    auto cmd = parse_ui_command_json(json_text, error_out);
    if (!cmd.has_value())
        return false;
    enqueue_command(std::move(*cmd));
    return true;
}

std::vector<TradeResult> HoodwinkEngine::drain_commands()
{
    std::queue<UiCommand> local;
    {
        std::lock_guard<std::mutex> lock(cmd_mutex_);
        local.swap(cmd_queue_);
    }

    std::vector<TradeResult> results;
    while (!local.empty()) {
        results.push_back(execute_command(local.front()));
        local.pop();
    }
    return results;
}

void HoodwinkEngine::record_receipt_locked(const UiCommand& cmd, const TradeResult& res)
{
    bool is_trade_cmd = false;
    UiTradeReceipt rcpt{};
    rcpt.ok = res.ok;
    rcpt.error = res.error;
    rcpt.position_id = res.position_id;
    rcpt.filled_quantity = res.filled_quantity;
    rcpt.fill_price = res.fill_price;
    rcpt.cash_delta = res.cash_delta;
    rcpt.realized_pnl = res.realized_pnl;
    rcpt.slippage_pct = res.slippage_pct;
    rcpt.real_seconds = market_.real_seconds();

    std::visit(
        [&](const auto& c) {
            using T = std::decay_t<decltype(c)>;
            if constexpr (std::is_same_v<T, CmdBuyShares>) {
                is_trade_cmd = true;
                rcpt.client_order_id = c.client_order_id;
                rcpt.symbol = c.symbol;
                rcpt.instrument = "SHARES_BUY";
            } else if constexpr (std::is_same_v<T, CmdSellShares>) {
                is_trade_cmd = true;
                rcpt.client_order_id = c.client_order_id;
                rcpt.symbol = c.symbol;
                rcpt.instrument = "SHARES_SELL";
            } else if constexpr (std::is_same_v<T, CmdBuyOption>) {
                is_trade_cmd = true;
                rcpt.client_order_id = c.client_order_id;
                rcpt.symbol = c.symbol;
                rcpt.instrument = (c.kind == OptionKind::Call) ? "LONG_CALL" : "LONG_PUT";
            } else if constexpr (std::is_same_v<T, CmdSellCoveredCall>) {
                is_trade_cmd = true;
                rcpt.client_order_id = c.client_order_id;
                rcpt.symbol = c.symbol;
                rcpt.instrument = "COVERED_CALL";
            } else if constexpr (std::is_same_v<T, CmdSellCashSecuredPut>) {
                is_trade_cmd = true;
                rcpt.client_order_id = c.client_order_id;
                rcpt.symbol = c.symbol;
                rcpt.instrument = "CASH_SECURED_PUT";
            } else if constexpr (std::is_same_v<T, CmdBuyStraddle>) {
                is_trade_cmd = true;
                rcpt.client_order_id = c.client_order_id;
                rcpt.symbol = c.symbol;
                rcpt.instrument = "STRADDLE";
            } else if constexpr (std::is_same_v<T, CmdCloseOption>) {
                is_trade_cmd = true;
                rcpt.client_order_id = c.client_order_id;
                rcpt.position_id = (res.position_id != 0) ? res.position_id : c.position_id;
                rcpt.instrument = "CLOSE_OPTION";
                if (res.ok && !portfolio_.trade_history().empty()) {
                    rcpt.symbol = portfolio_.trade_history().front().symbol;
                } else {
                    for (const auto& op : portfolio_.option_positions()) {
                        if (op.id == c.position_id) {
                            rcpt.symbol = op.symbol;
                            break;
                        }
                    }
                }
            }
        },
        cmd);

    if (!is_trade_cmd)
        return;

    rcpt.receipt_seq = next_receipt_seq_++;
    recent_receipts_.push_front(std::move(rcpt));
    while (recent_receipts_.size() > 32) {
        recent_receipts_.pop_back();
    }
}

TradeResult HoodwinkEngine::execute_command(const UiCommand& cmd)
{
    std::lock_guard<std::mutex> lock(engine_mutex_);
    TradeResult res;
    if (!initialized_) {
        res.error = "Engine not initialized";
        return res;
    }

    const double extra_spread = insider_.current_extra_spread_pct();

    std::visit(
        [&](const auto& c) {
            using T = std::decay_t<decltype(c)>;
            if constexpr (std::is_same_v<T, CmdBuyShares>) {
                const TickerId tid = market_.catalog().find_id(c.symbol);
                if (c.max_slippage_pct > 0.0 && c.quantity > 0) {
                    const auto* st = market_.state(tid);
                    const auto* def = market_.catalog().by_id(tid);
                    if (st && def) {
                        const double raw = st->price * static_cast<double>(c.quantity);
                        const double slip_pct = compute_liquidity_slippage(
                            raw, def->liquidity_usd, bundle_.config.options.large_order_slippage_factor) * 100.0;
                        if (slip_pct > c.max_slippage_pct) {
                            res.ok = false;
                            res.slippage_pct = slip_pct;
                            res.error = "Order slippage exceeded max_slippage_pct guard";
                            res.client_order_id = c.client_order_id;
                            return;
                        }
                    }
                }
                res = portfolio_.buy_shares(market_, tid, c.quantity, extra_spread);
                res.client_order_id = c.client_order_id;
                if (res.ok) {
                    insider_.record_player_open(
                        market_.game_minutes(), real_clock_sec_, tid, false,
                        OptionKind::Call, 0.0, 0.0, res.filled_quantity, std::abs(res.cash_delta),
                        OptionSide::Long, 0);
                    char msg[192];
                    std::snprintf(
                        msg, sizeof(msg),
                        "Bought %dx $%s shares @ $%.2f ($%.0f)",
                        res.filled_quantity, c.symbol.c_str(), res.fill_price, std::abs(res.cash_delta));
                    insider_.push_hud_alert(FeedCategory::TradeFill, c.symbol, msg, real_clock_sec_);
                    dirty_save_ = true;
                }
            } else if constexpr (std::is_same_v<T, CmdSellShares>) {
                const TickerId tid = market_.catalog().find_id(c.symbol);
                if (c.max_slippage_pct > 0.0) {
                    const auto* st = market_.state(tid);
                    const auto* def = market_.catalog().by_id(tid);
                    if (st && def) {
                        int32_t sellable = 0;
                        for (const auto& sp : portfolio_.share_positions()) {
                            if (sp.ticker == tid) {
                                sellable = std::max(0, sp.quantity - sp.locked_for_calls);
                                break;
                            }
                        }
                        const int32_t qty = (c.quantity <= 0) ? sellable : std::min(c.quantity, sellable);
                        if (qty > 0) {
                            const double raw = st->price * static_cast<double>(qty);
                            const double slip_pct = compute_liquidity_slippage(
                                raw, def->liquidity_usd, bundle_.config.options.large_order_slippage_factor) * 100.0;
                            if (slip_pct > c.max_slippage_pct) {
                                res.ok = false;
                                res.slippage_pct = slip_pct;
                                res.error = "Order slippage exceeded max_slippage_pct guard";
                                res.client_order_id = c.client_order_id;
                                return;
                            }
                        }
                    }
                }
                res = portfolio_.sell_shares(market_, tid, c.quantity, extra_spread);
                res.client_order_id = c.client_order_id;
                if (res.ok) {
                    insider_.mark_ticker_shares_closed(tid);
                    insider_.record_player_share_dump(market_.game_minutes(), tid, res.cash_delta);
                    char msg[192];
                    std::snprintf(
                        msg, sizeof(msg),
                        "Sold %dx $%s shares @ $%.2f (P&L %+.0f)",
                        res.filled_quantity, c.symbol.c_str(), res.fill_price, res.realized_pnl);
                    insider_.push_hud_alert(FeedCategory::TradeFill, c.symbol, msg, real_clock_sec_);
                    if (res.realized_pnl >= 150.0) {
                        (void)insider_.record_clean_trade_relief(
                            tid, res.realized_pnl, market_.game_minutes(), real_clock_sec_);
                    }
                    dirty_save_ = true;
                }
            } else if constexpr (std::is_same_v<T, CmdBuyOption>) {
                const TickerId tid = market_.catalog().find_id(c.symbol);
                if (c.max_slippage_pct > 0.0 && c.contracts > 0 && c.strike > 0.0 && c.expiry_hours > 0.0) {
                    const auto* st = market_.state(tid);
                    const auto* def = market_.catalog().by_id(tid);
                    if (st && def) {
                        OptionPricingInputs pin{};
                        pin.spot = st->price;
                        pin.strike = c.strike;
                        pin.hours_to_expiry = c.expiry_hours;
                        pin.base_iv = st->current_iv;
                        pin.risk_free_rate = bundle_.config.sim.risk_free_rate;
                        pin.annualized_game_days = bundle_.config.sim.annualized_game_days;
                        pin.extra_spread_pct = extra_spread;
                        pin.kind = c.kind;
                        pin.multiplier = std::max(1, bundle_.config.options.contract_multiplier);
                        const OptionQuote q = price_option(pin, bundle_.config.options, tid,
                                                           market_.game_minutes() + c.expiry_hours * 60.0);
                        const double raw = q.contract_ask * static_cast<double>(c.contracts);
                        const double slip_pct = compute_liquidity_slippage(
                            raw * 3.0, def->liquidity_usd, bundle_.config.options.large_order_slippage_factor) * 100.0;
                        if (slip_pct > c.max_slippage_pct) {
                            res.ok = false;
                            res.slippage_pct = slip_pct;
                            res.error = "Order slippage exceeded max_slippage_pct guard";
                            res.client_order_id = c.client_order_id;
                            return;
                        }
                    }
                }
                res = portfolio_.buy_option(
                    market_, tid, c.kind, c.strike, c.expiry_hours, c.contracts,
                    extra_spread + market_.session_spread_adjustment(tid));
                res.client_order_id = c.client_order_id;
                if (res.ok) {
                    insider_.record_player_open(
                        market_.game_minutes(), real_clock_sec_, tid, true,
                        c.kind, c.strike, c.expiry_hours, res.filled_quantity,
                        std::abs(res.cash_delta), OptionSide::Long, res.position_id);
                    char msg[192];
                    std::snprintf(
                        msg, sizeof(msg),
                        "Bought %dx $%s $%.0f %s (%.0fH) — $%.0f",
                        res.filled_quantity, c.symbol.c_str(), c.strike,
                        option_kind_str(c.kind), c.expiry_hours, std::abs(res.cash_delta));
                    insider_.push_hud_alert(FeedCategory::TradeFill, c.symbol, msg, real_clock_sec_);
                    dirty_save_ = true;
                }
            } else if constexpr (std::is_same_v<T, CmdSellCoveredCall>) {
                const TickerId tid = market_.catalog().find_id(c.symbol);
                if (c.max_slippage_pct > 0.0 && c.contracts > 0 && c.strike > 0.0 && c.expiry_hours > 0.0) {
                    const auto* st = market_.state(tid);
                    const auto* def = market_.catalog().by_id(tid);
                    if (st && def) {
                        OptionPricingInputs pin{};
                        pin.spot = st->price;
                        pin.strike = c.strike;
                        pin.hours_to_expiry = c.expiry_hours;
                        pin.base_iv = st->current_iv;
                        pin.risk_free_rate = bundle_.config.sim.risk_free_rate;
                        pin.annualized_game_days = bundle_.config.sim.annualized_game_days;
                        pin.extra_spread_pct = extra_spread;
                        pin.kind = OptionKind::Call;
                        pin.multiplier = std::max(1, bundle_.config.options.contract_multiplier);
                        const OptionQuote q = price_option(pin, bundle_.config.options, tid,
                                                           market_.game_minutes() + c.expiry_hours * 60.0);
                        const double raw = q.contract_bid * static_cast<double>(c.contracts);
                        const double slip_pct = compute_liquidity_slippage(
                            raw * 2.5, def->liquidity_usd, bundle_.config.options.large_order_slippage_factor) * 100.0;
                        if (slip_pct > c.max_slippage_pct) {
                            res.ok = false;
                            res.slippage_pct = slip_pct;
                            res.error = "Order slippage exceeded max_slippage_pct guard";
                            res.client_order_id = c.client_order_id;
                            return;
                        }
                    }
                }
                res = portfolio_.write_covered_call(
                    market_, tid, c.strike, c.expiry_hours, c.contracts, extra_spread);
                res.client_order_id = c.client_order_id;
                if (res.ok) {
                    const double prem_notional = res.fill_price * static_cast<double>(res.filled_quantity);
                    insider_.record_player_open(
                        market_.game_minutes(), real_clock_sec_, tid, true,
                        OptionKind::Call, c.strike, c.expiry_hours, res.filled_quantity,
                        prem_notional, OptionSide::ShortCovered, res.position_id);
                    char msg[192];
                    std::snprintf(
                        msg, sizeof(msg),
                        "Sold %dx $%s $%.0f Covered Call (%.0fH) — Collected $%.0f premium",
                        res.filled_quantity, c.symbol.c_str(), c.strike, c.expiry_hours, prem_notional);
                    insider_.push_hud_alert(FeedCategory::TradeFill, c.symbol, msg, real_clock_sec_);
                    dirty_save_ = true;
                }
            } else if constexpr (std::is_same_v<T, CmdSellCashSecuredPut>) {
                const TickerId tid = market_.catalog().find_id(c.symbol);
                if (c.max_slippage_pct > 0.0 && c.contracts > 0 && c.strike > 0.0 && c.expiry_hours > 0.0) {
                    const auto* st = market_.state(tid);
                    const auto* def = market_.catalog().by_id(tid);
                    if (st && def) {
                        OptionPricingInputs pin{};
                        pin.spot = st->price;
                        pin.strike = c.strike;
                        pin.hours_to_expiry = c.expiry_hours;
                        pin.base_iv = st->current_iv;
                        pin.risk_free_rate = bundle_.config.sim.risk_free_rate;
                        pin.annualized_game_days = bundle_.config.sim.annualized_game_days;
                        pin.extra_spread_pct = extra_spread;
                        pin.kind = OptionKind::Put;
                        pin.multiplier = std::max(1, bundle_.config.options.contract_multiplier);
                        const OptionQuote q = price_option(pin, bundle_.config.options, tid,
                                                           market_.game_minutes() + c.expiry_hours * 60.0);
                        const double raw = q.contract_bid * static_cast<double>(c.contracts);
                        const double slip_pct = compute_liquidity_slippage(
                            raw * 2.5, def->liquidity_usd, bundle_.config.options.large_order_slippage_factor) * 100.0;
                        if (slip_pct > c.max_slippage_pct) {
                            res.ok = false;
                            res.slippage_pct = slip_pct;
                            res.error = "Order slippage exceeded max_slippage_pct guard";
                            res.client_order_id = c.client_order_id;
                            return;
                        }
                    }
                }
                res = portfolio_.write_cash_secured_put(
                    market_, tid, c.strike, c.expiry_hours, c.contracts, extra_spread);
                res.client_order_id = c.client_order_id;
                if (res.ok) {
                    const double prem_notional = res.fill_price * static_cast<double>(res.filled_quantity);
                    insider_.record_player_open(
                        market_.game_minutes(), real_clock_sec_, tid, true,
                        OptionKind::Put, c.strike, c.expiry_hours, res.filled_quantity,
                        prem_notional, OptionSide::ShortCashSecured, res.position_id);
                    char msg[192];
                    std::snprintf(
                        msg, sizeof(msg),
                        "Sold %dx $%s $%.0f Cash-Secured Put (%.0fH) — Collected $%.0f premium",
                        res.filled_quantity, c.symbol.c_str(), c.strike, c.expiry_hours, prem_notional);
                    insider_.push_hud_alert(FeedCategory::TradeFill, c.symbol, msg, real_clock_sec_);
                    dirty_save_ = true;
                }
            } else if constexpr (std::is_same_v<T, CmdCloseOption>) {
                TickerId pos_ticker = kInvalidTicker;
                std::string pos_symbol;
                double pos_strike = 0.0;
                OptionKind pos_kind = OptionKind::Call;
                OptionSide pos_side = OptionSide::Long;
                int32_t pos_contracts = 0;

                for (const auto& op : portfolio_.option_positions()) {
                    if (op.id == c.position_id) {
                        pos_ticker = op.ticker;
                        pos_symbol = op.symbol;
                        pos_strike = op.strike;
                        pos_kind = op.kind;
                        pos_side = op.side;
                        pos_contracts = op.contracts;

                        if (c.max_slippage_pct > 0.0) {
                            const int32_t qty = (c.contracts <= 0) ? op.contracts
                                                                   : std::min(c.contracts, op.contracts);
                            const auto* def = market_.catalog().by_id(op.ticker);
                            if (def && qty > 0) {
                                const PositionValuation val = portfolio_.value_option(op, market_, extra_spread);
                                const double unit = is_short_option(op.side)
                                                        ? val.live_quote.contract_ask
                                                        : val.live_quote.contract_bid;
                                const double slip_pct = compute_liquidity_slippage(
                                    unit * static_cast<double>(qty) * 2.0, def->liquidity_usd,
                                    bundle_.config.options.large_order_slippage_factor) * 100.0;
                                if (slip_pct > c.max_slippage_pct) {
                                    res.ok = false;
                                    res.position_id = c.position_id;
                                    res.slippage_pct = slip_pct;
                                    res.error = "Order slippage exceeded max_slippage_pct guard";
                                    res.client_order_id = c.client_order_id;
                                    return;
                                }
                            }
                        }
                        break;
                    }
                }

                res = portfolio_.close_option(market_, c.position_id, c.contracts, extra_spread);
                res.client_order_id = c.client_order_id;
                if (res.ok) {
                    const bool fully_closed = (c.contracts <= 0) || (res.filled_quantity >= pos_contracts);
                    if (fully_closed) {
                        insider_.mark_position_closed(c.position_id);
                    }
                    char msg[192];
                    std::snprintf(
                        msg, sizeof(msg),
                        "Closed %dx $%s $%.0f %s — P&L %+.0f",
                        res.filled_quantity, pos_symbol.c_str(), pos_strike,
                        is_short_option(pos_side) ? option_side_str(pos_side) : option_kind_str(pos_kind),
                        res.realized_pnl);
                    insider_.push_hud_alert(FeedCategory::TradeFill, pos_symbol, msg, real_clock_sec_);
                    if (res.realized_pnl >= 150.0 && pos_ticker != kInvalidTicker) {
                        (void)insider_.record_clean_trade_relief(
                            pos_ticker, res.realized_pnl, market_.game_minutes(), real_clock_sec_);
                    }
                    dirty_save_ = true;
                }
            } else if constexpr (std::is_same_v<T, CmdToggleWatchlist>) {
                if (market_.catalog().find_id(c.symbol) != kInvalidTicker) {
                    portfolio_.toggle_watchlist(c.symbol);
                    res.ok = true;
                    dirty_save_ = true;
                } else {
                    res.error = "Unknown symbol";
                }
            } else if constexpr (std::is_same_v<T, CmdTriggerDebugSabotage>) {
                const TickerId tid = market_.catalog().find_id(c.symbol);
                if (tid != kInvalidTicker) {
                    const double dampen = insider_.same_ticker_shock_dampen(tid);
                    market_.schedule_catalyst_shock(
                        tid, CatalystKind::DebugInjected, -std::abs(c.drop_fraction),
                        0.0, true, c.label, dampen);
                    auto headlines = market_.step(14.0, 2.0, last_is_night_, last_wanted_level_);
                    insider_.step(14.0, real_clock_sec_);
                    for (const auto& h : headlines)
                        insider_.process_headline(h, market_, real_clock_sec_);
                    for (const auto& exp : portfolio_.process_expirations(market_)) {
                        if (exp.source_position_id != 0)
                            insider_.mark_position_closed(exp.source_position_id);
                    }
                    res.ok = true;
                    dirty_save_ = true;
                } else {
                    res.error = "Unknown symbol for debug sabotage";
                }
            } else if constexpr (std::is_same_v<T, CmdTriggerDebugRebound>) {
                auto headlines = market_.trigger_recovery_pulse(c.heal_fraction);
                for (const auto& h : headlines)
                    insider_.process_headline(h, market_, real_clock_sec_);
                res.ok = true;
                dirty_save_ = true;
            } else if constexpr (std::is_same_v<T, CmdSetDebugFibHeat>) {
                insider_.debug_set_fib_heat(c.value, c.absolute, c.trigger_call,
                                            c.symbol, market_.game_minutes(), real_clock_sec_);
                res.ok = true;
                dirty_save_ = true;
            } else if constexpr (std::is_same_v<T, CmdReloadConfig>) {
                res.ok = true;
            } else if constexpr (std::is_same_v<T, CmdSetFibWantedEnabled>) {
                bundle_.config.insider.fib_heat_wanted_enabled = c.enabled;
                onboarding_.fib_wanted_override = c.enabled ? 1 : 0;
                insider_.update_config(bundle_.config);
                dirty_save_ = true;
                res.ok = true;
            } else if constexpr (std::is_same_v<T, CmdSetTargetWaypoint>) {
                std::optional<PoiAnchor> poi;
                if (!c.poi_id.empty()) {
                    poi = world_detector_.find_poi_by_id(c.poi_id);
                }
                if (!poi.has_value() && !c.symbol.empty()) {
                    poi = world_detector_.find_nearest_route_poi_for_symbol(c.symbol, last_player_pos_);
                }
                if (poi.has_value()) {
                    TargetWaypointRequest req;
                    req.symbol = c.symbol.empty() ? poi->ticker : c.symbol;
                    req.label = poi->label;
                    req.pos = poi->pos;
                    req.set_blip = true;
                    pending_waypoints_.push_back(std::move(req));
                    res.ok = true;
                } else {
                    res.error = "No mapped facility found for symbol";
                }
            } else if constexpr (std::is_same_v<T, CmdCompleteOnboarding>) {
                onboarding_.completed = true;
                onboarding_.hustle = c.hustle;
                onboarding_.tip_symbol = c.tip_symbol;
                if (active_bank_ && active_bank_->available()) {
                    onboarding_.bank_fingerprint_usd = active_bank_->get_balance();
                }
                dirty_save_ = true;
                res.ok = true;
            } else if constexpr (std::is_same_v<T, CmdResetOnboarding>) {
                onboarding_.completed = false;
                onboarding_.hustle.clear();
                onboarding_.tip_symbol.clear();
                dirty_save_ = true;
                res.ok = true;
            } else if constexpr (std::is_same_v<T, CmdSetNotificationFlag>) {
                if (c.key == "live_hud_widget_enabled") {
                    bundle_.config.notifications.live_hud_widget_enabled = c.enabled;
                    onboarding_.live_hud_widget_override = c.enabled ? 1 : 0;
                    market_.update_config(bundle_.config);
                    dirty_save_ = true;
                    res.ok = true;
                } else if (c.key == "native_phone_hud_enabled") {
                    bundle_.config.notifications.native_phone_hud_enabled = c.enabled;
                    onboarding_.native_phone_hud_override = c.enabled ? 1 : 0;
                    market_.update_config(bundle_.config);
                    dirty_save_ = true;
                    res.ok = true;
                } else if (c.key == "in_hand_3d_phone_enabled") {
                    bundle_.config.phone_3d.in_hand_rendering_enabled = c.enabled;
                    onboarding_.in_hand_3d_phone_override = c.enabled ? 1 : 0;
                    market_.update_config(bundle_.config);
                    dirty_save_ = true;
                    res.ok = true;
                } else if (c.key == "fib_sms_and_calls_enabled") {
                    bundle_.config.insider.fib_sms_and_calls_enabled = c.enabled;
                    onboarding_.fib_sms_and_calls_override = c.enabled ? 1 : 0;
                    market_.update_config(bundle_.config);
                    insider_.update_config(bundle_.config);
                    dirty_save_ = true;
                    res.ok = true;
                } else if (c.key == "mirror_to_vise_social") {
                    bundle_.config.notifications.mirror_to_vise_social = c.enabled;
                    onboarding_.mirror_to_vise_social_override = c.enabled ? 1 : 0;
                    market_.update_config(bundle_.config);
                    dirty_save_ = true;
                    res.ok = true;
                } else if (c.key == "play_phone_sound") {
                    bundle_.config.notifications.play_phone_sound = c.enabled;
                    onboarding_.play_phone_sound_override = c.enabled ? 1 : 0;
                    market_.update_config(bundle_.config);
                    dirty_save_ = true;
                    res.ok = true;
                } else if (c.key == "notify_breaking") {
                    bundle_.config.notifications.notify_breaking = c.enabled;
                    market_.update_config(bundle_.config);
                    res.ok = true;
                } else if (c.key == "notify_rival_and_supply") {
                    bundle_.config.notifications.notify_rival_and_supply = c.enabled;
                    market_.update_config(bundle_.config);
                    res.ok = true;
                } else if (c.key == "notify_unusual_flow") {
                    bundle_.config.notifications.notify_unusual_flow = c.enabled;
                    market_.update_config(bundle_.config);
                    res.ok = true;
                } else if (c.key == "notify_recovery") {
                    bundle_.config.notifications.notify_recovery = c.enabled;
                    market_.update_config(bundle_.config);
                    res.ok = true;
                } else if (c.key == "notify_fib_watch") {
                    bundle_.config.notifications.notify_fib_watch = c.enabled;
                    market_.update_config(bundle_.config);
                    res.ok = true;
                } else if (c.key == "notify_trade_fills") {
                    bundle_.config.notifications.notify_trade_fills = c.enabled;
                    market_.update_config(bundle_.config);
                    res.ok = true;
                } else {
                    res.error = "Unknown notification flag: " + c.key;
                }
            } else if constexpr (std::is_same_v<T, CmdSetSmsDigestInterval>) {
                const int32_t clamped = std::clamp(c.minutes, 0, 1440);
                bundle_.config.notifications.sms_digest_interval_minutes = clamped;
                onboarding_.sms_digest_interval_minutes = clamped;
                market_.update_config(bundle_.config);
                dirty_save_ = true;
                res.ok = true;
            } else if constexpr (std::is_same_v<T, CmdPlacePendingOrder>) {
                const TickerId tid = market_.catalog().find_id(c.symbol);
                res = portfolio_.place_pending_order(
                    market_, c.kind, tid, c.option_position_id, c.quantity, c.trigger_price);
                res.client_order_id = c.client_order_id;
                if (res.ok) {
                    char msg[192];
                    std::snprintf(msg, sizeof(msg), "Resting %s set on $%s @ $%.2f",
                                  pending_order_kind_str(c.kind), c.symbol.c_str(), c.trigger_price);
                    insider_.push_hud_alert(FeedCategory::TradeFill, c.symbol, msg, real_clock_sec_);
                    dirty_save_ = true;
                }
            } else if constexpr (std::is_same_v<T, CmdCancelPendingOrder>) {
                res.ok = portfolio_.cancel_pending_order(c.order_id);
                if (!res.ok)
                    res.error = "Pending order not found";
                else
                    dirty_save_ = true;
            } else if constexpr (std::is_same_v<T, CmdRollOption>) {
                OptionPosition snap_pos{};
                bool found = false;
                for (const auto& op : portfolio_.option_positions()) {
                    if (op.id == c.position_id) {
                        snap_pos = op;
                        found = true;
                        break;
                    }
                }
                if (!found) {
                    res.error = "Option position not found to roll";
                } else {
                    const TradeResult close_r = portfolio_.close_option(
                        market_, snap_pos.id, 0, extra_spread);
                    if (!close_r.ok) {
                        res = close_r;
                    } else {
                        insider_.mark_position_closed(snap_pos.id);
                        TradeResult open_r;
                        if (snap_pos.side == OptionSide::Long) {
                            open_r = portfolio_.buy_option(
                                market_, snap_pos.ticker, snap_pos.kind,
                                c.new_strike, c.new_expiry_hours, snap_pos.contracts, extra_spread);
                        } else if (snap_pos.side == OptionSide::ShortCovered) {
                            open_r = portfolio_.write_covered_call(
                                market_, snap_pos.ticker,
                                c.new_strike, c.new_expiry_hours, snap_pos.contracts, extra_spread);
                        } else {
                            open_r = portfolio_.write_cash_secured_put(
                                market_, snap_pos.ticker,
                                c.new_strike, c.new_expiry_hours, snap_pos.contracts, extra_spread);
                        }
                        if (open_r.ok) {
                            res = open_r;
                            res.realized_pnl = close_r.realized_pnl;
                            res.cash_delta = round2(close_r.cash_delta + open_r.cash_delta);
                            res.client_order_id = c.client_order_id;
                            insider_.record_player_open(
                                market_.game_minutes(), real_clock_sec_, snap_pos.ticker, true,
                                snap_pos.kind, c.new_strike, c.new_expiry_hours,
                                open_r.filled_quantity,
                                open_r.fill_price * static_cast<double>(open_r.filled_quantity),
                                snap_pos.side, open_r.position_id);
                            char msg[192];
                            std::snprintf(msg, sizeof(msg),
                                          "Rolled %dx $%s to $%.0f %s (%.0fH) — Close P&L %+.0f",
                                          open_r.filled_quantity, snap_pos.symbol.c_str(),
                                          c.new_strike, option_kind_str(snap_pos.kind),
                                          c.new_expiry_hours, close_r.realized_pnl);
                            insider_.push_hud_alert(FeedCategory::TradeFill, snap_pos.symbol, msg, real_clock_sec_);
                            dirty_save_ = true;
                        } else {
                            res = close_r;
                            res.error = "Closed old leg, but failed to open rolled leg: " + open_r.error;
                            res.ok = false;
                            res.client_order_id = c.client_order_id;
                            dirty_save_ = true;
                        }
                    }
                }
            } else if constexpr (std::is_same_v<T, CmdBuyStraddle>) {
                const TickerId tid = market_.catalog().find_id(c.symbol);
                const auto* st = market_.state(tid);
                if (!st || tid == kInvalidTicker) {
                    res.error = "Unknown ticker for straddle";
                } else {
                    const double strike = (c.strike >= 0.50)
                        ? c.strike
                        : std::max(1.0, std::round(st->price));
                    const double leg_spread = extra_spread + market_.session_spread_adjustment(tid);
                    const TradeResult call_r = portfolio_.buy_option(
                        market_, tid, OptionKind::Call, strike, c.expiry_hours, c.contracts, leg_spread);
                    if (!call_r.ok) {
                        res = call_r;
                    } else {
                        const TradeResult put_r = portfolio_.buy_option(
                            market_, tid, OptionKind::Put, strike, c.expiry_hours, c.contracts, leg_spread);
                        if (!put_r.ok) {
                            (void)portfolio_.close_option(market_, call_r.position_id, 0, 0.0);
                            res.ok = false;
                            res.error = "Insufficient funds for both straddle legs: " + put_r.error;
                        } else {
                            res.ok = true;
                            res.position_id = call_r.position_id;
                            res.filled_quantity = call_r.filled_quantity;
                            res.fill_price = std::round((call_r.fill_price + put_r.fill_price) * 100.0) / 100.0;
                            res.cash_delta = std::round((call_r.cash_delta + put_r.cash_delta) * 100.0) / 100.0;
                            res.client_order_id = c.client_order_id;
                            insider_.record_player_open(
                                market_.game_minutes(), real_clock_sec_, tid, true,
                                OptionKind::Call, strike, c.expiry_hours, call_r.filled_quantity,
                                std::abs(call_r.cash_delta), OptionSide::Long, call_r.position_id);
                            insider_.record_player_open(
                                market_.game_minutes(), real_clock_sec_, tid, true,
                                OptionKind::Put, strike, c.expiry_hours, put_r.filled_quantity,
                                std::abs(put_r.cash_delta), OptionSide::Long, put_r.position_id);
                            char msg[192];
                            std::snprintf(msg, sizeof(msg),
                                          "Opened %dx $%s $%.0f Straddle (%.0fH) — $%.0f",
                                          call_r.filled_quantity, c.symbol.c_str(), strike,
                                          c.expiry_hours, std::abs(res.cash_delta));
                            insider_.push_hud_alert(FeedCategory::TradeFill, c.symbol, msg, real_clock_sec_);
                            dirty_save_ = true;
                        }
                    }
                }
            } else if constexpr (std::is_same_v<T, CmdRetainFibCounsel>) {
                if (insider_.fib_heat() < 1.0) {
                    res.ok = false;
                    res.error = "Your FIB ledger is already clean";
                } else {
                    const double paid = portfolio_.pay_fib_counsel(&res.error);
                    if (paid > 0.0) {
                        (void)insider_.reduce_heat_from_settlement(
                            30.0, real_clock_sec_,
                            "Compliance counsel retained — FIB Heat scrubbed by -30%.");
                        res.ok = true;
                        res.cash_delta = -paid;
                        dirty_save_ = true;
                    }
                }
            } else if constexpr (std::is_same_v<T, CmdStartFibCoolingOff>) {
                if (fib_cooling_until_game_min_ > market_.game_minutes()) {
                    res.ok = false;
                    res.error = "Cooling-off period is already active";
                } else {
                    fib_cooling_until_game_min_ = market_.game_minutes() + 120.0;
                    (void)insider_.reduce_heat_from_settlement(
                        12.0, real_clock_sec_,
                        "Voluntary 2H cooling-off logged — FIB Heat decay doubled.");
                    res.ok = true;
                    dirty_save_ = true;
                }
            }
        },
        cmd);

    if (std::holds_alternative<CmdReloadConfig>(cmd)) {
        reload_config_locked(true);
    }

    record_receipt_locked(cmd, res);

    if (active_bank_ && active_bank_->available()) {
        portfolio_.sample_equity(market_, insider_.current_extra_spread_pct());
        initial_equity_synced_ = true;
    }
    publish_snapshot_locked();
    return res;
}

bool HoodwinkEngine::tick(double elapsed_real_seconds, const WorldObservation* world_obs)
{
    if (!initialized_)
        return false;

    // Drain any UI commands queued from render/IPC threads first so trades execute at live quotes.
    (void)drain_commands();

    bool need_fib_raid = false;
    bool should_export_json = false;
    bool should_autosave = false;
    bool should_check_hot_reload = false;

    {
        std::lock_guard<std::mutex> lock(engine_mutex_);

        const bool prev_paused = last_player_context_.game_paused;
        if (world_obs) {
            last_player_context_.game_ready = world_obs->game_ready;
            last_player_context_.in_mission_or_cutscene = world_obs->in_mission_or_cutscene;
            last_player_context_.game_paused = world_obs->game_paused;
            last_player_context_.player_dead = world_obs->player_dead;
            last_player_context_.player_arrested = world_obs->player_arrested;
            last_player_context_.player_in_combat = world_obs->player_shooting || world_obs->wanted_level >= 1;
            last_player_context_.player_driving = world_obs->player_in_vehicle;
            if (world_obs->protagonist_hash == 0xD058819Fu) {
                last_player_context_.protagonist_name = "Lucia";
            } else if (world_obs->protagonist_hash == 0x072B3FF4u) {
                last_player_context_.protagonist_name = "Jason";
            }
            if (world_obs->game_ready) {
                last_player_pos_ = world_obs->player_pos;
            }
        }

        // Skip stepping market/insider while GTA VI is paused (cached across non-poll frames!).
        if (last_player_context_.game_paused) {
            if (!prev_paused) {
                publish_snapshot_locked();
            }
            return false;
        }

        const double dt_real = std::clamp(elapsed_real_seconds, 0.0, 10.0);
        real_clock_sec_ += dt_real;
        market_accum_sec_ += dt_real;
        autosave_accum_sec_ += dt_real;
        hot_reload_accum_sec_ += dt_real;
        snapshot_export_accum_sec_ += dt_real;

        // 1) Process live GTA VI world observations -> schedule catalyst shocks!
        if (world_obs && world_obs->game_ready) {
            last_is_night_ = world_obs->is_night_time;
            last_wanted_level_ = world_obs->wanted_level;

            auto catalysts = world_detector_.process(*world_obs);
            last_nearby_poi_ = world_detector_.nearest_poi_info();
            if (bundle_.config.world.log_world_catalysts) {
                for (const auto& dline : world_detector_.drain_diagnostic_logs()) {
                    log_info(dline);
                }
            } else {
                (void)world_detector_.drain_diagnostic_logs();
            }

            for (const auto& cat : catalysts) {
                const double dampen = insider_.same_ticker_shock_dampen(cat.ticker);
                market_.schedule_catalyst_shock(
                    cat.ticker, cat.kind, cat.signed_return_impact,
                    cat.news_delay_seconds, cat.player_caused, cat.label, dampen);

                if (cat.secondary_ticker != kInvalidTicker && std::abs(cat.secondary_impact) > 1e-4) {
                    market_.schedule_catalyst_shock(
                        cat.secondary_ticker, cat.kind, cat.secondary_impact,
                        cat.news_delay_seconds + 4.0, cat.player_caused, cat.label, 1.0);
                }
                dirty_save_ = true;
            }

            // Detect Busted transition at high FIB heat -> SEC/FIB civil disgorgement fine!
            if (!was_arrested_ && world_obs->player_arrested &&
                bundle_.config.insider.enabled &&
                insider_.fib_heat() >= bundle_.config.insider.heat_scrutiny_threshold) {
                const double pct = std::clamp(bundle_.config.insider.fib_disgorgement_pct, 0.0, 0.50);
                const double avail_cash = std::max(0.0, portfolio_.cash_available() + portfolio_.pending_credit_usd());
                const double base_amt = (portfolio_.realized_pnl_total() > 0.0)
                                            ? portfolio_.realized_pnl_total()
                                            : (avail_cash * 0.50);
                const double fine_usd = round2(std::min(base_amt * pct, avail_cash * 0.25));
                if (fine_usd >= 1.0) {
                    const double collected = portfolio_.apply_fib_disgorgement_fine(fine_usd, nullptr);
                    if (collected > 0.0) {
                        (void)insider_.reduce_heat_from_settlement(32.0, real_clock_sec_, "");
                        FibEscalationEvent fev{};
                        fev.kind = FibEscalationKind::DisgorgementFine;
                        fev.symbol = "FIB";
                        fev.heat = insider_.fib_heat();
                        fev.fine_usd = collected;
                        fev.wanted_stars = 0;
                        extra_escalations_.push_back(std::move(fev));
                        char msg[192];
                        std::snprintf(
                            msg, sizeof(msg),
                            "FIB SEC Disgorgement Fine: $%.0f seized upon arrest (Heat cooled to %.0f%%).",
                            collected, insider_.fib_heat());
                        insider_.push_hud_alert(FeedCategory::FibWatch, "FIB", msg, real_clock_sec_);
                        dirty_save_ = true;
                        publish_snapshot_locked();
                    }
                }
            }
            was_arrested_ = world_obs->player_arrested;

            // Accumulate GTA clock delta across 0.35s world polls so small ticks are never dropped!
            if (last_world_game_min_ >= 0.0 && world_obs->game_minutes >= last_world_game_min_) {
                pending_game_min_delta_ += (world_obs->game_minutes - last_world_game_min_);
            }
            last_world_game_min_ = world_obs->game_minutes;
        }

        const bool is_night = last_is_night_;
        const int32_t wanted = last_wanted_level_;

        // 2) Step market simulation (on real tick cadence or game-clock catch-up on sleep).
        const double tick_interval = std::max(0.25, bundle_.config.sim.tick_interval_real_seconds);
        const bool time_skip = pending_game_min_delta_ >= 8.0;

        if (market_accum_sec_ >= tick_interval || time_skip) {
            const double step_real = market_accum_sec_;
            market_accum_sec_ = 0.0;

            const double consumed_gm = pending_game_min_delta_;
            pending_game_min_delta_ = 0.0;

            // Default GTA VI pacing: ~1 game minute per 5 real seconds (or accumulated live clock delta).
            const double step_gm = (consumed_gm > 0.05)
                                       ? consumed_gm
                                       : (step_real / 5.0);
            const double clamped_gm = std::clamp(
                step_gm, 0.0, static_cast<double>(bundle_.config.sim.max_catchup_game_minutes));

            auto emit_expiry_alerts = [&](const std::vector<ClosedTradeRecord>& settled) {
                for (const auto& rec : settled) {
                    if (rec.source_position_id != 0) {
                        insider_.mark_position_closed(rec.source_position_id);
                    }
                    if (is_short_option(rec.option_side) && rec.reason == "expiry_otm" && rec.realized_pnl >= 150.0) {
                        const TickerId tid = market_.catalog().find_id(rec.symbol);
                        if (tid != kInvalidTicker) {
                            (void)insider_.record_clean_trade_relief(
                                tid, rec.realized_pnl, market_.game_minutes(), real_clock_sec_);
                        }
                    }
                    char msg[224];
                    if (rec.reason == "assigned_call") {
                        std::snprintf(
                            msg, sizeof(msg),
                            "%dx $%s $%.0f Covered Call assigned — Shares called away for $%.0f (+$%.0f premium kept)",
                            rec.quantity, rec.symbol.c_str(), rec.strike, rec.exit_value, rec.entry_value);
                    } else if (rec.reason == "assigned_put") {
                        std::snprintf(
                            msg, sizeof(msg),
                            "%dx $%s $%.0f Cash-Secured Put assigned — Acquired shares at $%.0f (+$%.0f premium kept)",
                            rec.quantity, rec.symbol.c_str(), rec.strike, rec.strike, rec.entry_value);
                    } else if (rec.reason == "assigned_cash_settled") {
                        std::snprintf(
                            msg, sizeof(msg),
                            "%dx $%s $%.0f %s assigned (Cash Settled) — Obligation $%.0f (P&L %+.0f)",
                            rec.quantity, rec.symbol.c_str(), rec.strike,
                            option_side_str(rec.option_side), rec.exit_value, rec.realized_pnl);
                    } else if (is_short_option(rec.option_side) && rec.reason == "expiry_otm") {
                        std::snprintf(
                            msg, sizeof(msg),
                            "%dx $%s $%.0f %s expired OTM — Kept full $%.0f premium!",
                            rec.quantity, rec.symbol.c_str(), rec.strike,
                            option_side_str(rec.option_side), rec.realized_pnl);
                    } else {
                        std::snprintf(
                            msg, sizeof(msg),
                            "%dx $%s $%.0f %s expired (%s) — Payout $%.0f (P&L %+.0f)",
                            rec.quantity, rec.symbol.c_str(), rec.strike,
                            option_kind_str(rec.option_kind),
                            rec.reason == "expiry_itm" ? "ITM Cash Settled" : "OTM",
                            rec.exit_value, rec.realized_pnl);
                    }
                    insider_.push_hud_alert(FeedCategory::TradeFill, rec.symbol, msg, real_clock_sec_);
                    dirty_save_ = true;
                }
            };

            auto has_due_expiry = [&]() noexcept -> bool {
                const double now_gm = market_.game_minutes();
                for (const auto& op : portfolio_.option_positions()) {
                    if (op.expiry_game_minutes <= now_gm)
                        return true;
                }
                return false;
            };

            // Chronological stepping on sleep/time-skips so option expirations settle at exact expiry bars.
            auto process_resting_and_dividends = [&]() {
                const auto order_count = portfolio_.pending_orders().size();
                const auto triggered = portfolio_.process_pending_orders(
                    market_, insider_.current_extra_spread_pct());
                if (portfolio_.pending_orders().size() != order_count)
                    dirty_save_ = true;
                for (const auto& exec : triggered) {
                    if (!exec.result.ok) {
                        insider_.push_hud_alert(FeedCategory::Market, exec.order.symbol,
                            std::string(pending_order_kind_str(exec.order.kind)) + " on $" +
                            exec.order.symbol + " canceled: " + exec.result.error, real_clock_sec_);
                        continue;
                    }
                    if (exec.order.kind == PendingOrderKind::PriceAlertAbove ||
                        exec.order.kind == PendingOrderKind::PriceAlertBelow) {
                        char msg[192];
                        std::snprintf(msg, sizeof(msg),
                                      "Price Alert: $%s crossed %s $%.2f (now $%.2f)",
                                      exec.order.symbol.c_str(),
                                      exec.order.kind == PendingOrderKind::PriceAlertAbove ? "above" : "below",
                                      exec.order.trigger_price,
                                      exec.result.fill_price);
                        insider_.push_hud_alert(FeedCategory::Market, exec.order.symbol, msg, real_clock_sec_);
                        dirty_save_ = true;
                        continue;
                    }
                    if (exec.order.kind == PendingOrderKind::ShareLimitBuy) {
                        insider_.record_player_open(
                            market_.game_minutes(), real_clock_sec_, exec.order.ticker, false,
                            OptionKind::Call, 0.0, 0.0, exec.result.filled_quantity,
                            std::abs(exec.result.cash_delta), OptionSide::Long, 0);
                    } else if (exec.order.kind == PendingOrderKind::OptionTakeProfit ||
                               exec.order.kind == PendingOrderKind::OptionStopLoss) {
                        insider_.mark_position_closed(exec.order.option_position_id);
                    } else if (exec.order.kind == PendingOrderKind::ShareTakeProfit ||
                               exec.order.kind == PendingOrderKind::ShareStopLoss) {
                        insider_.mark_ticker_shares_closed(exec.order.ticker);
                    }
                    char msg[192];
                    std::snprintf(msg, sizeof(msg),
                                  "%s triggered on $%s (%dx @ $%.2f, P&L %+.0f)",
                                  pending_order_kind_str(exec.order.kind),
                                  exec.order.symbol.c_str(),
                                  exec.result.filled_quantity,
                                  exec.result.fill_price,
                                  exec.result.realized_pnl);
                    insider_.push_hud_alert(FeedCategory::TradeFill, exec.order.symbol, msg, real_clock_sec_);
                    if (exec.result.realized_pnl >= 150.0) {
                        (void)insider_.record_clean_trade_relief(
                            exec.order.ticker, exec.result.realized_pnl,
                            market_.game_minutes(), real_clock_sec_);
                    }
                    dirty_save_ = true;
                }

                const int32_t cur_week = static_cast<int32_t>(std::floor(market_.game_minutes() / (7.0 * 1440.0)));
                if (cur_week > last_dividend_week_) {
                    last_dividend_week_ = cur_week;
                    onboarding_.last_dividend_week = cur_week;
                    for (const auto& div : portfolio_.pay_weekly_dividends(market_)) {
                        char msg[192];
                        std::snprintf(msg, sizeof(msg),
                                      "Weekly dividend: +$%.2f credited from %dx $%s shares",
                                      div.payout_usd, div.shares, div.symbol.c_str());
                        insider_.push_hud_alert(FeedCategory::TradeFill, div.symbol, msg, real_clock_sec_);
                        dirty_save_ = true;
                    }
                }
            };

            auto handle_headline_with_cooling = [&](const MarketHeadlineEvent& h) {
                const auto assessment = insider_.process_headline(h, market_, real_clock_sec_);
                if (assessment.is_insider_play && fib_cooling_until_game_min_ > market_.game_minutes()) {
                    // Breached voluntary cooling-off promise: cancel bonus decay and flag sternly.
                    fib_cooling_until_game_min_ = -1.0;
                    const auto* hdef = market_.catalog().by_id(h.primary_ticker);
                    const std::string hsym = hdef ? hdef->symbol : "MKT";
                    insider_.push_hud_alert(
                        FeedCategory::FibWatch, hsym,
                        "Cooling-off promise violated on $" + hsym + " — FIB scrutiny intensified.",
                        real_clock_sec_);
                }
                dirty_save_ = true;
            };

            auto step_insider_with_cooling = [&](double gm_step) {
                const bool cooling_active = (fib_cooling_until_game_min_ > market_.game_minutes());
                insider_.step(cooling_active ? (gm_step * 2.0) : gm_step, real_clock_sec_);
                if (cooling_active && market_.game_minutes() >= fib_cooling_until_game_min_) {
                    fib_cooling_until_game_min_ = -1.0;
                }
            };

            if (time_skip || clamped_gm > 2.0) {
                const int steps = std::max(1, static_cast<int>(std::ceil(clamped_gm / 2.0)));
                const double dt_min = clamped_gm / static_cast<double>(steps);
                const double dt_real_sub = step_real / static_cast<double>(steps);
                for (int i = 0; i < steps; ++i) {
                    market_.advance_shock_delays(dt_real_sub, dt_min, time_skip);
                    auto headlines = market_.step_substep(dt_min, is_night, wanted);
                    for (const auto& h : headlines) {
                        handle_headline_with_cooling(h);
                    }
                    step_insider_with_cooling(dt_min);
                    if (has_due_expiry()) {
                        emit_expiry_alerts(portfolio_.process_expirations(market_));
                    }
                    process_resting_and_dividends();
                }
            } else {
                auto headlines = market_.step(clamped_gm, step_real, is_night, wanted);
                step_insider_with_cooling(clamped_gm);
                for (const auto& h : headlines) {
                    handle_headline_with_cooling(h);
                }
                if (has_due_expiry()) {
                    emit_expiry_alerts(portfolio_.process_expirations(market_));
                }
                process_resting_and_dividends();
            }

            if (portfolio_.flush_pending_settlements()) {
                dirty_save_ = true;
            }
            if (active_bank_ && active_bank_->available()) {
                portfolio_.sample_equity(market_, insider_.current_extra_spread_pct());
                initial_equity_synced_ = true;
            }
            publish_snapshot_locked();
        }

        if (insider_.consume_pending_raid_wanted()) {
            need_fib_raid = true;
        }

        if (bundle_.config.hot_reload.enabled &&
            hot_reload_accum_sec_ >= bundle_.config.hot_reload.check_interval_real_seconds) {
            hot_reload_accum_sec_ = 0.0;
            should_check_hot_reload = true;
        }

        if (dirty_save_ && !save_path_.empty() &&
            autosave_accum_sec_ >= bundle_.config.settlement.autosave_interval_real_seconds) {
            autosave_accum_sec_ = 0.0;
            should_autosave = true;
            dirty_save_ = false;
        }

        if (bundle_.config.settlement.export_ui_snapshot_json &&
            snapshot_export_accum_sec_ >= bundle_.config.settlement.ui_snapshot_export_interval_seconds) {
            snapshot_export_accum_sec_ = 0.0;
            should_export_json = true;
        }
    }

    if (should_check_hot_reload) {
        check_hot_reload(false);
    }
    if (should_autosave) {
        std::string err;
        if (!save_now(&err)) {
            log_error("[Hoodwink] Autosave failed: " + err);
            std::lock_guard<std::mutex> lock(engine_mutex_);
            dirty_save_ = true;
        }
    }
    if (should_export_json && !save_path_.empty()) {
        const auto snap_path = save_path_.parent_path() / "hoodwink_snapshot.json";
        (void)export_snapshot_json(snap_path);
    }

    return need_fib_raid;
}

void HoodwinkEngine::publish_snapshot_locked()
{
    // Writers hold engine_mutex_. Advertise the revision only after its snapshot is ready.
    const uint64_t next_rev = revision_.load(std::memory_order_relaxed) + 1;
    std::vector<UiTradeReceipt> receipts(recent_receipts_.begin(), recent_receipts_.end());
    const double cool_rem = std::max(0.0, fib_cooling_until_game_min_ - market_.game_minutes());
    auto snap = build_ui_snapshot(
        next_rev, market_, portfolio_, insider_,
        &last_nearby_poi_, &last_player_context_, &receipts,
        onboarding_.completed, onboarding_.hustle, onboarding_.tip_symbol,
        &world_detector_, cool_rem, &last_player_pos_);
    std::lock_guard<std::mutex> slock(snap_mutex_);
    published_snapshot_ = std::move(snap);
    revision_.store(next_rev, std::memory_order_release);
}

std::shared_ptr<const UiSnapshot> HoodwinkEngine::snapshot() const
{
    std::lock_guard<std::mutex> slock(snap_mutex_);
    return published_snapshot_;
}

UiOptionChainView HoodwinkEngine::option_chain(std::string_view symbol,
                                               OptionKind kind,
                                               double expiry_hours,
                                               int32_t half_strike_count) const
{
    std::lock_guard<std::mutex> lock(engine_mutex_);
    const TickerId tid = market_.catalog().find_id(symbol);
    return build_option_chain_view(market_, insider_, tid, kind, expiry_hours, half_strike_count);
}

std::vector<FibEscalationEvent> HoodwinkEngine::drain_fib_escalations()
{
    std::lock_guard<std::mutex> lock(engine_mutex_);
    auto out = insider_.drain_escalation_events();
    for (auto& ev : extra_escalations_) {
        out.push_back(std::move(ev));
    }
    extra_escalations_.clear();
    return out;
}

std::vector<TargetWaypointRequest> HoodwinkEngine::drain_waypoint_requests()
{
    std::lock_guard<std::mutex> lock(engine_mutex_);
    std::vector<TargetWaypointRequest> out;
    out.swap(pending_waypoints_);
    return out;
}

EngineConfig HoodwinkEngine::config_copy() const
{
    std::lock_guard<std::mutex> lock(engine_mutex_);
    return bundle_.config;
}

std::vector<HudAlert> HoodwinkEngine::recent_alerts_copy() const
{
    std::lock_guard<std::mutex> lock(engine_mutex_);
    return std::vector<HudAlert>(insider_.hud_alerts().begin(), insider_.hud_alerts().end());
}

std::vector<FeedPost> HoodwinkEngine::feed_copy() const
{
    std::lock_guard<std::mutex> lock(engine_mutex_);
    return std::vector<FeedPost>(insider_.feed().begin(), insider_.feed().end());
}

bool HoodwinkEngine::onboarding_completed() const
{
    std::lock_guard<std::mutex> lock(engine_mutex_);
    return onboarding_.completed;
}

bool HoodwinkEngine::save_now(std::string* error_out) const
{
    std::lock_guard<std::mutex> lock(engine_mutex_);
    if (!initialized_ || save_path_.empty()) {
        if (error_out)
            *error_out = "save path not configured";
        return false;
    }
    return PersistenceManager::save_state(save_path_, market_, portfolio_, insider_, error_out, &onboarding_);
}

bool HoodwinkEngine::export_snapshot_json(const std::filesystem::path& path,
                                          std::string* error_out) const
{
    auto snap = snapshot();
    if (!snap)
        return false;
    return JsonValue::save_file_atomic(path, snapshot_to_json(*snap), false, error_out);
}

} // namespace hoodwink
