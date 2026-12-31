# Hoodwink

Hoodwink adds a stock and options market to offline single-player GTA VI. A fuel depot explosion can hurt one company, lift a rival and change the cost of options. Follow the news on the phone, inspect the chart on the full-screen desk and manage the trade as the market recovers. Trading ahead of an incident can attract FIB attention.

This is an unofficial project, unaffiliated with Rockstar Games, Take-Two Interactive or the [VISE](https://github.com/letilav0/VISE) team. It targets game build `1.0.2.1` on Windows x64. Other builds and runners are unverified.

## What the source includes

- The [market catalog](config/market_catalog.json), [world events](config/world_catalysts.json) and [simulation settings](config/hoodwink.json).
- Shares, long calls and puts, covered calls and cash-secured puts. The portfolio tracks collateral, assignment and expiry.
- A C++20 VISE plugin with a phone overlay, expanded desk, bank settlement and local persistence. The [Luau companion](scripts/hoodwink_phone.luau) handles phone integration.
- Offline tests and VISE SDK headers. The VISE runtime is installed separately. No other mod repository is required.

Game captures, brand artwork, event images and the phone icon are excluded. Expect missing graphics in a source build. The Windows UI tests generate geometric PNGs in the build directory to exercise decoding, layout and rendering without those assets.

## Build and test

Use an x64 Visual Studio Developer PowerShell with MSVC, CMake 3.24+, Ninja and Windows PowerShell. Run from the repository root with a fresh build directory. No game installation is needed for these checks.

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=cl
cmake --build build
ctest --test-dir build --output-on-failure
cmake --install build --prefix build/stage
```

The install step stages only the plugin, four configuration files, the phone script and the VISE notice. Use an empty staging directory each time. CMake leaves old files in place. Inspect any local changes to the named files before sharing. Never archive the whole build directory, which can contain diagnostics.

## Install in a runner with flat plugin support

1. Close the game and back up your story save. Hoodwink can change in-game balances. For updates, also back up `plugins/hoodwink/data/` and `plugins/hoodwink/config/`.
2. Enable VISE with native plugin and Luau support. Copy the **contents** of `build/stage/` into the runner root, keeping the directory structure and VISE notice. Avoid loading a second copy through a package manager.
3. Verify `plugins/hoodwink.asi`, `plugins/hoodwink/config/hoodwink.json` and `scripts/hoodwink_phone.luau` under that root. Put local overrides in `plugins/hoodwink/config/hoodwink.user.json` so updates can replace the defaults.
4. In offline story mode, press **F6** for the phone or **F7** for the desk. If neither opens, check the runner log for plugin loading errors and confirm the paths above.

The staged files use the flat layout. The separate Tequila helper requires a privately assembled package with a manifest and artwork. It updates both Classic and Native installations and creates a ZIP that can include local images. Keep that ZIP private pending a separate review.

## Developer integration

1. **In-process C++ API:**
   - Resolve `hoodwink_get_engine()` from `hoodwink.asi` (or link `hoodwink_core` directly).
   - Read immutable snapshots safely from the render thread: `auto snap = engine->snapshot();`
   - Query live option chains on demand: `auto chain = engine->option_chain("RON", OptionKind::Put, 24.0);`
   - Enqueue actions thread-safely from UI/input threads: `engine->enqueue_command(CmdBuyOption{...});`
2. **VISE ABI 1.3 Event Bus (works from a separate `.asi` or `.luau` script):**
   - Emit `hoodwink:cmd` with JSON (e.g. `{"op":"buy_option","symbol":"RON","kind":"PUT","strike":46,"expiry_hours":24,"contracts":3}`, `{"op":"sell_covered_call","symbol":"RON","strike":52,"expiry_hours":24,"contracts":1}`, or `{"op":"sell_cash_secured_put","symbol":"RON","strike":42,"expiry_hours":24,"contracts":1}`).
   - Emit `hoodwink:req_snapshot` / `hoodwink:req_chain` (`{"symbol":"RON","kind":"PUT","expiry_hours":24}`).
   - Subscribe to `hoodwink:snapshot`, `hoodwink:chain`, and `hoodwink:trade_result`.
3. **Optional JSON Snapshot File:** Enable `settlement.export_ui_snapshot_json` in `config/hoodwink.json` to write `data/hoodwink_snapshot.json` atomically.

## Licensing

The [VISE MIT license](third_party/vise/LICENSE) covers the bundled SDK. No first-party license is specified for Hoodwink.
