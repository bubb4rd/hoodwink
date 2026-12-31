#include "ui_overlay_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace hoodwink {

namespace {

std::string fmt_desk_whole_usd(double amount, bool signed_mode)
{
    const bool neg = amount < -0.5;
    const long long whole = static_cast<long long>(std::llround(std::abs(amount)));
    const std::string digits = std::to_string(whole);
    std::string out;
    out.reserve(digits.size() + digits.size() / 3u + 4u);
    if (neg) {
        out.push_back('-');
    } else if (signed_mode && whole > 0) {
        out.push_back('+');
    }
    out.push_back('$');
    const size_t n = digits.size();
    for (size_t i = 0; i < n; ++i) {
        if (i > 0u && ((n - i) % 3u) == 0u)
            out.push_back(',');
        out.push_back(digits[i]);
    }
    return out;
}

std::string fmt_desk_pct(double pct)
{
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%+.1f%%", pct);
    return std::string(buf);
}

} // namespace

float HoodwinkOverlay::measure_desk_brand(LayoutCtx& ui, std::string_view symbol, float height) const
{
    if (symbol.empty())
        return 0.0f;
    if (symbol == "BKM" || symbol == "BUCK") {
        float tw = 0.0f, th = 0.0f;
        ui.measure_text("BuckMe", 13.0f, VISE_TEXT_WEIGHT_BOLD, tw, th);
        return (logos_.has_image("BUCKME_ICON") ? 22.5f : 0.0f) + tw;
    }
    const std::string wm_key = wordmark_key_for_symbol(symbol, true);
    if (!wm_key.empty()) {
        if (const RgbaImage* img = logos_.find_image(wm_key); img && img->valid()) {
            const float aspect = static_cast<float>(img->width) / static_cast<float>(img->height);
            return std::min(74.0f, height * aspect);
        }
    }
    float tw = 0.0f, th = 0.0f;
    ui.measure_text(symbol, 13.0f, VISE_TEXT_WEIGHT_BOLD, tw, th);
    const bool has_ic = logos_.has_image(symbol);
    return (has_ic ? 21.5f : 0.0f) + tw;
}

float HoodwinkOverlay::draw_desk_brand(LayoutCtx& ui, std::string_view symbol,
                                       float x, float y, float line_h)
{
    if (symbol.empty())
        return 0.0f;

    // BuckMe always uses the iconic rounded purple app icon with white 'b' (BUCKME_ICON).
    if (symbol == "BKM" || symbol == "BUCK") {
        float cx = x;
        constexpr float kDisc = 18.0f;
        const float dy = y + (line_h - kDisc) * 0.5f;
        if (logos_.draw_logo(ui.draw, "BUCKME_ICON", ui.sx(cx), ui.sy(dy),
                             ui.sv(kDisc), ui.sv(kDisc), ui.eff_alpha(1.0f), true)) {
            cx += kDisc + 5.0f;
        }
        float tw = 0.0f, th = 0.0f;
        ui.measure_text("BuckMe", 13.0f, VISE_TEXT_WEIGHT_BOLD, tw, th);
        ui.text_in_box(cx, y, tw + 4.0f, line_h, "BuckMe", 13.0f, VISE_TEXT_WEIGHT_BOLD,
                       ui::rgb_hex(0x1A1D24), VISE_TEXT_ALIGN_LEFT);
        return (cx - x) + tw;
    }

    const float wm_h = 15.5f;
    const float wm_y = y + (line_h - wm_h) * 0.5f;
    const float drawn_wm = draw_wordmark(ui, symbol, x, wm_y, wm_h, 74.0f, 1.0f, true);
    if (drawn_wm > 0.5f) {
        return drawn_wm;
    }

    // Fallback for tickers without a wordmark PNG (e.g. LTD): crisp circular brand disc + bold ticker.
    float cx = x;
    const std::string cir_key = logos_.ensure_circle_logo(symbol);
    if (!cir_key.empty()) {
        constexpr float kDisc = 17.0f;
        const float dy = y + (line_h - kDisc) * 0.5f;
        if (logos_.draw_logo(ui.draw, cir_key, ui.sx(cx), ui.sy(dy),
                             ui.sv(kDisc), ui.sv(kDisc), ui.eff_alpha(1.0f), true)) {
            cx += kDisc + 4.5f;
        }
    }
    float tw = 0.0f, th = 0.0f;
    ui.measure_text(symbol, 13.0f, VISE_TEXT_WEIGHT_BOLD, tw, th);
    ui.text_in_box(cx, y, tw + 4.0f, line_h, symbol, 13.0f, VISE_TEXT_WEIGHT_BOLD,
                   ui::rgb_hex(0x1A1D24), VISE_TEXT_ALIGN_LEFT);
    return (cx - x) + tw;
}

// ============================================================================
// GTA VI Native-Style Bottom-Right Hoodwink Desk Incoming Text Bubble
// ============================================================================
void HoodwinkOverlay::render_desk_sms_bubble(const vise_draw_api_v1& draw,
                                             const OverlayInputState& input,
                                             float vw, float vh,
                                             bool is_live_mouse)
{
    if (!desk_sms_active_) {
        if (desk_sms_queue_.empty())
            return;
        desk_sms_current_ = std::move(desk_sms_queue_.front());
        desk_sms_queue_.pop_front();
        desk_sms_active_ = true;
        desk_sms_elapsed_sec_ = is_live_mouse ? 0.0f : 0.6f; // Offline preview snaps fully visible
    }

    if (is_live_mouse) {
        desk_sms_elapsed_sec_ += last_dt_;
    }

    constexpr float kEnterSec = 0.28f;
    constexpr float kFadeSec = 0.85f;
    const float hold_sec = std::max(1.5f, desk_sms_current_.duration_sec);
    const float total_sec = hold_sec + kFadeSec;

    if (desk_sms_elapsed_sec_ >= total_sec) {
        desk_sms_active_ = false;
        if (!desk_sms_queue_.empty()) {
            desk_sms_current_ = std::move(desk_sms_queue_.front());
            desk_sms_queue_.pop_front();
            desk_sms_active_ = true;
            desk_sms_elapsed_sec_ = 0.0f;
        } else {
            return;
        }
    }

    const float enter_t = ui::anim::clamp01(desk_sms_elapsed_sec_ / kEnterSec);
    const float enter_e = ui::anim::ease_out_cubic(enter_t);
    float alpha = enter_e;
    if (desk_sms_elapsed_sec_ > hold_sec) {
        alpha = std::clamp(1.0f - (desk_sms_elapsed_sec_ - hold_sec) / kFadeSec, 0.0f, 1.0f);
    }
    if (alpha <= 0.01f)
        return;

    const DeskSmsMessage& msg = desk_sms_current_;
    const float s = std::clamp(std::min(vh / 920.0f, vw / 1600.0f), 0.90f, 1.85f);
    // Compact GTA VI native incoming-text proportions (matches GTA VI's ~248px speech bubble)
    const float bubble_w = 248.0f;

    float bubble_h = 98.0f;
    switch (msg.kind) {
    case DeskSmsKind::PortfolioDigest: {
        int rows = 1; // Equity row
        if (msg.open_count > 0 && !msg.lead_symbol.empty()) ++rows;
        if (!msg.top1_symbol.empty()) ++rows;
        bubble_h = 44.0f + static_cast<float>(rows) * 23.0f;
        break;
    }
    case DeskSmsKind::MarketCheck:
        bubble_h = 104.0f;
        break;
    case DeskSmsKind::TradeFill:
        bubble_h = 92.0f;
        break;
    case DeskSmsKind::FibCompliance:
        bubble_h = 114.0f;
        break;
    }

    const float slide_y = (1.0f - enter_e) * 12.0f;
    const float ox = std::max(16.0f, vw - (bubble_w + 24.0f) * s);
    const float oy = std::max(16.0f, vh - (bubble_h + 132.0f) * s + slide_y * s);
    LayoutCtx ui{draw, input, ox, oy, s, false, is_live_mouse, true, alpha};

    // High-contrast ink palette tuned for GTA VI's 80% translucent frosted gray bubble
    const ui::Color kInk        = ui::rgb_hex(0x16181D);
    const ui::Color kInkStrong  = ui::rgb_hex(0x0D0F13);
    const ui::Color kInkMuted   = ui::rgb_hex(0x4A4F5A);
    const ui::Color kUpInk      = ui::rgb_hex(0x046C3E);
    const ui::Color kDownInk    = ui::rgb_hex(0xB81D32);
    const ui::Color kWarnInk    = ui::rgb_hex(0xA24200);

    // Seamless 2x-retina RGBA8 GTA VI speech bubble (single unified alpha across body + bottom-left tail,
    // zero floating artifacts, zero glowing white rim, exact 80% translucent frosted cool gray).
    const float tail_pad = std::max(4.0f, bubble_w * 0.020f);
    const uint32_t tex_w = static_cast<uint32_t>(std::lround((bubble_w + tail_pad + 2.0f) * 2.0f));
    const uint32_t tex_h = static_cast<uint32_t>(std::lround((bubble_h + 2.0f) * 2.0f));
    const std::string bubble_key = logos_.ensure_gta_sms_bubble(tex_w, tex_h);
    const bool drew_bubble = !bubble_key.empty() &&
        logos_.draw_logo(ui.draw, bubble_key,
                         ui.sx(-tail_pad), ui.sy(-1.0f),
                         ui.sv(bubble_w + tail_pad + 2.0f), ui.sv(bubble_h + 2.0f),
                         ui.eff_alpha(1.0f), true);
    if (!drew_bubble) {
        ui.rect(0.0f, 0.0f, bubble_w, bubble_h, ui::rgb_hex(0xD2D5D9, 0.80f), 7.5f);
    }

    // ---------- Sender Header Row (Circular Hoodwink Logo + "Hoodwink Desk" + Text-Only Status) ----------
    constexpr float kPadX = 11.0f;
    const bool drew_circle = logos_.draw_logo(
        ui.draw, "HOODWINK_APP", ui.sx(kPadX), ui.sy(9.5f),
        ui.sv(20.0f), ui.sv(20.0f), ui.eff_alpha(1.0f), true);
    if (!drew_circle) {
        ui.circle(kPadX + 10.0f, 19.5f, 10.0f, ui::kMint);
        ui.line(kPadX + 4.5f, 17.0f, kPadX + 7.2f, 23.0f, ui::kNight, 1.9f);
        ui.line(kPadX + 7.2f, 23.0f, kPadX + 10.0f, 17.5f, ui::kNight, 1.9f);
        ui.line(kPadX + 10.0f, 17.5f, kPadX + 12.6f, 23.0f, ui::kNight, 1.9f);
        ui.line(kPadX + 12.6f, 23.0f, kPadX + 15.8f, 15.5f, ui::kNight, 1.9f);
    }

    ui.text_in_box(kPadX + 26.0f, 10.0f, 138.0f, 19.0f, "Hoodwink Desk",
                   13.5f, VISE_TEXT_WEIGHT_BOLD, kInk, VISE_TEXT_ALIGN_LEFT);

    if (msg.kind == DeskSmsKind::TradeFill) {
        ui.text_in_box(bubble_w - 76.0f, 10.5f, 65.0f, 18.0f, "FILLED",
                       11.5f, VISE_TEXT_WEIGHT_BOLD, kUpInk, VISE_TEXT_ALIGN_RIGHT);
    } else if (msg.fib_heat_pct >= 40) {
        const std::string fib_lbl = "FIB " + std::to_string(std::clamp(msg.fib_heat_pct, 0, 100)) + "%";
        ui.text_in_box(bubble_w - 82.0f, 10.5f, 71.0f, 18.0f, fib_lbl,
                       11.5f, VISE_TEXT_WEIGHT_BOLD, kWarnInk, VISE_TEXT_ALIGN_RIGHT);
    }

    // Inline flow cursor helper (zero background pills, crisp tabular numbers, inline brand marks)
    auto draw_span = [&](float& cx, float y, float lh, std::string_view txt,
                         float px, int32_t weight, ui::Color col, float gap_after = 5.0f) {
        if (txt.empty())
            return;
        float tw = 0.0f, th = 0.0f;
        ui.measure_text(txt, px, weight, tw, th);
        const float max_rem = std::max(8.0f, (bubble_w - kPadX) - cx);
        const float draw_w = std::min(tw + 3.0f, max_rem);
        ui.text_in_box(cx, y, draw_w, lh, txt, px, weight, col, VISE_TEXT_ALIGN_LEFT);
        cx += std::min(tw, max_rem) + gap_after;
    };

    float ry = 36.0f;
    constexpr float kRowH = 21.0f;
    constexpr float kRowStep = 23.0f;

    switch (msg.kind) {
    case DeskSmsKind::PortfolioDigest: {
        // Line 1: Equity $2,725,775 +$328,000
        float cx = kPadX;
        draw_span(cx, ry, kRowH, "Equity", 12.5f, VISE_TEXT_WEIGHT_REGULAR, kInkMuted, 5.0f);
        draw_span(cx, ry - 0.5f, kRowH, fmt_desk_whole_usd(msg.equity_usd, false),
                  14.0f, VISE_TEXT_WEIGHT_BOLD, kInkStrong, 6.0f);
        const ui::Color pnl_col = (msg.pnl_usd >= -0.5) ? kUpInk : kDownInk;
        draw_span(cx, ry, kRowH, fmt_desk_whole_usd(msg.pnl_usd, true),
                  12.5f, VISE_TEXT_WEIGHT_BOLD, pnl_col, 0.0f);
        ry += kRowStep;

        // Line 2: [XERO GAS] +$328,000 (1 open)
        if (msg.open_count > 0 && !msg.lead_symbol.empty()) {
            cx = kPadX;
            const float bw = draw_desk_brand(ui, msg.lead_symbol, cx, ry, kRowH);
            cx += bw + 6.0f;
            const ui::Color lp_col = (msg.lead_pnl_usd >= -0.5) ? kUpInk : kDownInk;
            draw_span(cx, ry, kRowH, fmt_desk_whole_usd(msg.lead_pnl_usd, true),
                      12.5f, VISE_TEXT_WEIGHT_BOLD, lp_col, 5.0f);
            const std::string open_txt = "(" + std::to_string(msg.open_count) + " open)";
            draw_span(cx, ry, kRowH, open_txt, 12.0f, VISE_TEXT_WEIGHT_REGULAR, kInkMuted, 0.0f);
            ry += kRowStep;
        }

        // Line 3: Top [Y VICE CITY] +21.5%
        if (!msg.top1_symbol.empty()) {
            cx = kPadX;
            draw_span(cx, ry, kRowH, "Top", 12.5f, VISE_TEXT_WEIGHT_REGULAR, kInkMuted, 5.5f);
            const float bw = draw_desk_brand(ui, msg.top1_symbol, cx, ry, kRowH);
            cx += bw + 6.0f;
            const ui::Color mv_col = (msg.top1_pct >= 0.0) ? kUpInk : kDownInk;
            draw_span(cx, ry, kRowH, fmt_desk_pct(msg.top1_pct),
                      12.5f, VISE_TEXT_WEIGHT_BOLD, mv_col, 0.0f);
        }
        break;
    }

    case DeskSmsKind::MarketCheck: {
        // Line 1: [RON] -15.0%
        float cx = kPadX;
        if (!msg.top1_symbol.empty()) {
            cx += draw_desk_brand(ui, msg.top1_symbol, cx, ry, kRowH) + 6.0f;
            draw_span(cx, ry, kRowH, fmt_desk_pct(msg.top1_pct),
                      12.5f, VISE_TEXT_WEIGHT_BOLD, (msg.top1_pct >= 0.0) ? kUpInk : kDownInk, 7.0f);
        }
        if (!msg.top2_symbol.empty() && cx < bubble_w - 86.0f) {
            cx += draw_desk_brand(ui, msg.top2_symbol, cx, ry, kRowH) + 5.0f;
            draw_span(cx, ry, kRowH, fmt_desk_pct(msg.top2_pct),
                      12.5f, VISE_TEXT_WEIGHT_BOLD, (msg.top2_pct >= 0.0) ? kUpInk : kDownInk, 0.0f);
        }
        ry += kRowStep + 5.0f;

        // Line 2: [purple b] BuckMe $1,948,774
        cx = kPadX;
        cx += draw_desk_brand(ui, "BKM", cx, ry, kRowH) + 6.5f;
        draw_span(cx, ry - 0.5f, kRowH, fmt_desk_whole_usd(msg.cash_usd, false),
                  14.0f, VISE_TEXT_WEIGHT_BOLD, kInkStrong, 0.0f);
        break;
    }

    case DeskSmsKind::TradeFill: {
        // Line 1: Bought 5x [RON] $45P (2D)
        float cx = kPadX;
        draw_span(cx, ry, kRowH, msg.fill_action.empty() ? "Filled" : msg.fill_action,
                  12.5f, VISE_TEXT_WEIGHT_BOLD, kInk, 5.5f);
        if (!msg.fill_symbol.empty()) {
            cx += draw_desk_brand(ui, msg.fill_symbol, cx, ry, kRowH) + 5.5f;
        }
        if (!msg.fill_detail.empty()) {
            draw_span(cx, ry, kRowH, msg.fill_detail, 12.5f, VISE_TEXT_WEIGHT_BOLD, kInkStrong, 0.0f);
        }
        ry += kRowStep + 3.0f;

        // Line 2: $2.84 each · $1,420 total
        cx = kPadX;
        if (msg.fill_unit_price > 0.001) {
            draw_span(cx, ry, kRowH, ui::fmt_money(msg.fill_unit_price, false),
                      12.5f, VISE_TEXT_WEIGHT_BOLD, kInkStrong, 4.0f);
            draw_span(cx, ry, kRowH, "each \xC2\xB7", 12.0f, VISE_TEXT_WEIGHT_REGULAR, kInkMuted, 5.0f);
        }
        draw_span(cx, ry - 0.5f, kRowH, fmt_desk_whole_usd(msg.fill_total_usd, false),
                  14.0f, VISE_TEXT_WEIGHT_BOLD, kInkStrong, 4.5f);
        draw_span(cx, ry, kRowH, "total", 12.0f, VISE_TEXT_WEIGHT_REGULAR, kInkMuted, 0.0f);
        break;
    }

    case DeskSmsKind::FibCompliance: {
        // Line 1: Unusual [FLEECA] timing flagged.
        float cx = kPadX;
        draw_span(cx, ry, kRowH, "Unusual", 12.5f, VISE_TEXT_WEIGHT_REGULAR, kInk, 5.0f);
        if (!msg.compliance_symbol.empty()) {
            cx += draw_desk_brand(ui, msg.compliance_symbol, cx, ry, kRowH) + 5.0f;
        }
        draw_span(cx, ry, kRowH, "timing flagged.", 12.5f, VISE_TEXT_WEIGHT_REGULAR, kInk, 0.0f);
        ry += 22.0f;

        // Line 2: Rotate into [flyUS] or cool off.
        cx = kPadX;
        if (!msg.alt_symbol.empty()) {
            draw_span(cx, ry, kRowH, "Rotate into", 12.5f, VISE_TEXT_WEIGHT_REGULAR, kInk, 5.0f);
            cx += draw_desk_brand(ui, msg.alt_symbol, cx, ry, kRowH) + 5.0f;
            draw_span(cx, ry, kRowH, "or cool off.", 12.5f, VISE_TEXT_WEIGHT_REGULAR, kInk, 0.0f);
        } else {
            draw_span(cx, ry, kRowH, "Cool off or rotate tickers.", 12.5f, VISE_TEXT_WEIGHT_REGULAR, kInk, 0.0f);
        }
        ry += 25.0f;

        draw_span(cx = kPadX, ry, 18.0f, "Open phone SMS to reply", 11.5f, VISE_TEXT_WEIGHT_SEMIBOLD, kInkMuted, 0.0f);
        break;
    }
    }
}

// ============================================================================
// QA / Test Lab Floating Panel (F8) — Trigger Desk Texts, World Catalysts & FIB
// ============================================================================
void HoodwinkOverlay::execute_test_action_locked(int32_t action_id, const UiSnapshot* snap, HoodwinkEngine& engine)
{
    auto push_sms_now = [&](DeskSmsMessage dm, bool clear_prior) {
        if (clear_prior) {
            desk_sms_queue_.clear();
            desk_sms_active_ = false;
        }
        if (dm.duration_sec < 1.5f)
            dm.duration_sec = 5.5f;
        desk_sms_queue_.push_back(std::move(dm));
        push_feedback_cue_locked(UiFeedbackCueKind::BreakingAlert, 0.45f);
    };

    auto make_digest_msg = [&]() -> DeskSmsMessage {
        DeskSmsMessage dm{};
        dm.kind = DeskSmsKind::PortfolioDigest;
        if (snap && (snap->option_positions.size() + snap->share_positions.size()) > 0u) {
            dm.equity_usd = snap->total_equity;
            dm.pnl_usd = snap->unrealized_pnl;
            dm.open_count = static_cast<int32_t>(snap->option_positions.size() + snap->share_positions.size());
            dm.fib_heat_pct = std::clamp(static_cast<int32_t>(std::lround(snap->fib_heat)), 0, 100);
            bool has_lead = false;
            for (const auto& op : snap->option_positions) {
                if (!has_lead || std::abs(op.unrealized_pnl) > std::abs(dm.lead_pnl_usd)) {
                    has_lead = true;
                    dm.lead_symbol = op.symbol;
                    dm.lead_pnl_usd = op.unrealized_pnl;
                }
            }
            for (const auto& sp : snap->share_positions) {
                if (!has_lead || std::abs(sp.unrealized_pnl) > std::abs(dm.lead_pnl_usd)) {
                    has_lead = true;
                    dm.lead_symbol = sp.symbol;
                    dm.lead_pnl_usd = sp.unrealized_pnl;
                }
            }
            const UiTickerView* top1 = nullptr;
            for (const auto& tk : snap->tickers) {
                if (!top1 || std::abs(tk.change_pct) > std::abs(top1->change_pct))
                    top1 = &tk;
            }
            if (top1) {
                dm.top1_symbol = top1->symbol;
                dm.top1_pct = top1->change_pct;
            }
        } else {
            // Rich realistic sample so every row (XRO, YHT, FIB 76%) can be verified even with 0 open positions
            dm.equity_usd = 2725775.0;
            dm.pnl_usd = 328000.0;
            dm.open_count = 1;
            dm.lead_symbol = "XRO";
            dm.lead_pnl_usd = 328000.0;
            dm.top1_symbol = "YHT";
            dm.top1_pct = 21.5;
            dm.fib_heat_pct = 76;
        }
        return dm;
    };

    auto make_market_msg = [&]() -> DeskSmsMessage {
        DeskSmsMessage dm{};
        dm.kind = DeskSmsKind::MarketCheck;
        dm.top1_symbol = "RON";
        dm.top1_pct = -15.0;
        dm.top2_symbol = "LTD";
        dm.top2_pct = 10.7;
        dm.cash_usd = (snap && snap->cash_available > 0.0) ? snap->cash_available : 1948774.0;
        return dm;
    };

    auto make_fill_msg = [&]() -> DeskSmsMessage {
        DeskSmsMessage dm{};
        dm.kind = DeskSmsKind::TradeFill;
        dm.fill_action = "Bought 5x";
        dm.fill_symbol = "RON";
        dm.fill_detail = "$45P (2D)";
        dm.fill_unit_price = 2.84;
        dm.fill_total_usd = 1420.0;
        return dm;
    };

    auto make_fib_msg = [&]() -> DeskSmsMessage {
        DeskSmsMessage dm{};
        dm.kind = DeskSmsKind::FibCompliance;
        dm.compliance_symbol = "FLC";
        dm.alt_symbol = "FLY";
        dm.fib_heat_pct = (snap && snap->fib_heat >= 40.0)
                              ? std::clamp(static_cast<int32_t>(std::lround(snap->fib_heat)), 40, 100)
                              : 76;
        dm.duration_sec = 6.5f;
        return dm;
    };

    switch (action_id) {
    case 0: // Portfolio Digest Desk SMS
        mode_ = OverlayMode::Hidden;
        push_sms_now(make_digest_msg(), true);
        test_lab_status_ = "Sent Portfolio Digest text";
        break;
    case 1: // Market Check Desk SMS
        mode_ = OverlayMode::Hidden;
        push_sms_now(make_market_msg(), true);
        test_lab_status_ = "Sent Market Check text (BuckMe)";
        break;
    case 2: // Trade Fill Desk SMS
        mode_ = OverlayMode::Hidden;
        push_sms_now(make_fill_msg(), true);
        test_lab_status_ = "Sent Trade Fill text";
        break;
    case 3: // FIB Compliance Desk SMS
        mode_ = OverlayMode::Hidden;
        push_sms_now(make_fib_msg(), true);
        test_lab_status_ = "Sent FIB Compliance text (Fleeca)";
        break;
    case 4: // Queue All 4 Desk Texts
        mode_ = OverlayMode::Hidden;
        desk_sms_queue_.clear();
        desk_sms_active_ = false;
        {
            auto d0 = make_digest_msg(); d0.duration_sec = 3.5f;
            auto d1 = make_market_msg(); d1.duration_sec = 3.5f;
            auto d2 = make_fill_msg();   d2.duration_sec = 3.5f;
            auto d3 = make_fib_msg();    d3.duration_sec = 4.0f;
            desk_sms_queue_.push_back(std::move(d0));
            desk_sms_queue_.push_back(std::move(d1));
            desk_sms_queue_.push_back(std::move(d2));
            desk_sms_queue_.push_back(std::move(d3));
        }
        push_feedback_cue_locked(UiFeedbackCueKind::BreakingAlert, 0.5f);
        test_lab_status_ = "Queued all 4 Desk texts (3.5s each)";
        break;
    case 5: // Sabotage RON (-14%)
        engine.enqueue_command(CmdTriggerDebugSabotage{"RON", 0.14, "RON depot blast in Vice Dale"});
        push_feedback_cue_locked(UiFeedbackCueKind::BreakingAlert, 0.6f);
        test_lab_status_ = "Triggered RON depot sabotage (-14%)";
        break;
    case 6: // Sabotage Fleeca (-15%)
        engine.enqueue_command(CmdTriggerDebugSabotage{"FLC", 0.15, "Fleeca vault breach in Vice Beach"});
        push_feedback_cue_locked(UiFeedbackCueKind::BreakingAlert, 0.6f);
        test_lab_status_ = "Triggered Fleeca sabotage (-15%)";
        break;
    case 7: // Market Rebound Wave
        engine.enqueue_command(CmdTriggerDebugRebound{0.72});
        push_feedback_cue_locked(UiFeedbackCueKind::FillSuccess, 0.5f);
        test_lab_status_ = "Triggered market rebound wave";
        break;
    case 8: { // Toggle Top-Right Live HUD Widget
        const bool next = !live_hud_enabled_;
        live_hud_enabled_ = next;
        engine.enqueue_command(CmdSetNotificationFlag{"live_hud_widget_enabled", next});
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
        test_lab_status_ = next ? "Live HUD widget ON" : "Live HUD widget OFF";
        break;
    }
    case 9: // Spike FIB Heat (+25%)
        engine.enqueue_command(CmdSetDebugFibHeat{25.0, false, false, "FLC"});
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.45f);
        test_lab_status_ = "Spiked FIB heat +25%";
        break;
    case 10: // Trigger Native FIB Scrutiny Call
        engine.enqueue_command(CmdSetDebugFibHeat{74.0, true, true, "FLC"});
        push_feedback_cue_locked(UiFeedbackCueKind::BreakingAlert, 0.55f);
        test_lab_status_ = "Triggered FIB Financial Crimes call";
        break;
    case 11: // Reset FIB Heat (0%)
        engine.enqueue_command(CmdSetDebugFibHeat{0.0, true, false, ""});
        push_feedback_cue_locked(UiFeedbackCueKind::FillSuccess, 0.35f);
        test_lab_status_ = "Reset FIB heat to 0%";
        break;
    case 12: // Open Fleeca TickerDetail
        selected_symbol_ = "FLC";
        selected_strike_idx_ = -1;
        selected_strike_price_ = 0.0;
        phone_settings_open_ = false;
        phone_screen_ = PhoneScreen::TickerDetail;
        mode_ = OverlayMode::Phone;
        overlay_open_t_ = 0.0f;
        push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.4f);
        test_lab_status_ = "Opened Fleeca ticker screen";
        break;
    case 13: // Replay Onboarding
        phone_settings_open_ = false;
        onboard_step_ = 0;
        engine.enqueue_command(CmdResetOnboarding{});
        mode_ = OverlayMode::Phone;
        overlay_open_t_ = 0.0f;
        transition_phone_screen_locked(PhoneScreen::Onboarding, 1);
        test_lab_status_ = "Opened onboarding step 1";
        break;
    default:
        break;
    }
}

void HoodwinkOverlay::render_test_lab(const vise_draw_api_v1& draw,
                                      const OverlayInputState& input,
                                      float vw, float vh,
                                      const UiSnapshot& snap,
                                      HoodwinkEngine& engine,
                                      bool is_live_mouse)
{
    if (!test_lab_open_)
        return;

    const float s = std::clamp(std::min(vh / 960.0f, vw / 1600.0f), 0.85f, 1.50f);
    constexpr float kW = 318.0f;
    constexpr float kH = 612.0f;
    const float ox = 22.0f * s;
    const float oy = std::max(16.0f, std::min(24.0f * s, vh - kH * s - 16.0f));
    LayoutCtx ui{draw, input, ox, oy, s, false, is_live_mouse, false, 1.0f};

    // Panel shell (anchored top-left so bottom-right SMS and top-right Live HUD stay 100% unobstructed)
    ui.rect(-2.0f, 4.0f, kW + 4.0f, kH + 4.0f, ui::Color{0.0f, 0.0f, 0.0f, 0.34f}, 18.0f);
    ui.rect(0.0f, 0.0f, kW, kH, ui::kNight.with_alpha(0.95f), 16.0f);
    ui.rect_outline(0.0f, 0.0f, kW, kH, ui::kMint.with_alpha(0.32f), 16.0f, 1.2f);

    // Header
    draw_brand_mark(ui, 14.0f, 14.0f, 16.0f);
    ui.text_in_box(42.0f, 11.0f, 168.0f, 22.0f, "Hoodwink Test Lab", 14.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
    ui.rect(206.0f, 12.0f, 68.0f, 20.0f, ui::kPine, 6.0f);
    ui.text_in_box(206.0f, 12.0f, 68.0f, 20.0f, "F8 TOGGLE", 9.5f, VISE_TEXT_WEIGHT_BOLD, ui::kMint, VISE_TEXT_ALIGN_CENTER);

    const bool cl_hov = ui.hovered(282.0f, 8.0f, 28.0f, 28.0f);
    if (cl_hov)
        ui.rect(282.0f, 8.0f, 28.0f, 28.0f, ui::kHover, 7.0f);
    ui.icon_close(284.0f, 10.0f, ui::kMist);
    if (ui.clicked(282.0f, 8.0f, 28.0f, 28.0f)) {
        test_lab_open_ = false;
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
        return;
    }

    struct LabItem {
        int32_t id;
        const char* label;
        const char* hotkey;
        ui::Color accent;
    };

    float cy = 44.0f;
    auto section = [&](const char* title) {
        ui.text_in_box(14.0f, cy, kW - 28.0f, 15.0f, title, 10.0f, VISE_TEXT_WEIGHT_BOLD, ui::kDim, VISE_TEXT_ALIGN_LEFT);
        cy += 17.0f;
    };

    auto button_row = [&](const LabItem& it, const std::string& live_badge = {}) {
        const bool foc = (test_lab_focus_idx_ == it.id);
        const bool hov = ui.hovered(12.0f, cy, kW - 24.0f, 30.0f);
        ui.rect(12.0f, cy, kW - 24.0f, 30.0f, hov ? ui::kHover : (foc ? ui::kRaised : ui::kPlate), 8.0f);
        if (foc)
            ui.rect_outline(12.0f, cy, kW - 24.0f, 30.0f, ui::kMint.with_alpha(0.55f), 8.0f, 1.0f);
        ui.circle(23.0f, cy + 15.0f, 3.2f, it.accent);
        ui.text_in_box(33.0f, cy, 194.0f, 30.0f, it.label, 12.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        const std::string right_txt = !live_badge.empty() ? live_badge : std::string(it.hotkey);
        ui.text_in_box(224.0f, cy, 74.0f, 30.0f, right_txt, 10.5f, VISE_TEXT_WEIGHT_BOLD,
                       !live_badge.empty() ? it.accent : ui::kDim, VISE_TEXT_ALIGN_RIGHT);
        if (ui.clicked(12.0f, cy, kW - 24.0f, 30.0f)) {
            test_lab_focus_idx_ = it.id;
            execute_test_action_locked(it.id, &snap, engine);
        }
        cy += 33.5f;
    };

    section("DESK TEXTS (BOTTOM-RIGHT SMS)");
    button_row({0, "Portfolio Digest ($XRO / $YHT)", "Ctrl+Shift+1", ui::kMint});
    button_row({1, "Market Check (RON / BuckMe)",    "Ctrl+Shift+2", ui::kLilac});
    button_row({2, "Trade Fill (RON $45P)",          "Ctrl+Shift+3", ui::kMint});
    button_row({3, "FIB Compliance (Fleeca / flyUS)","Ctrl+Shift+4", ui::kAmber});
    button_row({4, "Queue All 4 Desk Texts",         "Ctrl+Shift+0", ui::kBlue});

    cy += 5.0f;
    section("WORLD & MARKET");
    button_row({5, "Sabotage RON (-14%)",            "Ctrl+Shift+F8", ui::kCoral});
    button_row({6, "Sabotage Fleeca (-15%)",         "Ctrl+Shift+5",  ui::kCoral});
    button_row({7, "Market Rebound (+72%)",          "Ctrl+Shift+F9", ui::kMint});
    button_row({8, "Toggle Live HUD Widget",         "Ctrl+Shift+6",  live_hud_enabled_ ? ui::kMint : ui::kMist},
               live_hud_enabled_ ? "ON" : "OFF");

    cy += 5.0f;
    section("FIB & APP VIEWS");
    const std::string heat_lbl = std::to_string(static_cast<int>(std::lround(snap.fib_heat))) + "%";
    button_row({9,  "Spike FIB Heat (+25%)",         "Ctrl+Shift+7", ui::kAmber}, heat_lbl);
    button_row({10, "Trigger FIB Incoming Call",     "Ctrl+Shift+8", ui::kCoral});
    button_row({11, "Reset FIB Heat (0%)",           "Ctrl+Shift+9", ui::kMint});
    button_row({12, "Inspect Fleeca Screen",         "FLC",          ui::kMint});
    button_row({13, "Replay Onboarding Flow",        "OB 1/5",       ui::kBlue});

    // Footer status line
    ui.rect(12.0f, kH - 32.0f, kW - 24.0f, 1.0f, ui::kLine, 0.0f);
    const std::string foot = test_lab_status_.empty()
                                 ? "Up/Down + Enter or Click · F8/Esc Close"
                                 : test_lab_status_;
    ui.text_in_box(14.0f, kH - 26.0f, kW - 28.0f, 20.0f, foot, 10.5f, VISE_TEXT_WEIGHT_SEMIBOLD,
                   test_lab_status_.empty() ? ui::kDim : ui::kMint, VISE_TEXT_ALIGN_LEFT);
}

// ============================================================================
// Live Activity Compact HUD Cards (Smooth 60-144fps Breaking + Active Position)
// ============================================================================
void HoodwinkOverlay::render_live_hud(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine)
{
    float cur_y = 0.0f;
    last_breaking_alpha_ = 0.0f;

    // 1) Auto-Fading & Dismissible Breaking Catalyst Card (6.0s solid + 1.5s fade -> 7.5s auto-hide)
    const FeedPost* breaking_post = nullptr;
    for (const auto& fp : snap.feed) {
        if (fp.category == FeedCategory::Breaking || fp.category == FeedCategory::Recovery) {
            if (fp.id != dismissed_breaking_id_) {
                breaking_post = &fp;
            }
            break;
        }
    }

    if (breaking_post) {
        if (breaking_post->id != breaking_seen_id_) {
            breaking_seen_id_ = breaking_post->id;
            breaking_seen_real_sec_ = snap.real_seconds;
            breaking_elapsed_sec_ = 0.0;
            breaking_slide_t_ = ui.is_live_mouse ? 0.0f : 1.0f;
            breaking_shake_t_ = (breaking_post->category == FeedCategory::Breaking) ? 0.42f : 0.0f;
            push_feedback_cue_locked(UiFeedbackCueKind::BreakingAlert, 0.70f);
        }

        const double elapsed = std::max(0.0, breaking_elapsed_sec_);
        constexpr double kHoldSec = 6.0;
        constexpr double kFadeSec = 1.5;
        float alpha = 1.0f;
        if (elapsed >= (kHoldSec + kFadeSec)) {
            alpha = 0.0f;
        } else if (elapsed > kHoldSec) {
            alpha = std::clamp(static_cast<float>(1.0 - (elapsed - kHoldSec) / kFadeSec), 0.0f, 1.0f);
        }
        last_breaking_alpha_ = alpha;

        if (alpha > 0.01f) {
            double sym_pnl = 0.0;
            bool has_pos = false;
            bool has_profitable_put = false;
            std::string pos_lbl = "Open F6 Phone";
            for (const auto& op : snap.option_positions) {
                if (op.symbol == breaking_post->primary_symbol) {
                    sym_pnl += op.unrealized_pnl;
                    has_pos = true;
                    pos_lbl = (op.kind == OptionKind::Put) ? "Your puts" : "Your calls";
                    if (op.kind == OptionKind::Put && op.side == OptionSide::Long && op.unrealized_pnl >= 25.0) {
                        has_profitable_put = true;
                    }
                }
            }
            const bool is_payday = (breaking_post->category == FeedCategory::Breaking && has_profitable_put && sym_pnl >= 25.0);

            const float slide_e = ui::anim::ease_out_back(breaking_slide_t_);
            const float bx = (1.0f - slide_e) * 38.0f + ui::anim::shake_offset(breaking_shake_t_, 5.0f);
            const float ch = is_payday ? 174.0f : 154.0f;

            const float prev_a = ui.alpha_mul;
            ui.alpha_mul *= alpha;

            const bool close_hov = ui.hovered(bx + 314.0f, cur_y + 8.0f, 30.0f, 28.0f);
            const bool hov = ui.hovered(bx, cur_y, 352.0f, ch) && !close_hov;
            const ui::Color card_bg = is_payday ? ui::rgb_hex(0x101E1A) : (hov ? ui::kRaised : ui::kPlate);
            ui.rect(bx, cur_y, 352.0f, ch, card_bg, 16.0f);

            const ui::Color src_col = (breaking_post->category == FeedCategory::Recovery) ? ui::kMint : ui::kCoral;
            const float pulse = 0.55f + 0.45f * std::sin(anim_time_sec_ * 5.2f);
            const ui::Color border_col = is_payday
                                             ? ui::kMint.with_alpha(0.65f + 0.35f * pulse)
                                             : src_col.with_alpha(0.42f + 0.45f * pulse);
            ui.rect_outline(bx, cur_y, 352.0f, ch, border_col, 16.0f, is_payday ? 1.5f : 1.2f);

            // Brand badge (Weazel / Breaking) + author
            bool drew_icon = false;
            if (is_payday) {
                drew_icon = logos_.draw_logo(ui.draw, "VERIFIED_BADGE", ui.sx(bx + 14.0f), ui.sy(cur_y + 14.0f),
                                             ui.sv(18.0f), ui.sv(18.0f), ui.eff_alpha(1.0f));
            } else if (breaking_post->category == FeedCategory::Breaking) {
                drew_icon = logos_.draw_logo(ui.draw, "WEAZEL_BADGE", ui.sx(bx + 14.0f), ui.sy(cur_y + 14.0f),
                                             ui.sv(18.0f), ui.sv(18.0f), ui.eff_alpha(1.0f));
            }
            ui.text_in_box(bx + (drew_icon ? 37.0f : 16.0f), cur_y + 15.0f, 196.0f, 18.0f,
                           breaking_post->author_name, 13.0f, VISE_TEXT_WEIGHT_SEMIBOLD,
                           is_payday ? ui::kMint : src_col, VISE_TEXT_ALIGN_LEFT);
            ui.text_in_box(bx + 246.0f, cur_y + 15.0f, 62.0f, 18.0f,
                           ui::fmt_rel_age(snap.game_minutes, breaking_post->game_minutes),
                           12.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_RIGHT);

            // Dismiss X button
            if (close_hov)
                ui.rect(bx + 316.0f, cur_y + 10.0f, 24.0f, 24.0f, ui::kHover, 7.0f);
            ui.icon_close(bx + 316.0f, cur_y + 10.0f, ui::kMist);
            if (ui.clicked(bx + 314.0f, cur_y + 8.0f, 30.0f, 28.0f)) {
                dismissed_breaking_id_ = breaking_post->id;
                last_breaking_alpha_ = 0.0f;
                ui.alpha_mul = prev_a;
            } else {

            float inner_y = cur_y + 40.0f;
            if (is_payday) {
                ui.rect(bx + 16.0f, inner_y, 146.0f, 22.0f, ui::kPine, 6.0f);
                ui.rect_outline(bx + 16.0f, inner_y, 146.0f, 22.0f, ui::kMint.with_alpha(0.65f), 6.0f, 1.0f);
                ui.text_in_box(bx + 16.0f, inner_y, 146.0f, 22.0f, "INSIDER PAYDAY", 11.5f, VISE_TEXT_WEIGHT_BOLD, ui::kMint, VISE_TEXT_ALIGN_CENTER);
                logos_.draw_logo(ui.draw, "WZL_BREAKING", ui.sx(bx + 266.0f), ui.sy(inner_y - 2.0f),
                                 ui.sv(70.0f), ui.sv(24.0f), ui.eff_alpha(0.75f));
                inner_y += 26.0f;
            }

            const std::string clean_hl = ui::strip_headline_tail(breaking_post->headline);
            const std::string hl = ui.ellipsize(clean_hl, 320.0f, 17.5f, VISE_TEXT_WEIGHT_BOLD);
            ui.text_in_box(bx + 16.0f, inner_y, 320.0f, 26.0f, hl, 17.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);

            // Victim & Rival pills
            const float pills_y = inner_y + 34.0f;
            float px = bx + 16.0f;
            const UiTickerView* prim = find_ticker(snap, breaking_post->primary_symbol);
            if (prim) {
                const bool pos = prim->change_pct >= 0.0;
                const std::string ptxt = prim->symbol + "  " + ui::fmt_pct(prim->change_pct, true);
                float tw = 0.0f, th = 0.0f;
                ui.measure_text(ptxt, 12.5f, VISE_TEXT_WEIGHT_SEMIBOLD, tw, th);
                const float pw = std::max(98.0f, tw + 20.0f);
                ui.rect(px, pills_y, pw, 26.0f, pos ? ui::kPine : ui::kRust, 8.0f);
                ui.text_in_box(px, pills_y, pw, 26.0f, ptxt, 12.5f, VISE_TEXT_WEIGHT_SEMIBOLD,
                               pos ? ui::kMint : ui::kCoral, VISE_TEXT_ALIGN_CENTER);
                px += pw + 8.0f;
            }
            std::string sec_sym = breaking_post->secondary_symbol;
            if (sec_sym.empty() && prim && !prim->rivals.empty())
                sec_sym = prim->rivals.front().symbol;
            if (!sec_sym.empty()) {
                if (const UiTickerView* sec = find_ticker(snap, sec_sym)) {
                    const bool pos = sec->change_pct >= 0.0;
                    const std::string stxt = sec->symbol + "  " + ui::fmt_pct(sec->change_pct, true);
                    float tw = 0.0f, th = 0.0f;
                    ui.measure_text(stxt, 12.5f, VISE_TEXT_WEIGHT_SEMIBOLD, tw, th);
                    const float pw = std::max(88.0f, tw + 20.0f);
                    ui.rect(px, pills_y, pw, 26.0f, pos ? ui::kPine : ui::kRust, 8.0f);
                    ui.text_in_box(px, pills_y, pw, 26.0f, stxt, 12.5f, VISE_TEXT_WEIGHT_SEMIBOLD,
                                   pos ? ui::kMint : ui::kCoral, VISE_TEXT_ALIGN_CENTER);
                }
            }

            const float foot_y = pills_y + 34.0f;
            if (has_pos) {
                ui.text_in_box(bx + 16.0f, foot_y, 140.0f, 20.0f, pos_lbl, 13.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
                ui.text_in_box(bx + 164.0f, foot_y - 2.0f, 172.0f, 22.0f, ui::fmt_money(sym_pnl, true), 15.0f, VISE_TEXT_WEIGHT_BOLD,
                               sym_pnl >= 0.0 ? ui::kMint : ui::kCoral, VISE_TEXT_ALIGN_RIGHT);
            } else {
                ui.text_in_box(bx + 16.0f, foot_y, 210.0f, 20.0f, "Click to inspect chart", 12.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
                ui.text_in_box(bx + 228.0f, foot_y, 108.0f, 20.0f, "F6 / F7", 12.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kDim, VISE_TEXT_ALIGN_RIGHT);
            }

            // Smooth 60-144fps shrinking countdown hairline
            const float remain_frac = std::clamp(static_cast<float>(1.0 - elapsed / (kHoldSec + kFadeSec)), 0.0f, 1.0f);
            ui.rect(bx + 16.0f, cur_y + ch - 4.5f, 320.0f * remain_frac, 2.5f,
                    (is_payday ? ui::kMint : src_col).with_alpha(0.70f), 1.5f);

            ui.alpha_mul = prev_a;

            if (!close_hov && ui.clicked(bx, cur_y, 352.0f, ch)) {
                if (!breaking_post->primary_symbol.empty()) {
                    selected_symbol_ = breaking_post->primary_symbol;
                    selected_strike_idx_ = -1;
                    selected_strike_price_ = 0.0;
                }
                phone_screen_ = PhoneScreen::TickerDetail;
                mode_ = OverlayMode::Phone;
                overlay_open_t_ = 0.0f;
                return;
            }
            cur_y += ch + 12.0f;
            }
        }
    }

    // 2) Active Position Live Activity Card — supports BOTH Option positions AND Share-only portfolios!
    if (!snap.option_positions.empty()) {
        if (!live_pos_y_init_ || !ui.is_live_mouse) {
            live_pos_cur_y_ = cur_y;
            live_pos_y_init_ = true;
        } else {
            live_pos_cur_y_ = ui::anim::damp(live_pos_cur_y_, cur_y, 14.0f, last_dt_);
        }
        const float pos_y = live_pos_cur_y_;

        const UiOptionPositionView* best = &snap.option_positions.front();
        for (const auto& op : snap.option_positions) {
            if (op.symbol == selected_symbol_) {
                best = &op;
                break;
            }
            if (std::abs(op.unrealized_pnl) > std::abs(best->unrealized_pnl))
                best = &op;
        }
        const UiTickerView* tk = find_ticker(snap, best->symbol);

        const float ch = 260.0f;
        ui.rect(0.0f, pos_y, 352.0f, ch, ui::kPlate, 24.0f);
        ui.rect_outline(0.0f, pos_y, 352.0f, ch, ui::kLine, 24.0f, 1.0f);

        draw_logo_badge(ui, best->symbol, tk ? tk->accent_hex : "#FF944E", 16.0f, pos_y + 18.0f, 36.0f, 10.0f);
        const std::string title = best->symbol + " " + ui::fmt_strike(best->strike) + " " +
                                  ui::option_side_short_title(best->kind, best->side);
        const std::string sub = std::to_string(best->contracts) + (best->contracts == 1 ? " contract, " : " contracts, ") +
                                ui::fmt_expiry(best->hours_remaining);
        ui.text_in_box(64.0f, pos_y + 16.0f, 200.0f, 21.0f, title, 14.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(64.0f, pos_y + 37.0f, 200.0f, 18.0f, sub, 12.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);

        ui.rect(280.0f, pos_y + 22.0f, 56.0f, 28.0f, best->in_the_money ? ui::kPine : ui::kRaised, 8.0f);
        ui.text_in_box(280.0f, pos_y + 22.0f, 56.0f, 28.0f, best->in_the_money ? "ITM" : "Open",
                       12.5f, VISE_TEXT_WEIGHT_SEMIBOLD, best->in_the_money ? ui::kMint : ui::kMist, VISE_TEXT_ALIGN_CENTER);

        ui.text_in_box(16.0f, pos_y + 68.0f, 180.0f, 32.0f, ui::fmt_money(best->market_value, false), 25.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(16.0f, pos_y + 102.0f, 180.0f, 21.0f, ui::fmt_money(best->unrealized_pnl, true), 14.5f, VISE_TEXT_WEIGHT_SEMIBOLD,
                       best->unrealized_pnl >= 0.0 ? ui::kMint : ui::kCoral, VISE_TEXT_ALIGN_LEFT);
        if (tk) {
            const bool invert_spark = (best->kind == OptionKind::Put && best->side == OptionSide::Long);
            const auto spark = invert_spark ? ui::invert_sparkline(tk->sparkline) : tk->sparkline;
            draw_sparkline(ui, spark, 202.0f, pos_y + 74.0f, 134.0f, 38.0f, best->unrealized_pnl >= 0.0, false);
        }

        ui.rect(16.0f, pos_y + 135.0f, 320.0f, 1.0f, ui::kLine, 0.0f);
        draw_fib_meter(ui, snap.fib_heat, 16.0f, pos_y + 150.0f, 320.0f, 5.5f, 10.0f, 2.0f, 13.0f);

        const float btn_y = pos_y + 196.0f;
        const bool vc_hov = ui.hovered(16.0f, btn_y, 154.0f, 44.0f);
        ui.rect(16.0f, btn_y, 154.0f, 44.0f, vc_hov ? ui::kHover : ui::kRaised, 12.0f);
        ui.text_in_box(16.0f, btn_y, 154.0f, 44.0f, "View chart", 14.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(16.0f, btn_y, 154.0f, 44.0f)) {
            selected_symbol_ = best->symbol;
            phone_screen_ = PhoneScreen::TickerDetail;
            mode_ = OverlayMode::Phone;
            overlay_open_t_ = 0.0f;
            return;
        }

        const bool cp_hov = ui.hovered(182.0f, btn_y, 154.0f, 44.0f);
        ui.rect(182.0f, btn_y, 154.0f, 44.0f, cp_hov ? ui::rgb_hex(0xE0E3E8) : ui::kWhite, 12.0f);
        ui.text_in_box(182.0f, btn_y, 154.0f, 44.0f, "Close position", 14.5f, VISE_TEXT_WEIGHT_BOLD, ui::kNight, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(182.0f, btn_y, 154.0f, 44.0f)) {
            OrderReceipt rc;
            rc.symbol = best->symbol;
            rc.instrument = title;
            execute_and_record(engine, CmdCloseOption{best->id, 0}, std::move(rc));
        }
    } else if (!snap.share_positions.empty()) {
        if (!live_pos_y_init_ || !ui.is_live_mouse) {
            live_pos_cur_y_ = cur_y;
            live_pos_y_init_ = true;
        } else {
            live_pos_cur_y_ = ui::anim::damp(live_pos_cur_y_, cur_y, 14.0f, last_dt_);
        }
        const float pos_y = live_pos_cur_y_;
        const UiSharePositionView* best = &snap.share_positions.front();
        for (const auto& sp : snap.share_positions) {
            if (std::abs(sp.unrealized_pnl) > std::abs(best->unrealized_pnl))
                best = &sp;
        }
        const UiTickerView* tk = find_ticker(snap, best->symbol);
        const float ch = 224.0f;
        ui.rect(0.0f, pos_y, 352.0f, ch, ui::kPlate, 24.0f);
        ui.rect_outline(0.0f, pos_y, 352.0f, ch, ui::kLine, 24.0f, 1.0f);
        draw_logo_badge(ui, best->symbol, tk ? tk->accent_hex : "#45EBB0", 16.0f, pos_y + 16.0f, 34.0f, 9.0f);
        ui.text_in_box(60.0f, pos_y + 15.0f, 200.0f, 20.0f, best->symbol + " Shares", 14.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(60.0f, pos_y + 35.0f, 200.0f, 17.0f, std::to_string(best->quantity) + " sh · avg " + ui::fmt_money(best->avg_cost, false),
                       12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(16.0f, pos_y + 66.0f, 180.0f, 30.0f, ui::fmt_money(best->market_value, false), 24.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(16.0f, pos_y + 98.0f, 180.0f, 20.0f, ui::fmt_money(best->unrealized_pnl, true), 14.0f, VISE_TEXT_WEIGHT_SEMIBOLD,
                       best->unrealized_pnl >= 0.0 ? ui::kMint : ui::kCoral, VISE_TEXT_ALIGN_LEFT);
        if (tk) {
            draw_sparkline(ui, tk->sparkline, 202.0f, pos_y + 70.0f, 134.0f, 36.0f, best->unrealized_pnl >= 0.0, false);
        }
        draw_fib_meter(ui, snap.fib_heat, 16.0f, pos_y + 132.0f, 320.0f, 5.0f, 9.0f, 2.0f, 12.5f);
        const float btn_y = pos_y + 168.0f;
        ui.rect(16.0f, btn_y, 154.0f, 40.0f, ui.hovered(16.0f, btn_y, 154.0f, 40.0f) ? ui::kHover : ui::kRaised, 11.0f);
        ui.text_in_box(16.0f, btn_y, 154.0f, 40.0f, "View chart", 13.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(16.0f, btn_y, 154.0f, 40.0f)) {
            selected_symbol_ = best->symbol;
            selected_strike_idx_ = -1;
            selected_strike_price_ = 0.0;
            phone_screen_ = PhoneScreen::TickerDetail;
            mode_ = OverlayMode::Phone;
            overlay_open_t_ = 0.0f;
            return;
        }
        ui.rect(182.0f, btn_y, 154.0f, 40.0f, ui::kWhite, 11.0f);
        ui.text_in_box(182.0f, btn_y, 154.0f, 40.0f, "Sell shares", 13.5f, VISE_TEXT_WEIGHT_BOLD, ui::kNight, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(182.0f, btn_y, 154.0f, 40.0f)) {
            OrderReceipt rc;
            rc.symbol = best->symbol;
            rc.instrument = "Shares";
            execute_and_record(engine, CmdSellShares{best->symbol, 0}, std::move(rc));
        }
    }
}

// ============================================================================
// Expanded Larger F7 Terminal (1192x748, r=24, #08090B)
// ============================================================================
void HoodwinkOverlay::render_f7(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine)
{
    ui.rect(0.0f, 0.0f, 1192.0f, 748.0f, ui::kNight, 24.0f);
    ui.push_clip(0.0f, 0.0f, 1192.0f, 748.0f);

    draw_fib_atmosphere(ui, snap, 0.0f, 0.0f, 1192.0f, 748.0f, 24.0f);

    const bool has_popover = !preview_symbol_.empty();
    ui.input_blocked = has_popover;

    // ---------- Top Bar (20,10 1152x64) ----------
    draw_brand_mark(ui, 20.0f, 31.0f, 22.0f);
    ui.text_in_box(54.0f, 26.0f, 118.0f, 32.0f, "Hoodwink", 19.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);

    // Gliding 3-Tab Segmented Switch: Chart | Options | Targets
    const float tab_box_x = 176.0f;
    const float tab_box_w = 308.0f;
    const float seg_w = 98.0f;
    const float seg_gap = 3.0f;
    ui.rect(tab_box_x, 22.0f, tab_box_w, 40.0f, ui::kPlate, 13.0f);
    const int cur_f7_tab = static_cast<int>(f7_tab_);
    const float f7_target = tab_box_x + 4.0f + static_cast<float>(cur_f7_tab) * (seg_w + seg_gap);
    if (!f7_tab_pill_init_ || !ui.is_live_mouse) {
        f7_tab_pill_x_ = f7_target;
        f7_tab_pill_init_ = true;
    } else {
        f7_tab_pill_x_ = ui::anim::damp(f7_tab_pill_x_, f7_target, 18.0f, last_dt_);
    }
    ui.rect(f7_tab_pill_x_, 26.0f, seg_w, 32.0f, ui::kWhite, 10.0f);
    static constexpr const char* kF7TabLabels[3] = {"Chart", "Options", "Targets"};
    for (int ti = 0; ti < 3; ++ti) {
        const float tx = tab_box_x + 4.0f + static_cast<float>(ti) * (seg_w + seg_gap);
        const bool active = (cur_f7_tab == ti);
        ui.text_in_box(tx, 26.0f, seg_w, 32.0f, kF7TabLabels[ti], 13.0f, VISE_TEXT_WEIGHT_BOLD,
                       active ? ui::kNight : ui::kMist, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(tx, 22.0f, seg_w, 40.0f)) {
            f7_tab_ = static_cast<F7CenterTab>(ti);
            f7_focus_pane_ = (f7_tab_ == F7CenterTab::OptionsChain) ? 1 : 0;
            push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.35f);
        }
    }

    // Equity + Unrealized P&L + Net Portfolio Greeks + BuckMe Cash strip
    const ui::Color pnl_col = (std::abs(rolling_pnl_) < 0.01) ? ui::kMist : (rolling_pnl_ >= 0.0 ? ui::kMint : ui::kCoral);
    ui.text_in_box(492.0f, 21.0f, 196.0f, 18.0f, "EQUITY  " + ui::fmt_money(rolling_equity_, false),
                   12.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
    std::string pnl_sub = "P&L  " + ui::fmt_money(rolling_pnl_, true);
    if (!snap.option_positions.empty()) {
        char gb[40]{};
        std::snprintf(gb, sizeof(gb), " · Θ%+.0f/d", snap.analytics.net_theta_per_day);
        pnl_sub += gb;
    } else if (snap.analytics.total_closed_trades > 0) {
        char wb[40]{};
        std::snprintf(wb, sizeof(wb), " · %.0f%% WR", snap.analytics.win_rate_pct);
        pnl_sub += wb;
    }
    ui.text_in_box(492.0f, 40.0f, 196.0f, 17.0f, ui.ellipsize(pnl_sub, 194.0f, 11.5f, VISE_TEXT_WEIGHT_SEMIBOLD),
                   11.5f, VISE_TEXT_WEIGHT_SEMIBOLD, pnl_col, VISE_TEXT_ALIGN_LEFT);

    const char* f7_bkey = (std::max(snap.total_equity, snap.cash_available) >= 100000.0)
                              ? "BUCKME_ICON_PREM"
                              : "BUCKME_ICON";
    const bool has_f7_bicon = logos_.draw_logo(ui.draw, f7_bkey, ui.sx(696.0f), ui.sy(29.0f),
                                               ui.sv(24.0f), ui.sv(24.0f), ui.eff_alpha(1.0f));
    if (!has_f7_bicon) {
        draw_logo_badge(ui, "BUCK", "#7C3AED", 696.0f, 29.0f, 24.0f, 12.0f);
    }
    ui.text_in_box(726.0f, 21.0f, 128.0f, 18.0f, "BUCKME  " + ui::fmt_money(snap.cash_available, false),
                   12.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kMist, VISE_TEXT_ALIGN_RIGHT);
    const std::string sub_cash = (snap.locked_collateral_usd > 1.0)
                                     ? ("Locked  " + ui::fmt_money_whole(snap.locked_collateral_usd))
                                     : (snap.pending_credit_usd > 0.5
                                            ? ("Settling +" + ui::fmt_money_whole(snap.pending_credit_usd))
                                            : (snap.player_context.protagonist_name.empty()
                                                   ? "Instant settlement"
                                                   : (snap.player_context.protagonist_name + " · Instant")));
    ui.text_in_box(726.0f, 40.0f, 128.0f, 17.0f, sub_cash, 11.5f, VISE_TEXT_WEIGHT_REGULAR,
                   snap.pending_credit_usd > 0.5 ? ui::kMint : ui::kDim, VISE_TEXT_ALIGN_RIGHT);

    // FIB Tier & Spread Pill (Clean = cool pine/mint, Watchlist = amber, Scrutiny/Raid = coral + icon; click opens FIB Desk!)
    const int fib_pct = std::clamp(static_cast<int>(std::floor(snap.fib_heat + 1e-4)), 0, 100);
    const bool fib_clean = (snap.fib_tier == FibHeatTier::Clean);
    const bool fib_hot = (snap.fib_tier >= FibHeatTier::Scrutiny);
    const bool fib_raid = (snap.fib_tier >= FibHeatTier::HighAlert);
    const ui::Color fib_col = fib_hot ? ui::kCoral : (fib_clean ? ui::kMint : ui::kAmber);
    const ui::Color fib_bg = fib_hot ? ui::kRust : (fib_clean ? ui::kPine : ui::kAmberBg);
    const float fib_w = 158.0f;
    const float fib_x = 866.0f;
    ui.rect(fib_x, 22.0f, fib_w, 40.0f, fib_bg, 11.0f);
    if (fib_hot) ui.rect_outline(fib_x, 22.0f, fib_w, 40.0f, ui::kCoral.with_alpha(0.55f), 11.0f, 1.0f);
    const bool has_cctv = fib_hot && logos_.draw_logo(ui.draw, fib_raid ? "WANTED_STAR" : "FIB_CCTV",
                                                      ui.sx(fib_x + 8.0f), ui.sy(32.0f),
                                                      ui.sv(18.0f), ui.sv(18.0f), ui.eff_alpha(1.0f));
    const float ftx = fib_x + (has_cctv ? 30.0f : 10.0f);
    const std::string tier_str = std::string(fib_heat_tier_str(snap.fib_tier)) + " · " + std::to_string(fib_pct) + "%";
    ui.text_in_box(ftx, 24.0f, fib_w - (ftx - fib_x) - 8.0f, 18.0f, tier_str, 12.0f, VISE_TEXT_WEIGHT_BOLD, fib_col, VISE_TEXT_ALIGN_LEFT);
    std::string sp_sub = (snap.fib_cooling_remaining_min > 1.0) ? "Cooling 2x decay" : "Normal spreads";
    if (snap.active_extra_spread_pct > 0.001) {
        char spb[32]{};
        std::snprintf(spb, sizeof(spb), "+%.1f%% FIB spread", snap.active_extra_spread_pct * 100.0);
        sp_sub = spb;
    }
    ui.text_in_box(ftx, 42.0f, fib_w - (ftx - fib_x) - 8.0f, 16.0f, sp_sub, 11.0f, VISE_TEXT_WEIGHT_REGULAR,
                   snap.active_extra_spread_pct > 0.001 ? ui::kCoral : (snap.fib_cooling_remaining_min > 1.0 ? ui::kMint : ui::kMist),
                   VISE_TEXT_ALIGN_LEFT);
    if (ui.clicked(fib_x, 22.0f, fib_w, 40.0f)) {
        mode_ = OverlayMode::Phone;
        phone_screen_ = PhoneScreen::Home;
        phone_fib_sheet_open_ = true;
        fib_sheet_focus_idx_ = 0;
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.4f);
        ui.pop_clip();
        return;
    }

    const bool ph_hov = ui.hovered(1038.0f, 24.0f, 88.0f, 36.0f);
    ui.rect(1038.0f, 24.0f, 88.0f, 36.0f, ph_hov ? ui::kHover : ui::kRaised, 14.0f);
    ui.text_in_box(1038.0f, 24.0f, 88.0f, 36.0f, "Phone", 13.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(1038.0f, 24.0f, 88.0f, 36.0f)) {
        mode_ = OverlayMode::Phone;
        push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.4f);
        ui.pop_clip();
        return;
    }

    const bool x_hov = ui.hovered(1134.0f, 24.0f, 38.0f, 36.0f);
    ui.rect(1134.0f, 24.0f, 38.0f, 36.0f, x_hov ? ui::kRust : ui::kRaised, 12.0f);
    ui.icon_close(1141.0f, 30.0f, x_hov ? ui::kCoral : ui::kWhite);
    if (ui.clicked(1134.0f, 24.0f, 38.0f, 36.0f)) {
        mode_ = OverlayMode::Hidden;
        preview_symbol_.clear();
        opened_from_native_phone_ = false;
        ui.pop_clip();
        return;
    }

    // ---------- Workspace (y=88, h=634, gap=16) ----------
    const float ws_h = gamepad_mode_ ? 616.0f : 634.0f;
    if (f7_tab_ == F7CenterTab::Targets) {
        render_f7_targets_workspace(ui, snap, engine, 20.0f, 88.0f, 1152.0f, ws_h);
    } else {
        render_f7_markets_col(ui, snap, engine, 20.0f, 88.0f, 302.0f, ws_h);
        if (f7_tab_ == F7CenterTab::ChartIntel) {
            render_f7_chart_col(ui, snap, engine, 338.0f, 88.0f, 516.0f, ws_h);
        } else {
            render_f7_options_col(ui, snap, engine, 338.0f, 88.0f, 516.0f, ws_h);
        }
        render_f7_feed_col(ui, snap, 870.0f, 88.0f, 302.0f, ws_h);
    }

    if (gamepad_mode_) {
        std::string legend;
        if (f7_tab_ == F7CenterTab::Targets) {
            if (f7_focus_pane_ == 1) {
                legend = "U/D Site · A Set GPS · X Open Chart · B Back to List · LB/RB Tab · Y Phone";
            } else if (f7_targets_company_mode_) {
                legend = "U/D Company · L/R Filter · A Pick Site · X Places · LB/RB Tab · Y Phone · B Close";
            } else {
                legend = "U/D Place · L/R Filter · A Set GPS · X Companies · LB/RB Tab · Y Phone · B Close";
            }
        } else if (f7_tab_ == F7CenterTab::OptionsChain) {
            legend = "D-Pad Strike/Qty · A Execute/Close · X Strategy · LB/RB Tab · Y Phone · B Close";
        } else {
            legend = "L/R Switch Pane · D-Pad Scroll · A Options · X Brief · LB/RB Tab · Y Phone · B Close";
        }
        ui.text_in_box(20.0f, 712.0f, 1152.0f, 24.0f, legend, 12.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kMint, VISE_TEXT_ALIGN_CENTER);
    }

    if (has_popover) {
        ui.input_blocked = false;
        render_f7_company_preview(ui, snap, engine, 0.0f, 0.0f, 1192.0f, 748.0f);
    }

    draw_particles(ui);
    draw_toast_pill(ui, 596.0f, 84.0f, 440.0f);

    ui.pop_clip();
    ui.rect_outline(0.0f, 0.0f, 1192.0f, 748.0f, ui::kLine, 24.0f, 1.25f);
    if (fib_hot || fib_spike_flash_ > 0.05f) {
        const float pulse = 0.58f + 0.42f * std::sin(anim_time_sec_ * 4.2f);
        const ui::Color border_col = fib_hot ? ui::kCoral : ui::kAmber;
        const float border_a = (fib_hot ? 0.42f * pulse : 0.0f) + std::min(0.40f, fib_spike_flash_ * 0.28f);
        ui.rect_outline(0.5f, 0.5f, 1191.0f, 747.0f, border_col.with_alpha(border_a), 23.5f, 1.6f);
    }
}

// ---------- Left Column: Markets (Smooth Scroll) + Multi-Position Cycle & Close Card ----------
void HoodwinkOverlay::render_f7_markets_col(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine,
                                            float x, float y, float w, float h)
{
    ui.rect(x, y, w, h, ui::kPlate, 20.0f);
    if (show_focus_ring() && f7_tab_ == F7CenterTab::ChartIntel && f7_focus_pane_ == 0) {
        ui.rect_outline(x, y, w, h, ui::kMint.with_alpha(0.35f), 20.0f, 1.5f);
    }

    const auto f7_list = filtered_markets_ex(snap, f7_sector_filter_, f7_markets_sort_mode_);
    constexpr int32_t kRows = 6;
    const int32_t n_tk = static_cast<int32_t>(f7_list.size());
    const int32_t max_sc = std::max<int32_t>(0, n_tk - kRows);
    f7_markets_scroll_ = std::clamp(f7_markets_scroll_, 0, max_sc);

    ui.text_in_box(x + 16.0f, y + 14.0f, 110.0f, 24.0f, "Markets", 16.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
    const std::string cnt_str = (n_tk == 0)
                                    ? "0/0"
                                    : (std::to_string(f7_markets_scroll_ + 1) + "-" +
                                       std::to_string(std::min<int32_t>(n_tk, f7_markets_scroll_ + kRows)) +
                                       "/" + std::to_string(n_tk));
    ui.text_in_box(x + 124.0f, y + 16.0f, 98.0f, 20.0f, cnt_str, 12.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_RIGHT);
    draw_scroll_controls(ui, x + w - 72.0f, y + 14.0f, f7_markets_scroll_, max_sc, 3);

    // Compact Filter & Sort Strip (All | Watch | Hot | Sort) matching Phone Markets!
    struct F7Chip { const char* lbl; const char* key; };
    static constexpr F7Chip kF7Chips[3] = {
        {"All", ""}, {"Watch", "__WATCHLIST__"}, {"Hot", "__DISRUPTED__"}
    };
    const float chip_y = y + 46.0f;
    for (int ci = 0; ci < 3; ++ci) {
        const float cx = x + 14.0f + static_cast<float>(ci) * 65.0f;
        const bool active = (f7_sector_filter_ == kF7Chips[ci].key);
        ui.rect(cx, chip_y, 60.0f, 24.0f, active ? ui::kWhite : ui::kRaised, 7.0f);
        ui.text_in_box(cx, chip_y, 60.0f, 24.0f, kF7Chips[ci].lbl, 11.0f, VISE_TEXT_WEIGHT_SEMIBOLD,
                       active ? ui::kNight : ui::kMist, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(cx, chip_y, 60.0f, 24.0f)) {
            f7_sector_filter_ = kF7Chips[ci].key;
            f7_markets_scroll_ = 0;
            f7_markets_scroll_px_ = 0.0f;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
        }
    }
    static constexpr const char* kF7Sort[5] = {"Sort", "Gain", "Drop", "Hi IV", "Hit"};
    const bool f7s_on = (f7_markets_sort_mode_ != 0);
    ui.rect(x + 210.0f, chip_y, 76.0f, 24.0f, f7s_on ? ui::kPine : ui::kRaised, 7.0f);
    ui.text_in_box(x + 210.0f, chip_y, 76.0f, 24.0f, kF7Sort[std::clamp(f7_markets_sort_mode_, 0, 4)],
                   11.0f, VISE_TEXT_WEIGHT_SEMIBOLD, f7s_on ? ui::kMint : ui::kMist, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(x + 210.0f, chip_y, 76.0f, 24.0f)) {
        f7_markets_sort_mode_ = (f7_markets_sort_mode_ + 1) % 5;
        f7_markets_scroll_ = 0;
        f7_markets_scroll_px_ = 0.0f;
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
    }

    const float list_top = y + 78.0f;
    const float list_h = h - 242.0f;
    update_list_drag(ui, 3, x, list_top, w - 12.0f, list_h, 57.0f, f7_markets_scroll_, max_sc);
    draw_scrollbar_interactive(ui, x + w - 7.0f, list_top + 4.0f, list_h - 8.0f, kRows, n_tk, f7_markets_scroll_, max_sc);

    const bool mouse_in_clip = (ui.local_my() >= list_top && ui.local_my() <= list_top + list_h);
    ui.push_clip(x + 4.0f, list_top, w - 14.0f, list_h);
    for (int32_t i = 0; i < n_tk; ++i) {
        const float ry = list_top + 2.0f + static_cast<float>(i) * 57.0f - f7_markets_scroll_px_;
        if (ry + 56.0f < list_top || ry > list_top + list_h)
            continue;

        const auto& t = *f7_list[static_cast<size_t>(i)];
        const bool sel = (t.symbol == selected_symbol_);
        const bool hov = mouse_in_clip && ui.hovered(x + 8.0f, ry, w - 20.0f, 56.0f);
        float flash = 0.0f;
        if (auto fit = ticker_flash_.find(t.symbol); fit != ticker_flash_.end())
            flash = fit->second;

        if (sel) {
            ui.rect(x + 8.0f, ry, w - 20.0f, 56.0f, ui::kRaised, 12.0f);
            if (show_focus_ring() && f7_tab_ == F7CenterTab::ChartIntel && f7_focus_pane_ == 0)
                ui.focus_ring(x + 8.0f, ry, w - 20.0f, 56.0f, 12.0f);
        } else if (hov) {
            ui.rect(x + 8.0f, ry, w - 20.0f, 56.0f, ui::kRaised.with_alpha(0.55f), 12.0f);
        }
        if (std::abs(flash) > 0.02f) {
            const ui::Color fc = (flash > 0.0f) ? ui::kMint : ui::kCoral;
            ui.rect(x + 8.0f, ry, w - 20.0f, 56.0f, fc.with_alpha(std::abs(flash) * 0.14f), 12.0f);
        }

        draw_logo_badge(ui, t.symbol, t.accent_hex, x + 16.0f, ry + 10.0f, 36.0f, 10.0f);
        ui.text_in_box(x + 58.0f, ry + 8.0f, 92.0f, 21.0f, t.symbol, 14.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(x + 58.0f, ry + 29.0f, 94.0f, 18.0f, ui.ellipsize(t.name, 92.0f, 12.0f, VISE_TEXT_WEIGHT_REGULAR), 12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);

        const bool flat = std::abs(t.change_pct) < 0.01;
        draw_sparkline(ui, t.sparkline, x + 158.0f, ry + 18.0f, 44.0f, 20.0f, t.change_pct >= 0.0, flat);

        ui.text_in_box(x + 206.0f, ry + 8.0f, 76.0f, 21.0f, ui::fmt_money(t.price, false), 14.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_RIGHT);
        const ui::Color pc = flat ? ui::kMist : (t.change_pct > 0.0 ? ui::kMint : ui::kCoral);
        ui.text_in_box(x + 206.0f, ry + 29.0f, 76.0f, 18.0f, ui::fmt_pct(t.change_pct, true), 12.0f, VISE_TEXT_WEIGHT_REGULAR, pc, VISE_TEXT_ALIGN_RIGHT);

        if (mouse_in_clip && ui.list_clicked(x + 14.0f, ry + 8.0f, 40.0f, 40.0f)) {
            preview_symbol_ = t.symbol;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
        } else if (mouse_in_clip && ui.list_clicked(x + 8.0f, ry, w - 20.0f, 56.0f)) {
            selected_symbol_ = t.symbol;
            selected_strike_idx_ = -1;
            selected_strike_price_ = 0.0;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
        }
    }
    ui.pop_clip();

    // Multi-Position Card with Cycle (< >) & Direct Close Button
    const float div_y = y + h - 156.0f;
    ui.rect(x + 16.0f, div_y, w - 32.0f, 1.0f, ui::kLine, 0.0f);

    const int32_t total_pos = static_cast<int32_t>(snap.option_positions.size() + snap.share_positions.size());
    const std::string pos_hdr = total_pos > 1 ? ("Positions (" + std::to_string(total_pos) + ")") : "My position";
    ui.text_in_box(x + 16.0f, div_y + 12.0f, 154.0f, 24.0f, pos_hdr, 15.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);

    if (total_pos > 1) {
        f7_pos_scroll_ = std::clamp(f7_pos_scroll_, 0, total_pos - 1);
        const std::string idx_s = std::to_string(f7_pos_scroll_ + 1) + "/" + std::to_string(total_pos);
        ui.text_in_box(x + 168.0f, div_y + 14.0f, 46.0f, 20.0f, idx_s, 12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_RIGHT);
        const bool p_hov = ui.hovered(x + w - 72.0f, div_y + 12.0f, 26.0f, 24.0f);
        ui.rect(x + w - 72.0f, div_y + 12.0f, 26.0f, 24.0f, p_hov ? ui::kHover : ui::kRaised, 6.0f);
        ui.text_in_box(x + w - 72.0f, div_y + 12.0f, 26.0f, 24.0f, "<", 12.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(x + w - 72.0f, div_y + 12.0f, 26.0f, 24.0f)) {
            f7_pos_scroll_ = (f7_pos_scroll_ - 1 + total_pos) % total_pos;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
        }
        const bool n_hov = ui.hovered(x + w - 42.0f, div_y + 12.0f, 26.0f, 24.0f);
        ui.rect(x + w - 42.0f, div_y + 12.0f, 26.0f, 24.0f, n_hov ? ui::kHover : ui::kRaised, 6.0f);
        ui.text_in_box(x + w - 42.0f, div_y + 12.0f, 26.0f, 24.0f, ">", 12.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(x + w - 42.0f, div_y + 12.0f, 26.0f, 24.0f)) {
            f7_pos_scroll_ = (f7_pos_scroll_ + 1) % total_pos;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
        }
    } else {
        f7_pos_scroll_ = 0;
    }

    const float cy = div_y + 44.0f;
    const float ch = 96.0f;
    ui.rect(x + 16.0f, cy, w - 32.0f, ch, ui::kRaised, 14.0f);

    if (total_pos > 0) {
        const int32_t n_opt = static_cast<int32_t>(snap.option_positions.size());
        const bool is_opt_item = (f7_pos_scroll_ < n_opt);
        if (is_opt_item) {
            const auto& p = snap.option_positions[static_cast<size_t>(f7_pos_scroll_)];
            const std::string ptitle = p.symbol + " " + ui::fmt_strike(p.strike) + " " + ui::option_side_short_title(p.kind, p.side);
            const std::string psub = std::to_string(p.contracts) + (p.contracts == 1 ? " ct · " : " cts · ") + ui::fmt_expiry(p.hours_remaining);
            ui.text_in_box(x + 28.0f, cy + 10.0f, 142.0f, 20.0f, ptitle, 14.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
            ui.text_in_box(x + 28.0f, cy + 31.0f, 142.0f, 17.0f, psub, 12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
            ui.text_in_box(x + 170.0f, cy + 10.0f, 104.0f, 20.0f, ui::fmt_money(p.market_value, false), 14.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_RIGHT);
            ui.text_in_box(x + 170.0f, cy + 31.0f, 104.0f, 17.0f, ui::fmt_money(p.unrealized_pnl, true), 12.0f, VISE_TEXT_WEIGHT_SEMIBOLD,
                           p.unrealized_pnl >= 0.0 ? ui::kMint : ui::kCoral, VISE_TEXT_ALIGN_RIGHT);

            const float by = cy + 58.0f;
            const bool ins_hov = ui.hovered(x + 26.0f, by, 120.0f, 28.0f);
            ui.rect(x + 26.0f, by, 120.0f, 28.0f, ins_hov ? ui::kHover : ui::kPlate, 8.0f);
            ui.text_in_box(x + 26.0f, by, 120.0f, 28.0f, "Inspect", 12.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
            if (ui.clicked(x + 26.0f, by, 120.0f, 28.0f)) {
                selected_symbol_ = p.symbol;
                f7_tab_ = F7CenterTab::OptionsChain;
            }

            const bool cl_hov = ui.hovered(x + 154.0f, by, 120.0f, 28.0f);
            const ui::Color cl_bg = (p.unrealized_pnl >= 0.0) ? (cl_hov ? ui::rgb_hex(0x63F3BE) : ui::kMint)
                                                              : (cl_hov ? ui::rgb_hex(0xFF8A92) : ui::kCoral);
            const std::string cl_lbl = "Close " + std::to_string(p.contracts) + (p.contracts == 1 ? " ct" : " cts");
            ui.rect(x + 154.0f, by, 120.0f, 28.0f, cl_bg, 8.0f);
            ui.text_in_box(x + 154.0f, by, 120.0f, 28.0f, cl_lbl, 12.0f, VISE_TEXT_WEIGHT_BOLD, ui::kNight, VISE_TEXT_ALIGN_CENTER);
            if (ui.clicked(x + 154.0f, by, 120.0f, 28.0f)) {
                OrderReceipt rc;
                rc.symbol = p.symbol;
                rc.instrument = ptitle;
                execute_and_record(engine, CmdCloseOption{p.id, 0}, std::move(rc));
            }
        } else {
            const auto& sp = snap.share_positions[static_cast<size_t>(f7_pos_scroll_ - n_opt)];
            ui.text_in_box(x + 28.0f, cy + 10.0f, 142.0f, 20.0f, sp.symbol + " shares", 14.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
            ui.text_in_box(x + 28.0f, cy + 31.0f, 142.0f, 17.0f, std::to_string(sp.quantity) + " sh", 12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
            ui.text_in_box(x + 170.0f, cy + 10.0f, 104.0f, 20.0f, ui::fmt_money(sp.market_value, false), 14.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_RIGHT);
            ui.text_in_box(x + 170.0f, cy + 31.0f, 104.0f, 17.0f, ui::fmt_money(sp.unrealized_pnl, true), 12.0f, VISE_TEXT_WEIGHT_SEMIBOLD,
                           sp.unrealized_pnl >= 0.0 ? ui::kMint : ui::kCoral, VISE_TEXT_ALIGN_RIGHT);

            const float by = cy + 58.0f;
            const bool ins_hov = ui.hovered(x + 26.0f, by, 120.0f, 28.0f);
            ui.rect(x + 26.0f, by, 120.0f, 28.0f, ins_hov ? ui::kHover : ui::kPlate, 8.0f);
            ui.text_in_box(x + 26.0f, by, 120.0f, 28.0f, "View chart", 12.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
            if (ui.clicked(x + 26.0f, by, 120.0f, 28.0f)) {
                selected_symbol_ = sp.symbol;
                f7_tab_ = F7CenterTab::ChartIntel;
            }

            const bool can_sell = (sp.unlocked_quantity > 0);
            const std::string sell_lbl = can_sell ? ("Sell " + std::to_string(sp.unlocked_quantity) + " sh") : "Locked";
            ui.rect(x + 154.0f, by, 120.0f, 28.0f, can_sell ? ui::kCoral : ui::kPlate, 8.0f);
            ui.text_in_box(x + 154.0f, by, 120.0f, 28.0f, sell_lbl, 12.0f, VISE_TEXT_WEIGHT_BOLD,
                           can_sell ? ui::kNight : ui::kDim, VISE_TEXT_ALIGN_CENTER);
            if (can_sell && ui.clicked(x + 154.0f, by, 120.0f, 28.0f)) {
                OrderReceipt rc;
                rc.symbol = sp.symbol;
                rc.instrument = sp.symbol + " shares";
                execute_and_record(engine, CmdSellShares{sp.symbol, sp.unlocked_quantity}, std::move(rc));
            }
        }
    } else {
        ui.text_in_box(x + 28.0f, cy + 22.0f, 244.0f, 21.0f, "No active positions", 14.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kMist, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(x + 28.0f, cy + 45.0f, 244.0f, 18.0f, "Open Options chain or Shares to trade", 12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kDim, VISE_TEXT_ALIGN_LEFT);
    }
}

// ---------- Center Column (Tab 1): F7 / Chart & Intel + Inline Shares Ticket + GPS ----------
void HoodwinkOverlay::render_f7_chart_col(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine,
                                          float x, float y, float w, float h)
{
    ui.rect(x, y, w, h, ui::kPlate, 20.0f);
    if (show_focus_ring() && f7_focus_pane_ == 1) {
        ui.rect_outline(x, y, w, h, ui::kMint.with_alpha(0.35f), 20.0f, 1.5f);
    }

    const UiTickerView* t = find_ticker(snap, selected_symbol_);
    if (!t) return;

    draw_logo_badge(ui, t->symbol, t->accent_hex, x + 16.0f, y + 18.0f, 36.0f, 10.0f);
    ui.text_in_box(x + 62.0f, y + 16.0f, 206.0f, 21.0f, ui.ellipsize(t->name, 202.0f, 14.5f, VISE_TEXT_WEIGHT_SEMIBOLD),
                   14.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
    ui.text_in_box(x + 62.0f, y + 38.0f, 206.0f, 18.0f, t->symbol + "  ·  " + t->sector, 12.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);

    // Watchlist Star button
    const float star_x = x + w - 206.0f;
    const bool st_hov = ui.hovered(star_x, y + 21.0f, 32.0f, 30.0f);
    ui.rect(star_x, y + 21.0f, 32.0f, 30.0f, st_hov ? ui::kHover : ui::kRaised, 9.0f);
    ui.icon_star(star_x + 16.0f, y + 36.0f, 7.2f, t->watchlisted ? ui::kAmber : ui::kMist, t->watchlisted);
    if (ui.clicked(star_x, y + 21.0f, 32.0f, 30.0f)) {
        engine.enqueue_command(CmdToggleWatchlist{t->symbol});
        toast_text_ = t->watchlisted ? ("Unpinned $" + t->symbol) : ("Pinned $" + t->symbol + " to watchlist");
        toast_is_error_ = false;
        toast_total_sec_ = 2.4f;
        toast_remaining_sec_ = 2.4f;
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
    }

    // Targets / GPS button (routes directly when 1 site, opens Targets dossier when multiple sites)
    const float gps_x = x + w - 168.0f;
    const bool gps_hov = ui.hovered(gps_x, y + 21.0f, 68.0f, 30.0f);
    const auto chart_sites = pois_for_symbol(snap, t->symbol);
    if (!chart_sites.empty() || t->has_poi) {
        ui.rect(gps_x, y + 21.0f, 68.0f, 30.0f, gps_hov ? ui::kPine : ui::kRaised, 9.0f);
        ui.icon_pin(gps_x + 14.0f, y + 36.0f, ui::kMint);
        const std::string btn_lbl = (chart_sites.size() > 1)
                                        ? ("(" + std::to_string(chart_sites.size()) + ")")
                                        : "GPS";
        ui.text_in_box(gps_x + 22.0f, y + 21.0f, 42.0f, 30.0f, btn_lbl, 12.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(gps_x, y + 21.0f, 68.0f, 30.0f)) {
            if (chart_sites.size() > 1) {
                open_f7_targets_for_symbol_locked(t->symbol);
                return;
            } else if (chart_sites.size() == 1) {
                route_to_poi_locked(engine, *chart_sites.front());
            } else {
                engine.enqueue_command(CmdSetTargetWaypoint{t->symbol});
                toast_text_ = "GPS routed to nearest $" + t->symbol + " facility";
                toast_is_error_ = false;
                toast_total_sec_ = 2.8f;
                toast_remaining_sec_ = 2.8f;
                push_feedback_cue_locked(UiFeedbackCueKind::FillSuccess, 0.5f);
            }
        }
    } else {
        ui.rect(gps_x, y + 21.0f, 68.0f, 30.0f, gps_hov ? ui::kHover : ui::kRaised, 9.0f);
        ui.text_in_box(gps_x, y + 21.0f, 68.0f, 30.0f, "Fleet", 11.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kMist, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(gps_x, y + 21.0f, 68.0f, 30.0f)) {
            toast_text_ = "$" + t->symbol + " is a mobile fleet target — watch highways";
            toast_is_error_ = false;
            toast_total_sec_ = 2.8f;
            toast_remaining_sec_ = 2.8f;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
        }
    }

    const int iv_pct = static_cast<int>(std::round(t->current_iv * 100.0));
    const ui::Color iv_bg = t->iv_elevated ? ui::kAmberBg : ui::kBlueBg;
    const ui::Color iv_fg = t->iv_elevated ? ui::kAmber : ui::kBlue;
    ui.rect(x + w - 92.0f, y + 21.0f, 76.0f, 30.0f, iv_bg, 10.0f);
    ui.text_in_box(x + w - 92.0f, y + 21.0f, 76.0f, 30.0f, "IV  " + std::to_string(iv_pct) + "%", 12.0f, VISE_TEXT_WEIGHT_SEMIBOLD, iv_fg, VISE_TEXT_ALIGN_CENTER);

    // Active Catalyst Phase badge
    std::string cat_lbl;
    ui::Color cat_bg = ui::kRaised;
    ui::Color cat_fg = ui::kMist;
    ui::describe_catalyst_badge(*t, cat_lbl, cat_bg, cat_fg);

    const std::vector<double> series = ui::chart_series_for_timeframe(*t, timeframe_idx_, true);
    const bool flat = std::abs(t->change_pct) < 0.01;
    const bool active_crash = (t->active_catalyst.phase == ShockPhase::Breaking ||
                               t->active_catalyst.phase == ShockPhase::Delivering ||
                               (t->is_disrupted && t->change_pct < -3.0));
    const bool active_rebound = (t->active_catalyst.phase == ShockPhase::Rebounding ||
                                 (t->rebound_opportunity && !active_crash));
    double scrub_val = t->price;
    float scrub_t = 1.0f;
    bool is_scrubbing = false;
    const std::string hit_lbl = !t->active_catalyst.label.empty()
                                    ? t->active_catalyst.label
                                    : (active_rebound ? "Rebound" : "Catalyst");
    if (chart_candle_mode_) {
        const auto& cvec = (timeframe_idx_ == 0) ? t->candles_1h
                           : (timeframe_idx_ == 1 ? t->candles_1d
                              : (timeframe_idx_ == 2 ? t->candles_1w : t->candles_1m));
        draw_candlestick_chart(ui, cvec.empty() ? t->candles_1h : cvec, x + 16.0f, y + 136.0f, w - 32.0f, 186.0f);
    } else {
        draw_area_chart(ui, series, t->session_open, x + 16.0f, y + 136.0f, w - 32.0f, 186.0f,
                        t->change_pct >= 0.0, flat,
                        t->active_catalyst.phase != ShockPhase::None || t->is_disrupted || t->rebound_opportunity,
                        hit_lbl, true, &scrub_val, &scrub_t, &is_scrubbing, timeframe_idx_);
    }

    const double shown_px = is_scrubbing ? scrub_val : t->price;
    const double base_px = (timeframe_idx_ == 1 && t->session_open > 1e-6)
                               ? t->session_open
                               : (!series.empty() ? series.front() : t->price);
    const double delta = shown_px - base_px;
    const double delta_pct = base_px > 1e-6 ? (delta / base_px) * 100.0 : t->change_pct;
    const bool s_flat = std::abs(delta_pct) < 0.01;
    const ui::Color dc = s_flat ? ui::kMist : (delta >= 0.0 ? ui::kMint : ui::kCoral);
    ui.text_in_box(x + 16.0f, y + 66.0f, 290.0f, 44.0f, ui::fmt_money(shown_px, false), 36.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);

    const bool scrutinized = is_ticker_scrutinized(snap, t->symbol);
    const std::string badge_lbl = scrutinized ? "FIB AUDIT" : cat_lbl;
    const ui::Color badge_bg = scrutinized ? ui::kRust : cat_bg;
    const ui::Color badge_fg = scrutinized ? ui::kCoral : cat_fg;
    float ctw = 0.0f, cth = 0.0f;
    ui.measure_text(badge_lbl, 12.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ctw, cth);
    const float cpw = std::clamp(ctw + 20.0f, 70.0f, 148.0f);
    ui.rect(x + w - 16.0f - cpw, y + 74.0f, cpw, 26.0f, badge_bg, 8.0f);
    ui.text_in_box(x + w - 16.0f - cpw, y + 74.0f, cpw, 26.0f, badge_lbl, 12.0f, VISE_TEXT_WEIGHT_SEMIBOLD, badge_fg, VISE_TEXT_ALIGN_CENTER);

    const std::string dline = ui::fmt_money(delta, !s_flat) + "  (" + ui::fmt_pct(delta_pct, !s_flat) + ")   " +
                              ui::timeframe_delta_suffix(timeframe_idx_);
    ui.text_in_box(x + 16.0f, y + 112.0f, 310.0f, 20.0f, dline, 14.0f, VISE_TEXT_WEIGHT_SEMIBOLD, dc, VISE_TEXT_ALIGN_LEFT);

    // F7 OHLC / Line toggle pill + Market Regime pill
    ui.rect(x + w - 168.0f, y + 110.0f, 72.0f, 22.0f, ui::kRaised, 7.0f);
    ui.text_in_box(x + w - 168.0f, y + 110.0f, 72.0f, 22.0f, regime_str(snap.regime), 11.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kMist, VISE_TEXT_ALIGN_CENTER);
    ui.rect(x + w - 90.0f, y + 110.0f, 74.0f, 22.0f, chart_candle_mode_ ? ui::kBlueBg : ui::kRaised, 7.0f);
    ui.text_in_box(x + w - 90.0f, y + 110.0f, 74.0f, 22.0f, chart_candle_mode_ ? "OHLC" : "Line",
                   11.0f, VISE_TEXT_WEIGHT_SEMIBOLD, chart_candle_mode_ ? ui::kBlue : ui::kMist, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(x + w - 92.0f, y + 108.0f, 78.0f, 26.0f)) {
        chart_candle_mode_ = !chart_candle_mode_;
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
    }

    const char* ax_l = "Open";
    const char* ax_m = "Mid";
    const char* ax_r = "Now";
    ui::timeframe_axis_labels(timeframe_idx_, ax_l, ax_m, ax_r);
    ui.text_in_box(x + 16.0f, y + 324.0f, 64.0f, 16.0f, ax_l, 12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kDim, VISE_TEXT_ALIGN_LEFT);
    ui.text_in_box(x + (w - 64.0f) * 0.5f, y + 324.0f, 64.0f, 16.0f, ax_m, 12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kDim, VISE_TEXT_ALIGN_CENTER);
    ui.text_in_box(x + w - 80.0f, y + 324.0f, 64.0f, 16.0f, ax_r, 12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kDim, VISE_TEXT_ALIGN_RIGHT);

    static constexpr const char* kRanges[5] = {"1H", "1D", "1W", "1M", "ALL"};
    const float rw = (w - 32.0f - 16.0f) / 5.0f;
    for (int i = 0; i < 5; ++i) {
        const float rx = x + 16.0f + static_cast<float>(i) * (rw + 4.0f);
        const bool active = (timeframe_idx_ == i);
        if (active)
            ui.rect(rx, y + 348.0f, rw, 30.0f, ui::kWhite, 9.0f);
        else if (ui.hovered(rx, y + 348.0f, rw, 30.0f))
            ui.rect(rx, y + 348.0f, rw, 30.0f, ui::kRaised, 9.0f);
        ui.text_in_box(rx, y + 348.0f, rw, 30.0f, kRanges[i], 13.0f, VISE_TEXT_WEIGHT_SEMIBOLD,
                       active ? ui::kNight : ui::kMist, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(rx, y + 348.0f, rw, 30.0f)) {
            timeframe_idx_ = i;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
        }
    }

    ui.rect(x + 16.0f, y + 390.0f, w - 32.0f, 1.0f, ui::kLine, 0.0f);

    if (f7_trade_shares_mode_) {
        // Inline Shares Buy/Sell Mini-Ticket
        int32_t held_qty = 0;
        for (const auto& sp : snap.share_positions)
            if (sp.symbol == t->symbol) held_qty = sp.unlocked_quantity;

        ui.text_in_box(x + 16.0f, y + 402.0f, 220.0f, 22.0f, t->symbol + " Spot Shares Ticket", 15.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(x + 240.0f, y + 404.0f, w - 256.0f, 20.0f, "Owned: " + std::to_string(held_qty) + " sh", 12.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kMist, VISE_TEXT_ALIGN_RIGHT);

        // Buy / Sell segmented
        ui.rect(x + 16.0f, y + 432.0f, 136.0f, 34.0f, ui::kRaised, 9.0f);
        ui.rect(x + (shares_sell_mode_ ? 86.0f : 20.0f), y + 436.0f, 62.0f, 26.0f, ui::kWhite, 7.0f);
        ui.text_in_box(x + 20.0f, y + 436.0f, 62.0f, 26.0f, "Buy", 12.5f, VISE_TEXT_WEIGHT_BOLD, shares_sell_mode_ ? ui::kMist : ui::kNight, VISE_TEXT_ALIGN_CENTER);
        ui.text_in_box(x + 86.0f, y + 436.0f, 62.0f, 26.0f, "Sell", 12.5f, VISE_TEXT_WEIGHT_BOLD, shares_sell_mode_ ? ui::kNight : ui::kMist, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(x + 20.0f, y + 432.0f, 64.0f, 34.0f)) shares_sell_mode_ = false;
        if (ui.clicked(x + 84.0f, y + 432.0f, 64.0f, 34.0f)) shares_sell_mode_ = true;

        // Wealth-aware presets + Hold-to-Accelerate - / + (scales up to full BuckMe bank / holdings!)
        const int32_t max_sh = compute_max_shares(snap, *t, shares_sell_mode_);
        const int32_t f7_presets[4] = {
            std::max(1, max_sh / 10),
            std::max(1, max_sh / 4),
            std::max(1, max_sh / 2),
            max_sh
        };
        static constexpr const char* kF7ShLbl[4] = {"10%", "25%", "50%", "MAX"};
        for (int qi = 0; qi < 4; ++qi) {
            const float qx = x + 160.0f + static_cast<float>(qi) * 56.0f;
            const bool qsel = (share_quantity_ == f7_presets[qi]);
            ui.rect(qx, y + 432.0f, 50.0f, 34.0f, qsel ? ui::kWhite : ui::kRaised, 9.0f);
            ui.text_in_box(qx, y + 432.0f, 50.0f, 34.0f, kF7ShLbl[qi], 12.0f, VISE_TEXT_WEIGHT_BOLD,
                           qsel ? ui::kNight : (qi == 3 ? ui::kMint : ui::kWhite), VISE_TEXT_ALIGN_CENTER);
            if (ui.clicked(qx, y + 432.0f, 50.0f, 34.0f)) share_quantity_ = f7_presets[qi];
        }

        // Hold-to-accelerate - / + buttons on right side of F7 shares row
        const float st_x = x + w - 92.0f;
        ui.rect(st_x, y + 432.0f, 34.0f, 34.0f, ui::kRaised, 8.0f);
        ui.text_in_box(st_x, y + 432.0f, 34.0f, 34.0f, "-", 15.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
        if (const int32_t dm = hold_stepper_delta(ui, 109, st_x, y + 432.0f, 34.0f, 34.0f, max_sh); dm > 0)
            share_quantity_ = std::max(1, share_quantity_ - dm);

        ui.rect(st_x + 42.0f, y + 432.0f, 34.0f, 34.0f, ui::kRaised, 8.0f);
        ui.text_in_box(st_x + 42.0f, y + 432.0f, 34.0f, 34.0f, "+", 15.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
        if (const int32_t dp = hold_stepper_delta(ui, 110, st_x + 42.0f, y + 432.0f, 34.0f, 34.0f, max_sh); dp > 0)
            share_quantity_ = std::min(max_sh, share_quantity_ + dp);

        const int32_t eff_qty = shares_sell_mode_ ? std::min(share_quantity_, std::max(1, held_qty)) : share_quantity_;
        const double est = t->price * static_cast<double>(eff_qty);
        const bool can_do = shares_sell_mode_ ? (held_qty > 0) : (snap.cash_available >= est);
        const std::string sum_str = (shares_sell_mode_ ? "Est. proceeds: " : "Est. cost: ") +
                                    ui::fmt_money(est, false) + " (" + std::to_string(eff_qty) + " x " + ui::fmt_money(t->price, false) + ")";
        ui.text_in_box(x + 16.0f, y + 478.0f, 310.0f, 24.0f, sum_str, 13.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);

        const float sub_x = x + w - 166.0f;
        ui.rect(sub_x, y + 474.0f, 150.0f, 36.0f, can_do ? (shares_sell_mode_ ? ui::kCoral : ui::kMint) : ui::kRaised, 10.0f);
        ui.text_in_box(sub_x, y + 474.0f, 150.0f, 36.0f,
                       shares_sell_mode_ ? ("Sell " + std::to_string(eff_qty) + " sh") : ("Buy " + std::to_string(eff_qty) + " sh"),
                       13.5f, VISE_TEXT_WEIGHT_BOLD, can_do ? ui::kNight : ui::kDim, VISE_TEXT_ALIGN_CENTER);
        if (can_do && ui.clicked(sub_x, y + 474.0f, 150.0f, 36.0f)) {
            submit_share_order(engine, snap, *t);
        }
    } else {
        // Intel + Rival & Downstream Supply-Chain Chips
        std::string intel_title = active_crash ? (t->sector + " supply disrupted")
                                               : (active_rebound ? "Rebound opportunity" : "Market intel");
        std::string intel_body = !t->active_catalyst.label.empty() ? t->active_catalyst.label : t->catalyst_hint;
        for (const auto& fp : snap.feed) {
            if (fp.primary_symbol == t->symbol && (fp.category == FeedCategory::Breaking || fp.category == FeedCategory::Recovery)) {
                intel_body = fp.headline;
                if (fp.category == FeedCategory::Breaking)
                    intel_title = t->sector + " deliveries halted";
                break;
            }
        }
        ui.text_in_box(x + 16.0f, y + 402.0f, 340.0f, 22.0f, intel_title, 15.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(x + 360.0f, y + 404.0f, 140.0f, 20.0f, t->sector, 12.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_RIGHT);
        ui.text_wrapped(x + 16.0f, y + 429.0f, w - 32.0f, 19.0f, 2, intel_body, 13.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist);

        // Rival & Downstream clickable chips strip
        float cx = x + 16.0f;
        const float chip_y = y + 478.0f;
        auto draw_link_chip = [&](const char* role, const UiRivalSummary& link) {
            const std::string lbl = std::string(role) + " $" + link.symbol + " " + ui::fmt_pct(link.change_pct, true);
            float lw = 0.0f, lh = 0.0f;
            ui.measure_text(lbl, 11.5f, VISE_TEXT_WEIGHT_SEMIBOLD, lw, lh);
            const float bw = std::clamp(lw + 18.0f, 110.0f, 168.0f);
            if (cx + bw > x + w - 14.0f) return;
            const bool chov = ui.hovered(cx, chip_y, bw, 28.0f);
            ui.rect(cx, chip_y, bw, 28.0f, chov ? ui::kHover : ui::kRaised, 8.0f);
            ui.text_in_box(cx, chip_y, bw, 28.0f, lbl, 11.5f, VISE_TEXT_WEIGHT_SEMIBOLD,
                           link.change_pct >= 0.0 ? ui::kMint : ui::kCoral, VISE_TEXT_ALIGN_CENTER);
            if (ui.clicked(cx, chip_y, bw, 28.0f)) {
                selected_symbol_ = link.symbol;
                selected_strike_idx_ = -1;
                selected_strike_price_ = 0.0;
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
            }
            cx += bw + 8.0f;
        };
        for (size_t ri = 0; ri < std::min<size_t>(2, t->rivals.size()); ++ri)
            draw_link_chip("Rival", t->rivals[ri]);
        for (size_t di = 0; di < std::min<size_t>(2, t->downstream.size()); ++di)
            draw_link_chip("Chain", t->downstream[di]);
    }

    // Bottom Action Bar: Company brief | Shares Ticket Toggle | Options chain
    const float btn_y = y + h - 62.0f;
    const float b1_w = 148.0f;
    const float b2_w = 144.0f;
    const float b3_w = w - 32.0f - b1_w - b2_w - 20.0f;

    const bool lp_hov = ui.hovered(x + 16.0f, btn_y, b1_w, 44.0f);
    ui.rect(x + 16.0f, btn_y, b1_w, 44.0f, lp_hov ? ui::kHover : ui::kRaised, 13.0f);
    ui.text_in_box(x + 16.0f, btn_y, b1_w, 44.0f, "Company brief", 13.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(x + 16.0f, btn_y, b1_w, 44.0f)) {
        preview_symbol_ = t->symbol;
    }

    const float b2_x = x + 16.0f + b1_w + 10.0f;
    const bool sh_hov = ui.hovered(b2_x, btn_y, b2_w, 44.0f);
    ui.rect(b2_x, btn_y, b2_w, 44.0f, f7_trade_shares_mode_ ? ui::kWhite : (sh_hov ? ui::kHover : ui::kRaised), 13.0f);
    ui.text_in_box(b2_x, btn_y, b2_w, 44.0f, f7_trade_shares_mode_ ? "Hide ticket" : "Trade shares",
                   13.5f, VISE_TEXT_WEIGHT_BOLD, f7_trade_shares_mode_ ? ui::kNight : ui::kWhite, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(b2_x, btn_y, b2_w, 44.0f)) {
        f7_trade_shares_mode_ = !f7_trade_shares_mode_;
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
    }

    const float b3_x = b2_x + b2_w + 10.0f;
    const bool oc_hov = ui.hovered(b3_x, btn_y, b3_w, 44.0f);
    ui.rect(b3_x, btn_y, b3_w, 44.0f, oc_hov ? ui::rgb_hex(0x63F3BE) : ui::kMint, 13.0f);
    ui.text_in_box(b3_x, btn_y, b3_w, 44.0f, "Options chain", 14.0f, VISE_TEXT_WEIGHT_BOLD, ui::kNight, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(b3_x, btn_y, b3_w, 44.0f)) {
        f7_tab_ = F7CenterTab::OptionsChain;
        push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.4f);
    }
}

// ---------- Center Column (Tab 2): F7 / Options Chain (Fixed matching_pos + Greeks + ITM/OTM) ----------
void HoodwinkOverlay::render_f7_options_col(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine,
                                            float x, float y, float w, float h)
{
    ui.rect(x, y, w, h, ui::kPlate, 20.0f);
    const UiTickerView* t = find_ticker(snap, selected_symbol_);
    if (!t) return;

    double exp_h = 24.0;
    if (!snap.expiry_hours.empty()) {
        expiry_idx_ = std::clamp(expiry_idx_, 0, static_cast<int32_t>(snap.expiry_hours.size()) - 1);
        exp_h = snap.expiry_hours[static_cast<size_t>(expiry_idx_)];
    }

    const OptionKind kind = (option_strategy_ == OptionStrategy::BuyCall ||
                             option_strategy_ == OptionStrategy::SellCoveredCall)
                                ? OptionKind::Call : OptionKind::Put;
    const bool is_writing = (option_strategy_ == OptionStrategy::SellCoveredCall ||
                             option_strategy_ == OptionStrategy::SellCashSecuredPut);
    const OptionSide target_side =
        (option_strategy_ == OptionStrategy::SellCoveredCall) ? OptionSide::ShortCovered
        : (option_strategy_ == OptionStrategy::SellCashSecuredPut) ? OptionSide::ShortCashSecured
        : OptionSide::Long;
    const UiOptionChainView& chain = cached_option_chain_locked(engine, snap.revision, t->symbol, kind, exp_h, 3);

    std::string mode_word = "Puts";
    if (option_strategy_ == OptionStrategy::BuyCall) mode_word = "Calls";
    else if (option_strategy_ == OptionStrategy::SellCoveredCall) mode_word = "Covered Calls";
    else if (option_strategy_ == OptionStrategy::SellCashSecuredPut) mode_word = "Cash-Secured Puts";

    const std::string opt_hdr = ui.ellipsize(t->symbol + " / " + mode_word, 188.0f, 15.5f, VISE_TEXT_WEIGHT_BOLD);
    ui.text_in_box(x + 16.0f, y + 16.0f, 190.0f, 24.0f, opt_hdr, 15.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);

    // Expiry pill
    float px = x + w - 16.0f - 62.0f;
    ui.rect(px, y + 14.0f, 62.0f, 28.0f, ui::kRaised, 8.0f);
    ui.text_in_box(px, y + 14.0f, 62.0f, 28.0f, ui::fmt_expiry(exp_h) + " exp", 12.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kMist, VISE_TEXT_ALIGN_CENTER);
    if (!snap.expiry_hours.empty() && ui.clicked(px, y + 14.0f, 62.0f, 28.0f)) {
        expiry_idx_ = (expiry_idx_ + 1) % static_cast<int32_t>(snap.expiry_hours.size());
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
    }

    // Greeks toggle pill
    px -= 58.0f;
    ui.rect(px, y + 14.0f, 54.0f, 28.0f, show_greeks_ ? ui::kBlueBg : ui::kRaised, 8.0f);
    if (show_greeks_) ui.rect_outline(px, y + 14.0f, 54.0f, 28.0f, ui::kBlue.with_alpha(0.65f), 8.0f, 1.0f);
    ui.text_in_box(px, y + 14.0f, 54.0f, 28.0f, "Greeks", 11.5f, VISE_TEXT_WEIGHT_SEMIBOLD,
                   show_greeks_ ? ui::kBlue : ui::kMist, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(px, y + 14.0f, 54.0f, 28.0f)) {
        show_greeks_ = !show_greeks_;
        push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
    }

    // Strategy pills
    const int n_strats = snap.phase2_writing_enabled ? 4 : 2;
    static constexpr const char* kShortStrat[4] = {"Call", "Put", "CC", "CSP"};
    const float spw = 38.0f;
    px -= 6.0f + static_cast<float>(n_strats) * (spw + 3.0f);
    for (int i = 0; i < n_strats; ++i) {
        const float bx = px + static_cast<float>(i) * (spw + 3.0f);
        const bool active = (static_cast<int>(option_strategy_) == i);
        ui.rect(bx, y + 14.0f, spw, 28.0f, active ? ui::kWhite : ui::kRaised, 8.0f);
        ui.text_in_box(bx, y + 14.0f, spw, 28.0f, kShortStrat[i], 12.0f, VISE_TEXT_WEIGHT_BOLD,
                       active ? ui::kNight : ui::kMist, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(bx, y + 14.0f, spw, 28.0f)) {
            option_strategy_ = static_cast<OptionStrategy>(i);
            selected_strike_idx_ = -1;
            selected_strike_price_ = 0.0;
            push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.35f);
        }
    }

    ui.text_in_box(x + 16.0f, y + 54.0f, 240.0f, 42.0f, ui::fmt_money(t->price, false), 34.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
    const int iv_pct = static_cast<int>(std::round(t->current_iv * 100.0));
    const ui::Color dc = t->change_pct >= 0.0 ? ui::kMint : ui::kCoral;
    const std::string sub = ui::fmt_pct(t->change_pct, true) + "  Today   ·   IV  " + std::to_string(iv_pct) + "%";
    ui.text_in_box(x + 16.0f, y + 98.0f, 318.0f, 20.0f, sub, 14.0f, VISE_TEXT_WEIGHT_SEMIBOLD, dc, VISE_TEXT_ALIGN_LEFT);

    const int32_t f7_sel_i = chain.strikes.empty() ? 0 : resolve_strike_index(chain);
    const int32_t f7_max_cts = chain.strikes.empty()
                                   ? 50000
                                   : compute_max_option_contracts(snap, *t, chain.strikes[static_cast<size_t>(f7_sel_i)], option_strategy_);

    ui.rect(x + w - 172.0f, y + 60.0f, 28.0f, 28.0f, ui::kRaised, 8.0f);
    ui.text_in_box(x + w - 172.0f, y + 60.0f, 28.0f, 28.0f, "-", 14.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
    if (const int32_t dm = hold_stepper_delta(ui, 107, x + w - 172.0f, y + 60.0f, 28.0f, 28.0f, f7_max_cts); dm > 0)
        order_contracts_ = std::max(1, order_contracts_ - dm);

    ui.text_in_box(x + w - 142.0f, y + 60.0f, 54.0f, 28.0f, "x" + ui::fmt_commas_fixed(static_cast<double>(order_contracts_), 0),
                   13.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);

    ui.rect(x + w - 86.0f, y + 60.0f, 28.0f, 28.0f, ui::kRaised, 8.0f);
    ui.text_in_box(x + w - 86.0f, y + 60.0f, 28.0f, 28.0f, "+", 14.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
    if (const int32_t dp = hold_stepper_delta(ui, 108, x + w - 86.0f, y + 60.0f, 28.0f, 28.0f, f7_max_cts); dp > 0)
        order_contracts_ = std::min(f7_max_cts, order_contracts_ + dp);

    const bool f7_at_max = (order_contracts_ >= f7_max_cts);
    ui.rect(x + w - 54.0f, y + 60.0f, 38.0f, 28.0f, f7_at_max ? ui::kPine : ui::kRaised, 8.0f);
    ui.text_in_box(x + w - 54.0f, y + 60.0f, 38.0f, 28.0f, "MAX", 11.0f, VISE_TEXT_WEIGHT_BOLD,
                   f7_at_max ? ui::kMint : ui::kMist, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(x + w - 54.0f, y + 60.0f, 38.0f, 28.0f)) {
        order_contracts_ = f7_max_cts;
        qty_slider_knob_scale_ = 1.24f;
    }

    // Compact draggable contract slider right underneath F7 stepper
    const uint32_t f7_acc = (option_strategy_ == OptionStrategy::BuyPut) ? 0xFF6F79u : 0x45EBB0u;
    draw_qty_slider(ui, 204, x + w - 172.0f, y + 98.0f, 156.0f, order_contracts_, 1, f7_max_cts, f7_acc, false);

    const float col_w = (w - 32.0f) * 0.25f;
    ui.text_in_box(x + 24.0f, y + 132.0f, col_w - 8.0f, 18.0f, "STRIKE", 12.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kMist, VISE_TEXT_ALIGN_LEFT);
    ui.text_in_box(x + 16.0f + col_w, y + 132.0f, col_w, 18.0f, is_writing ? "BID" : "PREMIUM", 12.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kMist, VISE_TEXT_ALIGN_CENTER);
    ui.text_in_box(x + 16.0f + col_w * 2.0f, y + 132.0f, col_w, 18.0f, "BREAKEVEN", 12.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kMist, VISE_TEXT_ALIGN_CENTER);
    const std::string c4 = (is_writing ? "CREDIT x " : "COST x ") + std::to_string(order_contracts_);
    ui.text_in_box(x + 16.0f + col_w * 3.0f, y + 132.0f, col_w - 8.0f, 18.0f, c4, 12.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kMist, VISE_TEXT_ALIGN_RIGHT);

    const int32_t n_strikes = static_cast<int32_t>(chain.strikes.size());
    if (n_strikes == 0) return;

    const int32_t count = std::min<int32_t>(6, n_strikes);
    const int32_t start_i = (n_strikes > 6) ? (n_strikes - 6) / 2 : 0;

    selected_strike_idx_ = resolve_strike_index(chain);
    const auto& cur_sq = chain.strikes[static_cast<size_t>(selected_strike_idx_)];
    if (selected_strike_price_ <= 0.01)
        selected_strike_price_ = cur_sq.strike;

    // Fixed matching_pos check: also matches OptionSide!
    const UiOptionPositionView* matching_pos = nullptr;
    for (const auto& op : snap.option_positions) {
        if (op.symbol == t->symbol && op.kind == kind && op.side == target_side &&
            std::abs(op.strike - cur_sq.strike) < 0.05) {
            matching_pos = &op;
            break;
        }
    }

    const bool bearish_row = (option_strategy_ == OptionStrategy::BuyPut) && (matching_pos == nullptr);
    const ui::Color sel_bg = bearish_row ? ui::kRust : ui::kPine;
    const ui::Color sel_fg = bearish_row ? ui::kCoral : ui::kMint;

    const float row_h = show_greeks_ ? 41.0f : 47.0f;
    float ry = y + 154.0f;
    for (int32_t i = start_i; i < start_i + count; ++i) {
        const auto& q = chain.strikes[static_cast<size_t>(i)];
        const bool sel = (i == selected_strike_idx_);
        const bool hov = ui.hovered(x + 16.0f, ry, w - 32.0f, row_h);
        if (sel) {
            ui.rect(x + 16.0f, ry, w - 32.0f, row_h, sel_bg, 11.0f);
            if (show_focus_ring()) ui.focus_ring(x + 16.0f, ry, w - 32.0f, row_h, 11.0f);
        } else if (hov) {
            ui.rect(x + 16.0f, ry, w - 32.0f, row_h, ui::kRaised, 11.0f);
        }

        const ui::Color row_c = sel ? sel_fg : ui::kWhite;
        const double per_sh = is_writing ? q.bid_per_share : q.ask_per_share;
        const double tot = (is_writing ? q.contract_bid : q.contract_ask) * static_cast<double>(order_contracts_);
        const double shown_be = is_writing ? q.writer_breakeven : q.breakeven;

        ui.text_in_box(x + 26.0f, ry, 68.0f, row_h, ui::fmt_strike(q.strike), 14.0f, VISE_TEXT_WEIGHT_SEMIBOLD, row_c, VISE_TEXT_ALIGN_LEFT);
        ui.rect(x + 94.0f, ry + (row_h - 18.0f) * 0.5f, 34.0f, 18.0f, q.in_the_money ? ui::kPine : ui::kRaised, 5.0f);
        ui.text_in_box(x + 94.0f, ry + (row_h - 18.0f) * 0.5f, 34.0f, 18.0f, q.in_the_money ? "ITM" : "OTM",
                       11.0f, VISE_TEXT_WEIGHT_BOLD, q.in_the_money ? ui::kMint : ui::kDim, VISE_TEXT_ALIGN_CENTER);

        ui.text_in_box(x + 16.0f + col_w, ry, col_w, row_h, ui::fmt_money(per_sh, false), 14.0f, VISE_TEXT_WEIGHT_SEMIBOLD, row_c, VISE_TEXT_ALIGN_CENTER);
        ui.text_in_box(x + 16.0f + col_w * 2.0f, ry, col_w, row_h, ui::fmt_money(shown_be, false), 14.0f, VISE_TEXT_WEIGHT_SEMIBOLD, row_c, VISE_TEXT_ALIGN_CENTER);
        ui.text_in_box(x + 16.0f + col_w * 3.0f, ry, col_w - 12.0f, row_h, ui::fmt_money_whole(tot), 14.0f, VISE_TEXT_WEIGHT_SEMIBOLD, row_c, VISE_TEXT_ALIGN_RIGHT);

        if (ui.clicked(x + 16.0f, ry, w - 32.0f, row_h)) {
            selected_strike_idx_ = i;
            selected_strike_price_ = q.strike;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
        }
        ry += row_h + 2.0f;
    }

    const auto& sq = chain.strikes[static_cast<size_t>(selected_strike_idx_)];

    if (show_greeks_) {
        const float gy = y + h - 186.0f;
        ui.rect(x + 16.0f, gy, w - 32.0f, 32.0f, ui::kRaised, 9.0f);
        const double gvals[4] = {sq.greeks.delta, sq.greeks.gamma, sq.greeks.theta, sq.greeks.vega};
        static constexpr const char* kGN[4] = {"Delta Δ", "Gamma Γ", "Theta Θ", "Vega ν"};
        const float gw = (w - 32.0f) * 0.25f;
        for (int gi = 0; gi < 4; ++gi) {
            const float gx = x + 16.0f + static_cast<float>(gi) * gw;
            const std::string gtxt = std::string(kGN[gi]) + " " + ui::fmt_greek(gvals[gi], gi == 1 ? 3 : 2);
            ui.text_in_box(gx, gy, gw, 32.0f, gtxt, 11.5f, VISE_TEXT_WEIGHT_SEMIBOLD,
                           (gi == 2 && gvals[gi] < 0.0) ? ui::kCoral : ui::kBlue, VISE_TEXT_ALIGN_CENTER);
        }
    }

    const float div_y = y + h - 144.0f;
    ui.rect(x + 16.0f, div_y, w - 32.0f, 1.0f, ui::kLine, 0.0f);

    const double sq_tot = (is_writing ? sq.contract_bid : sq.contract_ask) * static_cast<double>(order_contracts_);
    const double sq_be = is_writing ? sq.writer_breakeven : sq.breakeven;
    const float btn_y = y + h - 62.0f;

    if (matching_pos) {
        const std::string hdr = "Your " + ui::fmt_strike(matching_pos->strike) + " " +
                                ui::option_side_short_title(matching_pos->kind, matching_pos->side);
        const std::string rhs = std::to_string(matching_pos->contracts) + (matching_pos->contracts == 1 ? " contract" : " contracts");
        ui.text_in_box(x + 16.0f, div_y + 14.0f, 320.0f, 24.0f, hdr, 16.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(x + 340.0f, div_y + 16.0f, 160.0f, 20.0f, rhs, 12.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_RIGHT);
        const std::string det = "Entry  " + ui::fmt_money(matching_pos->cost_basis, false) +
                                "   /   Current value  " + ui::fmt_money(matching_pos->market_value, false);
        ui.text_in_box(x + 16.0f, div_y + 42.0f, w - 32.0f, 20.0f, det, 13.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);

        const float bw = (w - 32.0f - 12.0f) * 0.5f;
        ui.rect(x + 16.0f, btn_y, bw, 44.0f, ui::kRaised, 13.0f);
        ui.text_in_box(x + 16.0f, btn_y, bw, 44.0f, "Add " + std::to_string(order_contracts_) + " more", 14.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(x + 16.0f, btn_y, bw, 44.0f)) {
            submit_option_order(engine, snap, *t, chain);
        }

        ui.rect(x + 16.0f + bw + 12.0f, btn_y, bw, 44.0f, ui::kMint, 13.0f);
        ui.text_in_box(x + 16.0f + bw + 12.0f, btn_y, bw, 44.0f, "Close position", 14.0f, VISE_TEXT_WEIGHT_BOLD, ui::kNight, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(x + 16.0f + bw + 12.0f, btn_y, bw, 44.0f)) {
            OrderReceipt rc;
            rc.symbol = matching_pos->symbol;
            rc.instrument = hdr;
            execute_and_record(engine, CmdCloseOption{matching_pos->id, 0}, std::move(rc));
        }
    } else {
        const std::string hdr = t->symbol + " " + ui::fmt_strike(sq.strike) + " " + mode_word;
        const std::string rhs = std::to_string(order_contracts_) + (order_contracts_ == 1 ? " contract" : " contracts");
        ui.text_in_box(x + 16.0f, div_y + 14.0f, 320.0f, 24.0f, hdr, 16.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(x + 340.0f, div_y + 16.0f, 160.0f, 20.0f, rhs, 12.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_RIGHT);
        const std::string det = (is_writing ? "Est. credit  " : "Est. cost  ") + ui::fmt_money(sq_tot, is_writing) +
                                "   /   Breakeven  " + ui::fmt_money(sq_be, false);
        ui.text_in_box(x + 16.0f, div_y + 42.0f, w - 32.0f, 20.0f, det, 13.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);

        const bool bearish = (option_strategy_ == OptionStrategy::BuyPut);
        const ui::Color cta_c = bearish ? ui::kCoral : ui::kMint;
        const std::string cta_t = (is_writing ? "Write " : "Buy ") + std::to_string(order_contracts_) + " x " +
                                  ui::fmt_strike(sq.strike) + " " + mode_word + "  (" + ui::fmt_money(sq_tot, is_writing) + ")";
        if (!is_writing) {
            const float main_w = w - 32.0f - 126.0f;
            ui.rect(x + 16.0f, btn_y, main_w, 44.0f, cta_c, 13.0f);
            ui.text_in_box(x + 16.0f, btn_y, main_w, 44.0f, ui.ellipsize(cta_t, main_w - 16.0f, 13.5f, VISE_TEXT_WEIGHT_BOLD),
                           13.5f, VISE_TEXT_WEIGHT_BOLD, ui::kNight, VISE_TEXT_ALIGN_CENTER);
            if (ui.clicked(x + 16.0f, btn_y, main_w, 44.0f)) {
                submit_option_order(engine, snap, *t, chain);
            }

            const float sx = x + 16.0f + main_w + 8.0f;
            const bool sh = ui.hovered(sx, btn_y, 118.0f, 44.0f);
            ui.rect(sx, btn_y, 118.0f, 44.0f, sh ? ui::kHover : ui::kRaised, 13.0f);
            ui.rect_outline(sx, btn_y, 118.0f, 44.0f, ui::kAmber, 13.0f, 1.3f);
            ui.text_in_box(sx, btn_y + 4.0f, 118.0f, 18.0f, "Straddle", 12.5f, VISE_TEXT_WEIGHT_BOLD, ui::kAmber, VISE_TEXT_ALIGN_CENTER);
            ui.text_in_box(sx, btn_y + 22.0f, 118.0f, 16.0f, "Call + Put", 10.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_CENTER);
            if (ui.clicked(sx, btn_y, 118.0f, 44.0f)) {
                OrderReceipt rc;
                rc.symbol = t->symbol;
                rc.company_name = t->name;
                rc.title = "Straddle opened";
                rc.instrument = t->symbol + " " + ui::fmt_strike(sq.strike) + " Call + Put";
                rc.quantity = std::to_string(order_contracts_) + (order_contracts_ == 1 ? " straddle" : " straddles");
                rc.fill_price = "~" + ui::fmt_money(sq.contract_ask * 2.0, false);
                rc.total_label = "Est. total";
                rc.total_value = ui::fmt_money(sq_tot * 2.0, false);
                execute_and_record(engine, CmdBuyStraddle{t->symbol, sq.strike, exp_h, order_contracts_, 0}, std::move(rc));
            }
        } else {
            ui.rect(x + 16.0f, btn_y, w - 32.0f, 44.0f, cta_c, 13.0f);
            ui.text_in_box(x + 16.0f, btn_y, w - 32.0f, 44.0f, cta_t, 14.0f, VISE_TEXT_WEIGHT_BOLD, ui::kNight, VISE_TEXT_ALIGN_CENTER);
            if (ui.clicked(x + 16.0f, btn_y, w - 32.0f, 44.0f)) {
                submit_option_order(engine, snap, *t, chain);
            }
        }
    }
}

// ---------- Right Column: X Finance Live Feed (Smooth Scroll + Pane Focus) ----------
void HoodwinkOverlay::render_f7_feed_col(LayoutCtx& ui, const UiSnapshot& snap,
                                         float x, float y, float w, float h)
{
    ui.rect(x, y, w, h, ui::kPlate, 20.0f);
    if (show_focus_ring() && f7_tab_ == F7CenterTab::ChartIntel && f7_focus_pane_ == 2) {
        ui.rect_outline(x, y, w, h, ui::kMint.with_alpha(0.35f), 20.0f, 1.5f);
    }

    const auto ordered = filtered_feed(snap, f7_feed_category_filter_);
    constexpr int32_t kVisFeed = 4;
    const int32_t n_ord = static_cast<int32_t>(ordered.size());
    const int32_t max_sc = std::max<int32_t>(0, n_ord - kVisFeed);
    f7_feed_scroll_ = std::clamp(f7_feed_scroll_, 0, max_sc);

    ui.text_in_box(x + 16.0f, y + 14.0f, 150.0f, 24.0f, "X Finance", 16.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
    draw_scroll_controls(ui, x + w - 72.0f, y + 14.0f, f7_feed_scroll_, max_sc, 2);

    // Compact Category Filter Bar (All | Break | FIB | Flow) matching Phone Feed!
    static constexpr const char* kF7FeedCats[4] = {"All", "Break", "FIB", "Flow"};
    for (int ci = 0; ci < 4; ++ci) {
        const float cx = x + 14.0f + static_cast<float>(ci) * 69.0f;
        const bool active = (f7_feed_category_filter_ == ci);
        ui.rect(cx, y + 46.0f, 64.0f, 24.0f, active ? ui::kWhite : ui::kRaised, 7.0f);
        ui.text_in_box(cx, y + 46.0f, 64.0f, 24.0f, kF7FeedCats[ci], 11.0f, VISE_TEXT_WEIGHT_SEMIBOLD,
                       active ? ui::kNight : ui::kMist, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(cx, y + 46.0f, 64.0f, 24.0f)) {
            f7_feed_category_filter_ = ci;
            f7_feed_scroll_ = 0;
            f7_feed_scroll_px_ = 0.0f;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
        }
    }

    if (ordered.empty()) {
        ui.text_in_box(x + 20.0f, y + 100.0f, w - 40.0f, 40.0f, "No feed items match filter.", 13.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_CENTER);
        return;
    }

    const float list_top = y + 78.0f;
    const float list_h = h - 86.0f;
    update_list_drag(ui, 4, x, list_top, w - 12.0f, list_h, 144.0f, f7_feed_scroll_, max_sc);
    draw_scrollbar_interactive(ui, x + w - 7.0f, list_top + 4.0f, list_h - 12.0f, kVisFeed, n_ord, f7_feed_scroll_, max_sc);

    const bool mouse_in_clip = (ui.local_my() >= list_top && ui.local_my() <= list_top + list_h);
    ui.push_clip(x + 4.0f, list_top, w - 14.0f, list_h);
    for (int32_t i = 0; i < n_ord; ++i) {
        const float ry = list_top + 4.0f + static_cast<float>(i) * 144.0f - f7_feed_scroll_px_;
        if (ry + 136.0f < list_top || ry > list_top + list_h)
            continue;

        const auto& fp = *ordered[static_cast<size_t>(i)];
        const ui::Color cc = ui::feed_category_color(fp.category);
        const bool hov = mouse_in_clip && ui.hovered(x + 8.0f, ry, w - 20.0f, 134.0f);
        const bool foc = show_focus_ring() && f7_tab_ == F7CenterTab::ChartIntel && f7_focus_pane_ == 2 && i == f7_feed_scroll_;
        if (hov || foc)
            ui.rect(x + 8.0f, ry, w - 20.0f, 134.0f, ui::kRaised.with_alpha(0.65f), 12.0f);
        if (foc)
            ui.focus_ring(x + 8.0f, ry, w - 20.0f, 134.0f, 12.0f);

        bool drew_badge = false;
        if (fp.category == FeedCategory::FibWatch)
            drew_badge = logos_.draw_logo(ui.draw, "FIB_BADGE", ui.sx(x + 14.0f), ui.sy(ry + 4.0f), ui.sv(18.0f), ui.sv(18.0f), ui.eff_alpha(1.0f));
        else if (fp.category == FeedCategory::Breaking)
            drew_badge = logos_.draw_logo(ui.draw, "WEAZEL_BADGE", ui.sx(x + 14.0f), ui.sy(ry + 4.0f), ui.sv(18.0f), ui.sv(18.0f), ui.eff_alpha(1.0f));
        if (!drew_badge)
            ui.circle(x + 20.0f, ry + 13.0f, 3.5f, cc);

        ui.text_in_box(x + (drew_badge ? 36.0f : 30.0f), ry + 4.0f, 188.0f, 18.0f,
                       ui.ellipsize(fp.author_name, 184.0f, 13.5f, VISE_TEXT_WEIGHT_BOLD),
                       13.5f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
        ui.text_in_box(x + 230.0f, ry + 4.0f, 52.0f, 18.0f, ui::fmt_rel_age(snap.game_minutes, fp.game_minutes),
                       12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_RIGHT);

        ui.text_wrapped(x + 16.0f, ry + 28.0f, w - 36.0f, 18.5f, 3, fp.headline, 13.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist);
        ui.text_in_box(x + 16.0f, ry + 92.0f, 70.0f, 22.0f, ui::feed_label_upper(fp.category), 12.0f, VISE_TEXT_WEIGHT_SEMIBOLD, cc, VISE_TEXT_ALIGN_LEFT);

        std::string badge_str;
        ui::Color badge_fg = cc;
        if (fp.category == FeedCategory::FibWatch) {
            badge_str = "FIB heat  " + std::to_string(static_cast<int>(std::round(snap.fib_heat))) + "%";
            badge_fg = ui::kAmber;
        } else if (!fp.primary_symbol.empty()) {
            double mv = fp.observed_pct_move;
            if (std::abs(mv) > 0.0001 && std::abs(mv) <= 1.0)
                mv *= 100.0;
            else if (std::abs(mv) < 0.0001) {
                if (const auto* tk = find_ticker(snap, fp.primary_symbol))
                    mv = tk->change_pct;
            }
            badge_str = fp.primary_symbol + "  " + ui::fmt_pct(mv, true);
            badge_fg = (std::abs(mv) < 0.01) ? ui::kMist : (mv > 0.0 ? ui::kMint : ui::kCoral);
        }
        if (!badge_str.empty()) {
            float tw = 0.0f, th = 0.0f;
            ui.measure_text(badge_str, 12.0f, VISE_TEXT_WEIGHT_SEMIBOLD, tw, th);
            const float bw = std::clamp(tw + 18.0f, 96.0f, 160.0f);
            ui.rect(x + 92.0f, ry + 90.0f, bw, 24.0f, ui::kRaised, 11.5f);
            ui.text_in_box(x + 92.0f, ry + 90.0f, bw, 24.0f, badge_str, 12.0f, VISE_TEXT_WEIGHT_SEMIBOLD, badge_fg, VISE_TEXT_ALIGN_CENTER);
        }

        ui.rect(x + 16.0f, ry + 137.0f, w - 36.0f, 1.0f, ui::kLine, 0.0f);

        if (mouse_in_clip && !fp.primary_symbol.empty() && ui.list_clicked(x + 8.0f, ry, w - 20.0f, 134.0f)) {
            selected_symbol_ = fp.primary_symbol;
            selected_strike_idx_ = -1;
            selected_strike_price_ = 0.0;
            f7_tab_ = F7CenterTab::ChartIntel;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
        }
    }
    ui.pop_clip();
}

// ---------- F7 Tab 3: Leonida Targets Directory (Places | Companies) + Corporate Dossier ----------
void HoodwinkOverlay::render_f7_targets_workspace(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine,
                                                  float x, float y, float w, float h)
{
    const float gap = 16.0f;
    const float left_w = 716.0f;
    const float right_w = w - left_w - gap;
    const float right_x = x + left_w + gap;

    // ==================== LEFT PANE: Directory List ====================
    ui.rect(x, y, left_w, h, ui::kPlate, 20.0f);
    if (show_focus_ring() && f7_focus_pane_ == 0) {
        ui.rect_outline(x, y, left_w, h, ui::kMint.with_alpha(0.38f), 20.0f, 1.5f);
    }

    ui.text_in_box(x + 18.0f, y + 16.0f, 190.0f, 24.0f, "Leonida Targets",
                   17.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);

    // Gliding Places | Companies mode toggle
    const float mode_x = x + 212.0f;
    const float mode_y = y + 13.0f;
    const float mode_w = 184.0f;
    ui.rect(mode_x, mode_y, mode_w, 30.0f, ui::kRaised, 9.0f);
    const float mp_w = 88.0f;
    const float mp_tx = f7_targets_company_mode_ ? (mode_x + 93.0f) : (mode_x + 3.0f);
    if (!f7_targets_mode_pill_init_ || !ui.is_live_mouse) {
        f7_targets_mode_pill_x_ = mp_tx;
        f7_targets_mode_pill_init_ = true;
    } else {
        f7_targets_mode_pill_x_ = ui::anim::damp(f7_targets_mode_pill_x_, mp_tx, 18.0f, last_dt_);
    }
    ui.rect(f7_targets_mode_pill_x_, mode_y + 3.0f, mp_w, 24.0f, ui::kWhite, 7.0f);
    ui.text_in_box(mode_x + 3.0f, mode_y + 3.0f, mp_w, 24.0f, "Places", 12.0f, VISE_TEXT_WEIGHT_BOLD,
                   f7_targets_company_mode_ ? ui::kMist : ui::kNight, VISE_TEXT_ALIGN_CENTER);
    ui.text_in_box(mode_x + 93.0f, mode_y + 3.0f, mp_w, 24.0f, "Companies", 12.0f, VISE_TEXT_WEIGHT_BOLD,
                   f7_targets_company_mode_ ? ui::kNight : ui::kMist, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(mode_x, mode_y, mode_w * 0.5f, 30.0f)) {
        if (f7_targets_company_mode_) {
            f7_targets_company_mode_ = false;
            f7_targets_list_focus_idx_ = 0;
            f7_targets_list_scroll_ = 0;
            f7_targets_list_scroll_px_ = 0.0f;
            f7_focus_pane_ = 0;
            push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.35f);
        }
    }
    if (ui.clicked(mode_x + mode_w * 0.5f, mode_y, mode_w * 0.5f, 30.0f)) {
        if (!f7_targets_company_mode_) {
            f7_targets_company_mode_ = true;
            f7_targets_list_focus_idx_ = 0;
            f7_targets_list_scroll_ = 0;
            f7_targets_list_scroll_px_ = 0.0f;
            f7_focus_pane_ = 0;
            push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.35f);
        }
    }

    // Clean 4-pill filter strip matching F7 Markets restraint (zero 11-pill wall!)
    // Nearby | My Bets | Shells | Category cycler
    const float chip_y = y + 54.0f;
    static constexpr float kF7ScopeW[3] = {80.0f, 84.0f, 82.0f};
    float chip_x = x + 18.0f;
    for (int32_t fi = 0; fi < 3; ++fi) {
        const float cw = kF7ScopeW[fi];
        const bool active = (f7_targets_filter_idx_ == fi);
        ui.rect(chip_x, chip_y, cw, 26.0f, active ? ui::kWhite : ui::kRaised, 8.0f);
        ui.text_in_box(chip_x, chip_y, cw, 26.0f, ui::target_filter_label(fi),
                       11.5f, VISE_TEXT_WEIGHT_SEMIBOLD, active ? ui::kNight : ui::kMist, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(chip_x, chip_y, cw, 26.0f)) {
            f7_targets_filter_idx_ = fi;
            f7_targets_list_focus_idx_ = 0;
            f7_targets_list_scroll_ = 0;
            f7_targets_list_scroll_px_ = 0.0f;
            f7_focus_pane_ = 0;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
        }
        chip_x += cw + 8.0f;
    }
    {
        const bool cat_act = (f7_targets_filter_idx_ >= 3);
        const float cw = 112.0f;
        ui.rect(chip_x, chip_y, cw, 26.0f, cat_act ? ui::kWhite : ui::kRaised, 8.0f);
        const std::string clbl = cat_act
            ? ("Type: " + std::string(ui::target_filter_label(f7_targets_filter_idx_)))
            : "Type: All ▾";
        ui.text_in_box(chip_x, chip_y, cw, 26.0f, clbl,
                       11.5f, VISE_TEXT_WEIGHT_SEMIBOLD, cat_act ? ui::kNight : ui::kMist, VISE_TEXT_ALIGN_CENTER);
        if (ui.clicked(chip_x, chip_y, cw, 26.0f)) {
            f7_targets_filter_idx_ = cat_act
                ? ((f7_targets_filter_idx_ + 1 >= ui::kTargetFilterCount) ? 0 : (f7_targets_filter_idx_ + 1))
                : 3;
            f7_targets_list_focus_idx_ = 0;
            f7_targets_list_scroll_ = 0;
            f7_targets_list_scroll_px_ = 0.0f;
            f7_focus_pane_ = 0;
            push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
        }
    }

    const float list_top = y + 90.0f;
    const float list_h = h - 104.0f;
    constexpr float kRowStep = 60.0f;
    const int32_t kVisRows = std::max<int32_t>(1, static_cast<int32_t>(list_h / kRowStep));

    if (!f7_targets_company_mode_) {
        const auto places = filtered_places(snap, f7_targets_filter_idx_);
        const int32_t np = static_cast<int32_t>(places.size());
        const int32_t max_sc = std::max<int32_t>(0, np - kVisRows);
        f7_targets_list_scroll_ = std::clamp(f7_targets_list_scroll_, 0, max_sc);
        if (np > 0)
            f7_targets_list_focus_idx_ = std::clamp(f7_targets_list_focus_idx_, 0, np - 1);

        const std::string cnt_str = (np == 0)
                                        ? "0 / 0"
                                        : (std::to_string(f7_targets_list_scroll_ + 1) + "-" +
                                           std::to_string(std::min<int32_t>(np, f7_targets_list_scroll_ + kVisRows)) +
                                           " / " + std::to_string(np));
        ui.text_in_box(x + 412.0f, y + 18.0f, 218.0f, 20.0f, cnt_str + " places",
                       12.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_RIGHT);
        draw_scroll_controls(ui, x + left_w - 76.0f, y + 16.0f, f7_targets_list_scroll_, max_sc, 4);

        if (np == 0) {
            ui.rect(x + 16.0f, list_top + 8.0f, left_w - 32.0f, 72.0f, ui::kRaised, 14.0f);
            const std::string msg = (f7_targets_filter_idx_ == 1)
                ? "No open positions or watchlisted tickers have mapped facilities yet."
                : "No mapped facilities match this filter.";
            ui.text_in_box(x + 30.0f, list_top + 8.0f, left_w - 60.0f, 72.0f, msg,
                           13.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_CENTER);
        } else {
            update_list_drag(ui, 9, x + 8.0f, list_top, left_w - 20.0f, list_h, kRowStep, f7_targets_list_scroll_, max_sc);
            draw_scrollbar_interactive(ui, x + left_w - 9.0f, list_top + 4.0f, list_h - 8.0f, kVisRows, np, f7_targets_list_scroll_, max_sc);

            const bool in_clip = (ui.local_my() >= list_top && ui.local_my() <= list_top + list_h);
            ui.push_clip(x + 8.0f, list_top, left_w - 20.0f, list_h);
            for (int32_t i = 0; i < np; ++i) {
                const float ry = list_top + 2.0f + static_cast<float>(i) * kRowStep - f7_targets_list_scroll_px_;
                if (ry + 54.0f < list_top || ry > list_top + list_h)
                    continue;

                const UiPoiView* p = places[static_cast<size_t>(i)];
                const UiTickerView* tv = find_ticker(snap, p->ticker);
                const bool foc = show_focus_ring() && f7_focus_pane_ == 0 && f7_targets_list_focus_idx_ == i;
                const bool sel = (p->ticker == selected_symbol_);
                const bool hov = in_clip && ui.hovered(x + 12.0f, ry, left_w - 28.0f, 54.0f);
                const bool routed = (!active_routed_poi_id_.empty() && active_routed_poi_id_ == p->id);

                ui.rect(x + 12.0f, ry, left_w - 28.0f, 54.0f,
                        (hov || foc) ? ui::kHover : (sel ? ui::kRaised : ui::kNight.with_alpha(0.62f)), 12.0f);
                if (foc)
                    ui.focus_ring(x + 12.0f, ry, left_w - 28.0f, 54.0f, 12.0f);
                else if (sel)
                    ui.rect_outline(x + 12.0f, ry, left_w - 28.0f, 54.0f, ui::kMint.with_alpha(0.32f), 12.0f, 1.0f);

                draw_logo_badge(ui, p->ticker, tv ? tv->accent_hex : "#45EBB0", x + 22.0f, ry + 9.0f, 36.0f, 10.0f);
                ui.text_in_box(x + 68.0f, ry + 7.0f, 370.0f, 20.0f,
                               ui.ellipsize(p->label, 366.0f, 13.5f, VISE_TEXT_WEIGHT_SEMIBOLD),
                               13.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);

                // Crisp ticker pill + parent company name (zero bullet point or label soup!)
                const float tpw = ui.draw_ticker_pill(x + 68.0f, ry + 29.0f, p->ticker,
                                                      tv ? tv->accent_hex : "#45EBB0", 16.5f, 9.8f);
                if (tv) {
                    const float nx = x + 68.0f + tpw + 7.0f;
                    const float nw_max = std::max(80.0f, (x + 440.0f) - nx);
                    ui.text_in_box(nx, ry + 28.0f, nw_max, 18.0f,
                                   ui.ellipsize(tv->name, nw_max - 2.0f, 12.0f, VISE_TEXT_WEIGHT_REGULAR),
                                   12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
                }

                if (tv) {
                    const bool flat = std::abs(tv->change_pct) < 0.01;
                    const ui::Color pc = flat ? ui::kMist : (tv->change_pct > 0.0 ? ui::kMint : ui::kCoral);
                    ui.text_in_box(x + 452.0f, ry + 8.0f, 96.0f, 19.0f, ui::fmt_money(tv->price, false),
                                   13.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_RIGHT);
                    ui.text_in_box(x + 452.0f, ry + 28.0f, 96.0f, 17.0f, ui::fmt_pct(tv->change_pct, true),
                                   11.5f, VISE_TEXT_WEIGHT_REGULAR, pc, VISE_TEXT_ALIGN_RIGHT);
                }

                // Clean right-aligned distance + subtle pin only when routed/hovered/focused (zero repeated GPS boxes!)
                if (routed || hov || foc) {
                    ui.icon_pin(x + left_w - 102.0f, ry + 18.0f, ui::kMint);
                }
                ui.text_in_box(x + left_w - 94.0f, ry + 8.0f, 68.0f, 19.0f, ui::fmt_distance_m(p->distance_m),
                               13.0f, VISE_TEXT_WEIGHT_SEMIBOLD, routed ? ui::kMint : ui::kWhite, VISE_TEXT_ALIGN_RIGHT);
                ui.text_in_box(x + left_w - 94.0f, ry + 28.0f, 68.0f, 17.0f,
                               routed ? "Routed" : ui::poi_kind_short_label(p->kind),
                               11.5f, VISE_TEXT_WEIGHT_REGULAR, routed ? ui::kMint : ui::kDim, VISE_TEXT_ALIGN_RIGHT);

                if (in_clip && ui.list_clicked(x + 12.0f, ry, left_w - 28.0f, 54.0f)) {
                    selected_symbol_ = p->ticker;
                    f7_targets_list_focus_idx_ = i;
                    f7_targets_site_focus_idx_ = 0;
                    f7_targets_site_scroll_ = 0;
                    f7_targets_site_scroll_px_ = 0.0f;
                    f7_focus_pane_ = 0;
                    route_to_poi_locked(engine, *p);
                }
            }
            if (f7_targets_list_scroll_ < max_sc) {
                ui.rect_grad_v(x + 8.0f, list_top + list_h - 28.0f, left_w - 20.0f, 28.0f,
                               ui::kPlate.with_alpha(0.0f), ui::kPlate.with_alpha(0.95f));
            }
            ui.pop_clip();
        }
    } else {
        const auto comps = filtered_target_companies(snap, f7_targets_filter_idx_);
        const int32_t nc = static_cast<int32_t>(comps.size());
        const int32_t max_sc = std::max<int32_t>(0, nc - kVisRows);
        f7_targets_list_scroll_ = std::clamp(f7_targets_list_scroll_, 0, max_sc);
        if (nc > 0)
            f7_targets_list_focus_idx_ = std::clamp(f7_targets_list_focus_idx_, 0, nc - 1);

        const std::string cnt_str = (nc == 0)
                                        ? "0 / 0"
                                        : (std::to_string(f7_targets_list_scroll_ + 1) + "-" +
                                           std::to_string(std::min<int32_t>(nc, f7_targets_list_scroll_ + kVisRows)) +
                                           " / " + std::to_string(nc));
        ui.text_in_box(x + 412.0f, y + 18.0f, 218.0f, 20.0f, cnt_str + " companies",
                       12.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_RIGHT);
        draw_scroll_controls(ui, x + left_w - 76.0f, y + 16.0f, f7_targets_list_scroll_, max_sc, 4);

        if (nc == 0) {
            ui.rect(x + 16.0f, list_top + 8.0f, left_w - 32.0f, 72.0f, ui::kRaised, 14.0f);
            ui.text_in_box(x + 30.0f, list_top + 8.0f, left_w - 60.0f, 72.0f,
                           "No companies with mapped facilities match this filter.",
                           13.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_CENTER);
        } else {
            update_list_drag(ui, 9, x + 8.0f, list_top, left_w - 20.0f, list_h, kRowStep, f7_targets_list_scroll_, max_sc);
            draw_scrollbar_interactive(ui, x + left_w - 9.0f, list_top + 4.0f, list_h - 8.0f, kVisRows, nc, f7_targets_list_scroll_, max_sc);

            const bool in_clip = (ui.local_my() >= list_top && ui.local_my() <= list_top + list_h);
            ui.push_clip(x + 8.0f, list_top, left_w - 20.0f, list_h);
            for (int32_t i = 0; i < nc; ++i) {
                const float ry = list_top + 2.0f + static_cast<float>(i) * kRowStep - f7_targets_list_scroll_px_;
                if (ry + 54.0f < list_top || ry > list_top + list_h)
                    continue;

                const UiTickerView* tv = comps[static_cast<size_t>(i)];
                const auto sites = pois_for_symbol(snap, tv->symbol);
                const bool foc = show_focus_ring() && f7_focus_pane_ == 0 && f7_targets_list_focus_idx_ == i;
                const bool sel = (tv->symbol == selected_symbol_);
                const bool hov = in_clip && ui.hovered(x + 12.0f, ry, left_w - 28.0f, 54.0f);

                ui.rect(x + 12.0f, ry, left_w - 28.0f, 54.0f,
                        (hov || foc) ? ui::kHover : (sel ? ui::kRaised : ui::kNight.with_alpha(0.62f)), 12.0f);
                if (foc)
                    ui.focus_ring(x + 12.0f, ry, left_w - 28.0f, 54.0f, 12.0f);
                else if (sel)
                    ui.rect_outline(x + 12.0f, ry, left_w - 28.0f, 54.0f, ui::kMint.with_alpha(0.38f), 12.0f, 1.0f);

                draw_logo_badge(ui, tv->symbol, tv->accent_hex, x + 22.0f, ry + 9.0f, 36.0f, 10.0f);
                const std::string cname = ui.ellipsize(tv->name, 316.0f, 13.5f, VISE_TEXT_WEIGHT_SEMIBOLD);
                float cnw = 0.0f, cnh = 0.0f;
                ui.measure_text(cname, 13.5f, VISE_TEXT_WEIGHT_SEMIBOLD, cnw, cnh);
                ui.text_in_box(x + 68.0f, ry + 7.0f, cnw + 4.0f, 20.0f, cname,
                               13.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
                ui.draw_ticker_pill(x + 75.0f + cnw, ry + 8.5f, tv->symbol, tv->accent_hex, 17.0f, 10.0f);

                // Clean deduplicated storefronts / branches summary (e.g. "Quick Buck (2), Bargain World")
                const std::string preview = ui::summarize_company_sites(sites);
                ui.text_in_box(x + 68.0f, ry + 29.0f, 384.0f, 17.0f,
                               ui.ellipsize(preview, 380.0f, 12.0f, VISE_TEXT_WEIGHT_REGULAR),
                               12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);

                const bool flat = std::abs(tv->change_pct) < 0.01;
                const ui::Color pc = flat ? ui::kMist : (tv->change_pct > 0.0 ? ui::kMint : ui::kCoral);
                ui.text_in_box(x + 462.0f, ry + 8.0f, 90.0f, 19.0f, ui::fmt_money(tv->price, false),
                               13.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_RIGHT);
                ui.text_in_box(x + 462.0f, ry + 28.0f, 90.0f, 17.0f, ui::fmt_pct(tv->change_pct, true),
                               11.5f, VISE_TEXT_WEIGHT_REGULAR, pc, VISE_TEXT_ALIGN_RIGHT);

                const std::string site_cnt = std::to_string(sites.size()) + (sites.size() == 1 ? " site" : " sites");
                ui.text_in_box(x + 566.0f, ry + 8.0f, 122.0f, 19.0f, site_cnt,
                               13.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_RIGHT);
                if (!sites.empty()) {
                    ui.text_in_box(x + 566.0f, ry + 28.0f, 122.0f, 17.0f, ui::fmt_distance_m(sites.front()->distance_m),
                                   11.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kDim, VISE_TEXT_ALIGN_RIGHT);
                }

                if (in_clip && ui.list_clicked(x + 12.0f, ry, left_w - 28.0f, 54.0f)) {
                    selected_symbol_ = tv->symbol;
                    f7_targets_list_focus_idx_ = i;
                    f7_targets_site_focus_idx_ = 0;
                    f7_targets_site_scroll_ = 0;
                    f7_targets_site_scroll_px_ = 0.0f;
                    f7_focus_pane_ = 1;
                    push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.35f);
                }
            }
            if (f7_targets_list_scroll_ < max_sc) {
                ui.rect_grad_v(x + 8.0f, list_top + list_h - 28.0f, left_w - 20.0f, 28.0f,
                               ui::kPlate.with_alpha(0.0f), ui::kPlate.with_alpha(0.95f));
            }
            ui.pop_clip();
        }
    }

    // ==================== RIGHT PANE: Corporate Dossier & Site Picker ====================
    ui.rect(right_x, y, right_w, h, ui::kPlate, 20.0f);
    if (show_focus_ring() && f7_focus_pane_ == 1) {
        ui.rect_outline(right_x, y, right_w, h, ui::kMint.with_alpha(0.45f), 20.0f, 1.6f);
    }

    const UiTickerView* dt = find_ticker(snap, selected_symbol_);
    if (!dt && !snap.tickers.empty())
        dt = &snap.tickers.front();
    if (!dt)
        return;

    draw_logo_badge(ui, dt->symbol, dt->accent_hex, right_x + 16.0f, y + 16.0f, 38.0f, 10.0f);
    const std::string dname = ui.ellipsize(dt->name, 168.0f, 15.0f, VISE_TEXT_WEIGHT_BOLD);
    float dnw = 0.0f, dnh = 0.0f;
    ui.measure_text(dname, 15.0f, VISE_TEXT_WEIGHT_BOLD, dnw, dnh);
    ui.text_in_box(right_x + 64.0f, y + 15.0f, dnw + 4.0f, 21.0f, dname,
                   15.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
    ui.draw_ticker_pill(right_x + 70.0f + dnw, y + 17.0f, dt->symbol, dt->accent_hex, 17.0f, 10.0f);
    const std::string dsub = dt->is_etf ? "ETF" : dt->sector;
    ui.text_in_box(right_x + 64.0f, y + 37.0f, 224.0f, 18.0f, dsub,
                   12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);

    const float ch_btn_x = right_x + right_w - 112.0f;
    const bool ch_hov = ui.hovered(ch_btn_x, y + 19.0f, 96.0f, 32.0f);
    ui.rect(ch_btn_x, y + 19.0f, 96.0f, 32.0f, ch_hov ? ui::kHover : ui::kRaised, 10.0f);
    ui.text_in_box(ch_btn_x, y + 19.0f, 96.0f, 32.0f, "Open chart", 12.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_CENTER);
    if (ui.clicked(ch_btn_x, y + 19.0f, 96.0f, 32.0f)) {
        f7_tab_ = F7CenterTab::ChartIntel;
        f7_focus_pane_ = 1;
        push_feedback_cue_locked(UiFeedbackCueKind::Tab, 0.35f);
        return;
    }

    // Corporate Intel & Holdings Card
    float cy = y + 66.0f;
    const bool has_links = !dt->etf_constituents.empty() || !dt->parent_etfs.empty() || !dt->rivals.empty();
    const float card_h = has_links ? 104.0f : 68.0f;
    ui.rect(right_x + 16.0f, cy, right_w - 32.0f, card_h, ui::kRaised, 13.0f);
    ui.text_wrapped(right_x + 28.0f, cy + 12.0f, right_w - 56.0f, 18.0f, 2,
                    dt->catalyst_hint.empty() ? (dt->name + " (" + dt->sector + ")") : dt->catalyst_hint,
                    12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist);

    if (has_links) {
        float lx = right_x + 28.0f;
        const float ly = cy + 62.0f;
        auto draw_dossier_chip = [&](const std::string& label, const std::string& jump_sym, ui::Color fg) {
            float tw = 0.0f, th = 0.0f;
            ui.measure_text(label, 11.0f, VISE_TEXT_WEIGHT_SEMIBOLD, tw, th);
            const float bw = std::clamp(tw + 14.0f, 52.0f, 120.0f);
            if (lx + bw > right_x + right_w - 24.0f) return;
            const bool ch = ui.hovered(lx, ly, bw, 26.0f);
            ui.rect(lx, ly, bw, 26.0f, ch ? ui::kHover : ui::kPlate, 7.0f);
            ui.text_in_box(lx, ly, bw, 26.0f, label, 11.0f, VISE_TEXT_WEIGHT_SEMIBOLD, fg, VISE_TEXT_ALIGN_CENTER);
            if (ui.clicked(lx, ly, bw, 26.0f)) {
                selected_symbol_ = jump_sym;
                f7_targets_site_focus_idx_ = 0;
                f7_targets_site_scroll_ = 0;
                f7_targets_site_scroll_px_ = 0.0f;
                push_feedback_cue_locked(UiFeedbackCueKind::Click, 0.3f);
            }
            lx += bw + 6.0f;
        };

        if (dt->is_etf && !dt->etf_constituents.empty()) {
            for (size_t i = 0; i < std::min<size_t>(5, dt->etf_constituents.size()); ++i) {
                draw_dossier_chip("$" + dt->etf_constituents[i], dt->etf_constituents[i], ui::kBlue);
            }
        } else {
            for (size_t i = 0; i < std::min<size_t>(2, dt->parent_etfs.size()); ++i) {
                draw_dossier_chip("ETF $" + dt->parent_etfs[i], dt->parent_etfs[i], ui::kBlue);
            }
            for (size_t i = 0; i < std::min<size_t>(2, dt->rivals.size()); ++i) {
                const auto& rv = dt->rivals[i];
                draw_dossier_chip("Rival $" + rv.symbol, rv.symbol, rv.change_pct >= 0.0 ? ui::kMint : ui::kCoral);
            }
        }
    }
    cy += card_h + 14.0f;

    // Routable Locations List for Selected Company / ETF
    const auto sites = pois_for_symbol(snap, dt->symbol);
    const int32_t ns = static_cast<int32_t>(sites.size());
    ui.text_in_box(right_x + 16.0f, cy, 240.0f, 22.0f,
                   "Routable Locations (" + std::to_string(ns) + ")",
                   14.0f, VISE_TEXT_WEIGHT_BOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);

    const float slist_top = cy + 28.0f;
    const float slist_h = std::max(120.0f, (y + h - 14.0f) - slist_top);
    constexpr float kSiteStep = 58.0f;
    const int32_t kVisSites = std::max<int32_t>(1, static_cast<int32_t>(slist_h / kSiteStep));
    const int32_t max_ssc = std::max<int32_t>(0, ns - kVisSites);
    f7_targets_site_scroll_ = std::clamp(f7_targets_site_scroll_, 0, max_ssc);
    if (ns > 0)
        f7_targets_site_focus_idx_ = std::clamp(f7_targets_site_focus_idx_, 0, ns - 1);

    draw_scroll_controls(ui, right_x + right_w - 76.0f, cy - 2.0f, f7_targets_site_scroll_, max_ssc, 3);

    if (ns == 0) {
        ui.rect(right_x + 16.0f, slist_top + 6.0f, right_w - 32.0f, 76.0f, ui::kRaised, 13.0f);
        ui.text_wrapped(right_x + 28.0f, slist_top + 20.0f, right_w - 56.0f, 18.0f, 3,
                        "No static buildings mapped for $" + dt->symbol + " — moves via mobile fleets or macro catalysts.",
                        12.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist);
        return;
    }

    update_list_drag(ui, 10, right_x + 10.0f, slist_top, right_w - 22.0f, slist_h, kSiteStep, f7_targets_site_scroll_, max_ssc);
    draw_scrollbar_interactive(ui, right_x + right_w - 9.0f, slist_top + 4.0f, slist_h - 8.0f, kVisSites, ns, f7_targets_site_scroll_, max_ssc);

    const bool sin_clip = (ui.local_my() >= slist_top && ui.local_my() <= slist_top + slist_h);
    ui.push_clip(right_x + 10.0f, slist_top, right_w - 22.0f, slist_h);
    for (int32_t i = 0; i < ns; ++i) {
        const float ry = slist_top + 2.0f + static_cast<float>(i) * kSiteStep - f7_targets_site_scroll_px_;
        if (ry + 52.0f < slist_top || ry > slist_top + slist_h)
            continue;

        const UiPoiView* p = sites[static_cast<size_t>(i)];
        const bool foc = show_focus_ring() && f7_focus_pane_ == 1 && f7_targets_site_focus_idx_ == i;
        const bool hov = sin_clip && ui.hovered(right_x + 14.0f, ry, right_w - 30.0f, 52.0f);
        const bool routed = (!active_routed_poi_id_.empty() && active_routed_poi_id_ == p->id);

        ui.rect(right_x + 14.0f, ry, right_w - 30.0f, 52.0f, (hov || foc) ? ui::kHover : ui::kRaised, 11.0f);
        if (foc) ui.focus_ring(right_x + 14.0f, ry, right_w - 30.0f, 52.0f, 11.0f);

        ui.text_in_box(right_x + 24.0f, ry + 7.0f, right_w - 118.0f, 19.0f,
                       ui.ellipsize(p->label, right_w - 122.0f, 13.0f, VISE_TEXT_WEIGHT_SEMIBOLD),
                       13.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);

        // One quiet subtitle: underlying ticker (if ETF) or 1-word kind
        const std::string smeta = dt->is_etf
            ? ("$" + p->ticker)
            : std::string(ui::poi_kind_short_label(p->kind));
        ui.text_in_box(right_x + 24.0f, ry + 28.0f, right_w - 118.0f, 17.0f, smeta,
                       11.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);

        // Right-aligned distance + subtle pin on routed/hover/focus (no noisy GPS boxes!)
        if (routed || hov || foc) {
            ui.icon_pin(right_x + right_w - 94.0f, ry + 17.0f, ui::kMint);
        }
        ui.text_in_box(right_x + right_w - 86.0f, ry + 7.0f, 62.0f, 19.0f,
                       ui::fmt_distance_m(p->distance_m),
                       13.0f, VISE_TEXT_WEIGHT_SEMIBOLD, routed ? ui::kMint : ui::kWhite, VISE_TEXT_ALIGN_RIGHT);
        if (routed) {
            ui.text_in_box(right_x + right_w - 86.0f, ry + 28.0f, 62.0f, 17.0f, "Routed",
                           11.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kMint, VISE_TEXT_ALIGN_RIGHT);
        } else if (i == 0) {
            ui.text_in_box(right_x + right_w - 86.0f, ry + 28.0f, 62.0f, 17.0f, "Nearest",
                           11.0f, VISE_TEXT_WEIGHT_REGULAR, ui::kDim, VISE_TEXT_ALIGN_RIGHT);
        }

        if (sin_clip && ui.list_clicked(right_x + 14.0f, ry, right_w - 30.0f, 52.0f)) {
            f7_targets_site_focus_idx_ = i;
            f7_focus_pane_ = 1;
            route_to_poi_locked(engine, *p);
        }
    }
    if (f7_targets_site_scroll_ < max_ssc) {
        ui.rect_grad_v(right_x + 10.0f, slist_top + slist_h - 24.0f, right_w - 22.0f, 24.0f,
                       ui::kPlate.with_alpha(0.0f), ui::kPlate.with_alpha(0.95f));
    }
    ui.pop_clip();
}

// ---------- Floating F7 / Company Brief Popover (Animated Scale/Fade + Downstream + Set GPS) ----------
void HoodwinkOverlay::render_f7_company_preview(LayoutCtx& ui, const UiSnapshot& snap, HoodwinkEngine& engine,
                                                float modal_x, float modal_y, float modal_w, float modal_h)
{
    const UiTickerView* t = find_ticker(snap, preview_symbol_);
    if (!t) {
        preview_symbol_.clear();
        return;
    }

    const float pop_a = ui::anim::clamp01(f7_popover_t_);
    const float pop_e = ui::anim::ease_out_back(pop_a);
    const float pop_scale = 0.92f + 0.08f * pop_e;

    ui.rect(modal_x, modal_y, modal_w, modal_h, ui::kNight.with_alpha(0.58f * pop_a), 24.0f);

    const float pw = 368.0f;
    const float ph = 390.0f;
    const float px = modal_x + (modal_w - pw) * 0.5f;
    const float py = modal_y + (modal_h - ph) * 0.5f;

    if (ui.input.mouse_pressed && !ui.hovered(px, py, pw, ph)) {
        preview_symbol_.clear();
        return;
    }

    // Apply subtle scale/fade centered on the popover card
    LayoutCtx pui = ui;
    pui.alpha_mul *= pop_a;
    const float cx = px + pw * 0.5f;
    const float cy = py + ph * 0.5f;
    pui.scale = ui.scale * pop_scale;
    pui.ox = ui.sx(cx) - cx * pui.scale;
    pui.oy = ui.sy(cy) - cy * pui.scale;

    pui.rect(px, py, pw, ph, ui::kRaised, 21.0f);
    pui.rect_outline(px, py, pw, ph, ui::kLine, 21.0f, 1.25f);

    // Render official GTA VI company wordmark if bundled, alongside crisp icon badge
    draw_logo_badge(pui, t->symbol, t->accent_hex, px + 20.0f, py + 22.0f, 36.0f, 10.0f);
    const std::string wm_key = "WM_" + t->symbol;
    if (const RgbaImage* wm = logos_.find_image(wm_key); wm && wm->width > 0 && wm->height > 0) {
        const float wm_h = 20.0f;
        const float wm_w = std::min(196.0f, wm_h * (static_cast<float>(wm->width) / static_cast<float>(wm->height)));
        logos_.draw_logo(pui.draw, wm_key, pui.sx(px + 68.0f), pui.sy(py + 20.0f),
                         pui.sv(wm_w), pui.sv(wm_h), pui.eff_alpha(0.95f));
    } else {
        pui.text_in_box(px + 68.0f, py + 20.0f, 232.0f, 21.0f, pui.ellipsize(t->name, 228.0f, 14.5f, VISE_TEXT_WEIGHT_SEMIBOLD),
                        14.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
    }
    std::string sub_brief = t->sector + "  /  Leonida";
    if (t->weekly_dividend_yield_pct > 0.01) {
        char db[32]{};
        std::snprintf(db, sizeof(db), "  ·  %.2f%%/wk", t->weekly_dividend_yield_pct);
        sub_brief += db;
    }
    pui.text_in_box(px + 68.0f, py + 42.0f, 232.0f, 18.0f, sub_brief, 12.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);

    const bool cl_hov = pui.hovered(px + pw - 48.0f, py + 16.0f, 36.0f, 36.0f);
    if (cl_hov) pui.rect(px + pw - 46.0f, py + 18.0f, 32.0f, 32.0f, ui::kHover, 10.0f);
    pui.icon_close(px + pw - 42.0f, py + 22.0f, ui::kMist);
    if (pui.clicked(px + pw - 48.0f, py + 16.0f, 36.0f, 36.0f)) {
        preview_symbol_.clear();
        return;
    }

    pui.text_in_box(px + 20.0f, py + 78.0f, 120.0f, 19.0f, "Rival", 13.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
    if (!t->rivals.empty()) {
        const auto& riv = t->rivals.front();
        const std::string rstr = "$" + riv.symbol + "   " + ui::fmt_pct(riv.change_pct, true);
        pui.text_in_box(px + 150.0f, py + 78.0f, pw - 170.0f, 19.0f, rstr, 13.5f, VISE_TEXT_WEIGHT_SEMIBOLD,
                        riv.change_pct >= 0.0 ? ui::kMint : ui::kCoral, VISE_TEXT_ALIGN_RIGHT);
    } else {
        pui.text_in_box(px + 150.0f, py + 78.0f, pw - 170.0f, 19.0f, "None", 13.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kDim, VISE_TEXT_ALIGN_RIGHT);
    }

    pui.text_in_box(px + 20.0f, py + 104.0f, 120.0f, 19.0f, "Downstream", 13.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
    if (!t->downstream.empty()) {
        std::string ds_str;
        for (size_t i = 0; i < std::min<size_t>(2, t->downstream.size()); ++i) {
            if (i > 0) ds_str += ", ";
            ds_str += "$" + t->downstream[i].symbol + " " + ui::fmt_pct(t->downstream[i].change_pct, true);
        }
        pui.text_in_box(px + 140.0f, py + 104.0f, pw - 160.0f, 19.0f, pui.ellipsize(ds_str, pw - 160.0f, 13.0f, VISE_TEXT_WEIGHT_SEMIBOLD),
                        13.0f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kBlue, VISE_TEXT_ALIGN_RIGHT);
    } else {
        pui.text_in_box(px + 150.0f, py + 104.0f, pw - 170.0f, 19.0f, "Direct", 13.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kDim, VISE_TEXT_ALIGN_RIGHT);
    }

    pui.text_in_box(px + 20.0f, py + 130.0f, 120.0f, 19.0f, "Volatility", 13.5f, VISE_TEXT_WEIGHT_REGULAR, ui::kMist, VISE_TEXT_ALIGN_LEFT);
    const int iv_pct = static_cast<int>(std::round(t->current_iv * 100.0));
    pui.text_in_box(px + 150.0f, py + 130.0f, pw - 170.0f, 19.0f, std::to_string(iv_pct) + "%", 13.5f, VISE_TEXT_WEIGHT_SEMIBOLD,
                    t->iv_elevated ? ui::kAmber : ui::kBlue, VISE_TEXT_ALIGN_RIGHT);

    pui.rect(px + 20.0f, py + 162.0f, pw - 40.0f, 1.0f, ui::kLine, 0.0f);
    pui.text_in_box(px + 20.0f, py + 174.0f, 94.0f, 22.0f, t->symbol, 15.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kWhite, VISE_TEXT_ALIGN_LEFT);
    const std::string qstr = ui::fmt_money(t->price, false) + "   " + ui::fmt_pct(t->change_pct, true);
    pui.text_in_box(px + 124.0f, py + 174.0f, pw - 144.0f, 22.0f, qstr, 15.5f, VISE_TEXT_WEIGHT_SEMIBOLD,
                    t->change_pct >= 0.0 ? ui::kMint : ui::kCoral, VISE_TEXT_ALIGN_RIGHT);

    draw_sparkline(pui, t->sparkline, px + 20.0f, py + 202.0f, pw - 40.0f, 56.0f, t->change_pct >= 0.0, std::abs(t->change_pct) < 0.01);

    // Set GPS / Browse Targets CTA (honest check against mapped POIs)
    const bool gps_hov = pui.hovered(px + 20.0f, py + 274.0f, pw - 40.0f, 42.0f);
    const auto pop_sites = pois_for_symbol(snap, t->symbol);
    if (!pop_sites.empty() || t->has_poi) {
        pui.rect(px + 20.0f, py + 274.0f, pw - 40.0f, 42.0f, gps_hov ? ui::kPine : ui::kPlate, 12.0f);
        pui.rect_outline(px + 20.0f, py + 274.0f, pw - 40.0f, 42.0f, ui::kMint.with_alpha(0.45f), 12.0f, 1.0f);
        pui.icon_pin(px + 66.0f, py + 295.0f, ui::kMint);
        const std::string cta_lbl = (pop_sites.size() > 1)
                                        ? ("   View All " + std::to_string(pop_sites.size()) + " Targets & GPS")
                                        : "   Set GPS to Nearest Facility";
        pui.text_in_box(px + 20.0f, py + 274.0f, pw - 40.0f, 42.0f, cta_lbl, 13.5f, VISE_TEXT_WEIGHT_BOLD, ui::kMint, VISE_TEXT_ALIGN_CENTER);
        if (pui.clicked(px + 20.0f, py + 274.0f, pw - 40.0f, 42.0f)) {
            if (pop_sites.size() > 1) {
                open_f7_targets_for_symbol_locked(t->symbol);
                preview_symbol_.clear();
                return;
            } else if (pop_sites.size() == 1) {
                route_to_poi_locked(engine, *pop_sites.front());
                preview_symbol_.clear();
                return;
            } else {
                engine.enqueue_command(CmdSetTargetWaypoint{t->symbol});
                toast_text_ = "GPS routed to nearest $" + t->symbol + " facility";
                toast_is_error_ = false;
                toast_total_sec_ = 2.8f;
                toast_remaining_sec_ = 2.8f;
                push_feedback_cue_locked(UiFeedbackCueKind::FillSuccess, 0.55f);
                preview_symbol_.clear();
                return;
            }
        }
    } else {
        pui.rect(px + 20.0f, py + 274.0f, pw - 40.0f, 42.0f, ui::kPlate, 12.0f);
        pui.text_in_box(px + 20.0f, py + 274.0f, pw - 40.0f, 42.0f, "Mobile Fleet Catalyst — Watch Highways",
                        12.5f, VISE_TEXT_WEIGHT_SEMIBOLD, ui::kMist, VISE_TEXT_ALIGN_CENTER);
    }

    pui.rect(px + 20.0f, py + 326.0f, pw - 40.0f, 44.0f, ui::kMint, 13.0f);
    if (show_focus_ring()) pui.focus_ring(px + 18.0f, py + 324.0f, pw - 36.0f, 48.0f, 14.0f);
    pui.text_in_box(px + 20.0f, py + 326.0f, pw - 40.0f, 44.0f, "Open chart", 15.0f, VISE_TEXT_WEIGHT_BOLD, ui::kNight, VISE_TEXT_ALIGN_CENTER);
    if (pui.clicked(px + 20.0f, py + 326.0f, pw - 40.0f, 44.0f)) {
        selected_symbol_ = t->symbol;
        selected_strike_idx_ = -1;
        selected_strike_price_ = 0.0;
        f7_tab_ = F7CenterTab::ChartIntel;
        preview_symbol_.clear();
    }
}

} // namespace hoodwink
