# Hoodwink

Pure C++20 VISE `.asi` market, options, and GTA VI insider-trading engine.

Designed around a clean, thread-safe **Engine ↔ UI Bridge** so any UI (custom DX12 phone/expanded overlay, ImGui panel, or Luau companion) can render the market without touching simulation internals.

## Core Engine Highlights
- **28 Curated GTA VI Tickers (`config/market_catalog.json`):** Every ticker maps to recognizable in-world businesses, rivals, and downstream supply chains (`$RON`, `$LTD`, `$GLO`, `$FLC`, `$MZB`, `$BKM`, `$GP`, `$BOX`, `$BLG`, `$BSH`, `$CLK`, `$TKB`, `$TFS`, `$SUB`, `$KRP`, `$GRP`, `$BVS`, `$ESP`, `$FLY`, `$RME`, `$SCO`, `$YHT`, `$VAP`, `$PEG`, `$COI`, `$LFI`, `$WZL`, `$VIC`).
- **Lean Real Options (`options_math.hpp` / `portfolio_engine.hpp`):**
  - Black-Scholes-Merton pricing with exact Greeks (`Delta`, `Gamma`, `Theta`, `Vega`), asymmetric OTM volatility skew, bid/ask spreads, and soft whale liquidity slippage.
  - **Phase-1 Long Calls & Long Puts** (capped loss = premium, Sell-to-Close anytime, auto ITM cash settlement at expiry) AND **Phase-2 Covered Calls & Cash-Secured Puts** (Sell-to-Open to harvest elevated IV on crashes/rebounds, share & cash escrow collateral locking, Buy-to-Close anytime, and physical share assignment on ITM expiry for full Wheel loops).
- **Two-Way "Crash & Ride Back Up" Dynamics (`market_engine.hpp`):**
  - Multi-factor stochastic sim with Markov macro regimes, GARCH-like volatility clustering, and panic overshoot on negative catalysts.
  - Realistic news propagation delay → front-loaded crash + IV spike → **Hop-1 Rival spillover** → **Hop-2 Supply-chain ripple** → **gradual operational health healing & rebound** so players can profit from Puts on the crash, then sell Cash-Secured Puts / buy dip shares & Calls / write Covered Calls to ride the recovery back up.
- **GTA VI 1.0.2.1 World-Event, Phone HUD & Insider Engine (`world_events.hpp` / `insider_engine.hpp` / `game_bridge.hpp`):**
  - **Verified 1.0.2.1 Leonida World Data (`config/world_catalysts.json`):** 100 real Leonida POI coordinates (Fleeca, Lombank, BuckMe, RON/LTD/Globe Oil, VCIA, Burger Shot, Pollo Diablo, Taco Bomb, 24/7, Suburban, Y Hotel, Pegassi Residences, Coil EV hubs, shipping docks & warehouses), 12 fleet groups (~140 verified 1.0.2.1 vehicle models hashed via exact 64-bit MurmurHash3 `model_hash64`), 27 zone affinities, and 10 Leonida bounding-box regions.
  - Detects explosions, active fires, robberies (cash wallet spikes + wanted/law incidents near mapped banks/stores, suppressed during story missions/cutscenes), corporate vehicle wrecks & NPC-to-player hijackings via `VISE::_POOL_SNAPSHOT`, sustained high-star chases, and thunderstorms.
  - Emits non-save-mutating native GTA VI 1.0.2.1 **Phone HUD notifications** (`VISE::_PHONE_NOTIFY` + `VISE::_PHONE_PLAY_SOUND`, with `VISE::_SHOW_HINT` fallback) and mirrors breaking/FIB/flow posts to VISE's shared `vise::social` feed.
  - Tracks pre-crime positioning (`$RON` Puts, rival `$LTD` Calls/CSPs, or Covered Calls opened prior to sabotage), emits `@ViceOptionsFlow` and `@FIBMarketWatch` X Finance Feed posts, and manages decaying **FIB Heat (0–100)** with configurable Light Realism effects.
- **BuckMe Settlement & Atomic Persistence (`game_bridge.hpp` / `persistence.hpp`):**
  - Settles whole dollars through verified VISE BuckMe natives (`VISE::_GET_BANK_BALANCE`, `VISE::_BANK_DEBIT`, `VISE::_BANK_CREDIT`, `VISE::_BANK_ROOM`, `VISE::_ADD_CASH`) while tracking sub-dollar carry cents and deferred credits.
  - Hot-reloads `config/*.json` live without restarting GTA VI.

## Connecting Your Separate UI

You can bind a separate UI in **three ways**:

1. **Zero-copy in-process C++ API (Best for 120fps DX12 `vise_draw_api_v1` UI):**
   - Resolve `hoodwink_get_engine()` from `hoodwink.asi` (or link `hoodwink_core` directly).
   - Read immutable snapshots safely from the render thread: `auto snap = engine->snapshot();`
   - Query live option chains on demand: `auto chain = engine->option_chain("RON", OptionKind::Put, 24.0);`
   - Enqueue actions thread-safely from UI/input threads: `engine->enqueue_command(CmdBuyOption{...});`
2. **VISE ABI 1.3 Event Bus (works from a separate `.asi` or `.luau` script):**
   - Emit `hoodwink:cmd` with JSON (e.g. `{"op":"buy_option","symbol":"RON","kind":"PUT","strike":46,"expiry_hours":24,"contracts":3}`, `{"op":"sell_covered_call","symbol":"RON","strike":52,"expiry_hours":24,"contracts":1}`, or `{"op":"sell_cash_secured_put","symbol":"RON","strike":42,"expiry_hours":24,"contracts":1}`).
   - Emit `hoodwink:req_snapshot` / `hoodwink:req_chain` (`{"symbol":"RON","kind":"PUT","expiry_hours":24}`).
   - Subscribe to `hoodwink:snapshot`, `hoodwink:chain`, and `hoodwink:trade_result`.
3. **Optional JSON Snapshot File:** Enable `settlement.export_ui_snapshot_json` in `config/hoodwink.json` to write `data/hoodwink_snapshot.json` atomically.

## Source checkout

Hoodwink builds independently of the separate `gta-vi-mods` collection. CMake can use the bundled VISE headers under `third_party/vise/`. Their MIT license applies to the SDK.

Artwork, game captures and the local brand manifest are excluded from Git. Some UI tests require local PNGs under `assets/logos/`, and the in-game UI uses additional images under `assets/brands/` and `assets/events/`. Use artwork you have permission to use.

CMake copies local assets, scripts and configuration into the package, including ignored files. Review package contents separately before sharing any build.

## Build & Test (Windows x64 MSVC + Ninja)

Run from the repository root with CMake 3.24 or later.

```powershell
# From a VS x64 Developer prompt (or after invoking vcvars64.bat):
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

The built plugin and configs stage automatically to `packages/hoodwink/`.
