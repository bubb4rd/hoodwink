<div align="center">

<img src="docs/images/hoodwink-mark.svg" alt="Hoodwink Logo" width="84" />

# Hoodwink

**Plan. Hit. Profit.**

A live stock market, options, and insider-trading mod for offline Grand Theft Auto VI. Buy puts on a company on your smartphone, drive across Leonida to rob its stores or blow up its trucks, and cash out when the news breaks. Just watch your FIB heat.

[![GTA VI](https://img.shields.io/badge/GTA%20VI-1.0.2.1-45EBB0?style=flat-square&labelColor=0D1117)](https://github.com/bubb4rd/hoodwink)
[![Loader](https://img.shields.io/badge/Loader-VISE-45EBB0?style=flat-square&labelColor=0D1117)](https://github.com/letilav0/VISE)
[![Mode](https://img.shields.io/badge/Mode-Offline%20Story-1F2937?style=flat-square&labelColor=0D1117)](#compatibility)
[![Controls](https://img.shields.io/badge/Input-DualSense%20%7C%20Xbox%20%7C%20KB%26M-1F2937?style=flat-square&labelColor=0D1117)](#controls)

[Preview](#in-game-preview) • [Plan. Hit. Profit.](#plan-hit-profit) • [Compatibility](#compatibility) • [Installation](#installation) • [Controls](#controls) • [For Developers](#for-developers) • [Contributing](CONTRIBUTING.md)

</div>

---

<p align="center">
  <img src="docs/images/hero-in-car-depot.jpg" alt="Hoodwink running on the GTA VI smartphone inside a car showing a live RON Oil crash after a fuel depot blast" width="100%" />
</p>

<p align="center">
  <sub><em>Phone mockup after a fuel depot blast. Live crash chart, breaking news, rival rally, supply-chain ripples, and your FIB heat bar.</em></sub>
</p>

---

## Rig the Market From the Streets

Hoodwink ties Leonida's stock market to what you actually do in the world, all from **Lucia and Jason's smartphone**. You also get a full-screen trading desk (`F7`) whenever you want a wider view to plan your next move.

- **Move prices yourself.** Rob Fleeca branches, torch RON Oil depots, hijack GoPostal vans, or cause chaos across **137 mapped Leonida locations** and **27 vehicle fleets**. The market reacts to what you hit.
- **61 tickers across 17 sectors.** Trade fuel, banks, logistics, fast food, airlines, security firms, nightlife, crypto, and ETFs. Hurting one company lifts its rivals and drags down the businesses that depend on it.
- **Trade the crash and the recovery.** Buy **Puts** before a hit to profit as a stock drops, buy **Calls** on its biggest competitor, then buy the dip or sell **Covered Calls** and **Cash-Secured Puts** while the company recovers.
- **Real BuckMe payouts.** Trades pull from and settle straight into your in-game **BuckMe** bank account. Hoodwink stores positions separately, but trades can change your story balance.
- **Lives on your phone.** Launch Hoodwink from the native smartphone home screen with **In-Hand 3D Phone Glass** rendering and unread notification dots, or press `F7` to open the full 3-column trading desk.

---

## In-Game Preview

### On Your GTA VI Smartphone (Mockups)

<table>
  <tr>
    <td width="33%" align="center">
      <img src="docs/images/mockup-phone-home.jpg" alt="Hoodwink Portfolio Home screen on handheld smartphone" />
      <br />
      <strong>Portfolio & BuckMe Balance</strong><br />
      <sub>See your live equity chart, linked BuckMe buying power, open positions, watchlist, and FIB heat in one place.</sub>
    </td>
    <td width="33%" align="center">
      <img src="docs/images/mockup-phone-options.jpg" alt="Hoodwink RON Options chain on in-car smartphone" />
      <br />
      <strong>Options Chain</strong><br />
      <sub>Pick Calls or Puts with clear strikes, breakevens, and total cost before placing an order.</sub>
    </td>
    <td width="33%" align="center">
      <img src="docs/images/mockup-phone-feed.jpg" alt="Hoodwink Live X Finance Feed on handheld smartphone" />
      <br />
      <strong>Live X Finance Feed</strong><br />
      <sub>Track breaking alerts from Weazel News, VCN News, Daily Globe, and suspicious trade flags from FIB Market Watch.</sub>
    </td>
  </tr>
</table>

### Full-Screen Trading Desk (`F7`)

Need more room to compare strikes, scout targets, and read the news feed side by side? Press **`F7`** (or **`Y` / `Triangle`** on controller) to switch between your phone and the desktop view.

<p align="center">
  <img src="docs/images/terminal-f7-chart.png" alt="Hoodwink F7 Expanded Terminal showing Chart and Intel with Markets and Live X Finance Feed" width="100%" />
</p>

<p align="center">
  <img src="docs/images/terminal-f7-options.png" alt="Hoodwink F7 Expanded Terminal showing the RON Options Chain and live position" width="100%" />
</p>

---

## Plan. Hit. Profit.

Try this trade on RON Oil.

1. **Plan the play.** Open your phone and pick a target. Buy **Puts** on the company you are about to hit, or buy **Calls** and shares in its rival (for example, `$LTD` before hitting `$RON`, or `$GRP` security before hitting a bank).
2. **Hit the target.** Put the phone away and go to work. Rob a Fleeca branch or 24/7, blow up a RON fuel depot or tanker, hijack GoPostal delivery vans, or take advantage of a tropical storm grounding FlyUS flights.
3. **Watch the fallout hit.** After a short news delay, Weazel News and VCN break the story. The target stock drops, rivals climb (`$RON` hit -> `$LTD` surges), and downstream companies slip (`$GP`, `$FLY`) while your puts pay out.
4. **Play the rebound and watch your FIB heat.** Close your puts at the bottom and buy the dip as businesses recover. Keep an eye on **FIB Heat (0 to 100%)**. Placing big trades right before sabotage puts FIB Market Watch on you with compliance texts, calls, wider spreads, and optional SWAT raids if you push it too far.

---

## Compatibility

Hoodwink targets **GTA VI `1.0.2.1`** on Windows x64 in offline story mode. Other builds and runners are unverified.

| Component | What you need |
| --- | --- |
| [VISE](https://github.com/letilav0/VISE) | Install the runtime separately. Enable native plugins and Luau for the [phone companion](scripts/hoodwink_phone.luau). |
| Launcher | Check for flat VISE plugin support. Compatibility with Tequila, VODKA or LARP depends on the runner and its configuration. |
| [Money Uncap](https://github.com/bubb4rd/gta-vi-mods/tree/main/mods/money-uncap) *(optional, recommended)* | Helper plugin from my [gta-vi-mods](https://github.com/bubb4rd/gta-vi-mods) repo that lifts the BuckMe cash cap for big trade payouts. |

---

## Installation

1. Close the game and back up your story save. Hoodwink can change in-game balances. For updates, also back up `plugins/hoodwink/data/` and `plugins/hoodwink/config/`.
2. Download the Windows ZIP from [Releases](https://github.com/bubb4rd/hoodwink/releases/latest) and verify its SHA-256 against `SHA256SUMS.txt`, or [build and stage Hoodwink](#for-developers). Enable VISE with native plugin and Luau support. Copy the **contents** of the ZIP or `build/stage/` into the runner root, keeping the directory structure and licenses. Avoid loading a second copy through a package manager.
3. Verify `plugins/hoodwink.asi`, `plugins/hoodwink/config/hoodwink.json` and `scripts/hoodwink_phone.luau` under that root. Put local overrides in `plugins/hoodwink/config/hoodwink.user.json` so updates can replace the defaults.
4. In offline story mode, press **F6** for the phone or **F7** for the desk. If neither opens, check the runner log for plugin loading errors and confirm the paths above.

The staged files use the flat layout. The separate Tequila helper requires a privately assembled package with a manifest and artwork. It updates both Classic and Native installations and creates a ZIP that can include local images. Keep that ZIP private pending a separate review.

### Recommended Helper: Money Uncap

GTA VI caps how much cash your BuckMe account can hold, especially early in the story. If a big options win or stock payout pushes you past that cap, Hoodwink holds the overflow safely until room opens up, so you won't lose money.

Still, Hoodwink works much better when large trades can settle straight into BuckMe without hitting a ceiling. For the best experience, pair it with **[Money Uncap](https://github.com/bubb4rd/gta-vi-mods/tree/main/mods/money-uncap)** from my **[gta-vi-mods](https://github.com/bubb4rd/gta-vi-mods)** repo:

- Raises protagonist BuckMe Bank, Wallet, and Stash limits (up to **$1B** across four unlocked bank tiers) so full payouts land in your account right away.
- Leaves the vanilla **$2M Offshore Invest** story goal untouched, and turns on `Protect Saved Balances` by default so large balances aren't clamped on save load.
- Completely optional and opt-in (`Remove Money Cap` starts off until you toggle it on in `vise-menu.asi` or `money_uncap.json`).

---

## Controls

Works with **DualSense, DualShock, Xbox controllers**, and **Keyboard & Mouse**. Opening Hoodwink locks gameplay movement and camera look so you do not accidentally spin the camera or throw a punch while trading.

| Action | Controller | Keyboard / Mouse |
| --- | --- | --- |
| **Open from Smartphone** | Open phone -> tap **Hoodwink** icon | Open phone -> click **Hoodwink** icon |
| **Quick Toggle Phone View** | `LB + RB + D-Pad Up` *(L1 + R1 + Up)* | `F6` |
| **Toggle Full-Screen Desk** | `Y` / `Triangle` *(while open)* | `F7` |
| **Navigate / Scroll** | `D-Pad` or `Left Stick` | `Arrow Keys` / Mouse / Scroll Wheel |
| **Select / Confirm Trade** | `A` / `Cross` | `Enter` / Left Click |
| **Back / Close** | `B` / `Circle` | `Esc` / `Backspace` |
| **Switch Tabs** | `LB` / `RB` *(L1 / R1)* | `Q` / `E` or `Tab` |
| **Quick Action** *(Preview / Cycle Expiry)* | `X` / `Square` | `Space` |
| **Phone share buy type** *(Market / Limit -5%)* | `LT` / `RT` or `L2` / `R2` | `Page Up` / `Page Down` or click the order type |
| **Test Lab** *(when debug hotkeys enabled)* | N/A | `F8` |

On the phone, **Limit -5%** sets the maximum price per share when you confirm. The order waits until the price including slippage and FIB spread is at or below that limit. Cash stays available until the order fills. If you spend it first, the order can be canceled for insufficient funds.

---

## In-Game Settings

Most options can be toggled straight from the in-app Settings menu without editing files:

- **In-Hand 3D Phone Glass:** Switch between rendering directly onto your held 3D phone screen or using the centered overlay.
- **Live Activity HUD:** Show or hide the compact top-right news and open-position card while roaming Leonida.
- **Phone Alert Toasts & Sound Cues:** Toggle native GTA VI phone popups and audio chimes for trade fills and breaking news.
- **FIB Texts, Calls & Wanted Escalation:** Choose whether high FIB Heat sends compliance texts/calls or escalates to SWAT and wanted stars at 92%+ heat.
- **VISE Social Mirroring:** Mirror breaking market headlines into VISE's shared social feed.
- **Replay Tutorial & Live Config Reload:** Re-run onboarding anytime, or hot-reload `config/hoodwink.json` without restarting the game.

---

## For Developers

<details>
<summary><strong>Build from Source (Windows x64 MSVC + Ninja)</strong></summary>

Use an x64 Visual Studio Developer PowerShell with MSVC, CMake 3.24+, Ninja and Windows PowerShell. Run from the repository root with a fresh build directory. No game installation is needed for these checks.

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=cl
cmake --build build
ctest --test-dir build --output-on-failure
cmake --install build --prefix build/stage
```

The install step stages only the plugin, four configuration files, the phone script and the VISE notice. Use an empty staging directory each time. CMake leaves old files in place. Inspect any local changes to the named files before sharing. Never archive the whole build directory, which can contain diagnostics.

The [market catalog](config/market_catalog.json), [world events](config/world_catalysts.json) and [settings](config/hoodwink.json) ship with the plugin. The README previews are illustrative. Source builds omit game captures, brand artwork, event images and the phone icon, so some graphics will be missing. Windows UI tests generate geometric PNG fixtures in the build directory.

</details>

<details>
<summary><strong>Engine Architecture & Connecting a Custom UI</strong></summary>

Hoodwink separates simulation from rendering through a thread-safe **Engine / UI Bridge** (`hoodwink_core` has no GTA or Windows runtime dependencies):

- **Options Pricing (`options_math.hpp` / `portfolio_engine.hpp`):** Black-Scholes-Merton pricing with exact Greeks (`Delta`, `Gamma`, `Theta`, `Vega`), asymmetric OTM volatility skew, bid/ask spreads, whale liquidity slippage, Long Calls/Puts, and Phase-2 Covered Calls and Cash-Secured Puts with share/cash collateral escrow.
- **Two-Way Market Sim (`market_engine.hpp`):** Multi-factor stochastic engine with Markov macro regimes, volatility clustering, panic overshoot, 2-hop rival and supply-chain spillover, and gradual operational health recovery.
- **Three Ways to Bind a Separate UI:**
  1. **Zero-copy in-process C++ API** (best for 120fps DX12 `vise_draw_api_v1` UIs): Resolve `hoodwink_get_engine()` from `hoodwink.asi` (or link `hoodwink_core`), call `engine->snapshot()`, `engine->option_chain(...)`, and `engine->enqueue_command(...)`.
  2. **VISE ABI 1.3 Event Bus** (works from a separate `.asi` or `.luau` script): Emit `hoodwink:cmd` (`buy_option`, `sell_covered_call`, `sell_cash_secured_put`, etc.), `hoodwink:req_snapshot`, `hoodwink:req_chain`, and listen to `hoodwink:snapshot`, `hoodwink:chain`, and `hoodwink:trade_result`.
  3. **Atomic JSON Snapshot File:** Enable `settlement.export_ui_snapshot_json` in `config/hoodwink.json` to write `data/hoodwink_snapshot.json` atomically.

VISE limits individual events to 32 KiB. Check `snapshot_detail` on `hoodwink:snapshot` before replacing cached data. An absent field means the full JSON payload fit. The `compact` form keeps all quotes with fewer fields and shorter histories. The `portfolio` form keeps positions and orders while omitting quotes and histories. The `summary` form reports balances, P&L, heat and position and order counts. Treat omitted data as unknown. The C++ snapshot and JSON file remain independent of the event size limit.

</details>

---

## Licensing

This unofficial project is unaffiliated with Rockstar Games, Take-Two Interactive or the VISE team.

Hoodwink's original code is available under the [MIT License](LICENSE). The bundled VISE SDK retains its [own MIT license](third_party/vise/LICENSE).

The Hoodwink license grants no rights to game assets, third-party artwork or trademarks, or the preview images and mockups in [docs/images](docs/images/).
