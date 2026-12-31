# Contributing to Hoodwink

Start with [compatibility and installation](README.md#compatibility). Search existing issues and keep each report or pull request focused on one problem in offline story mode.

## Reporting issues

- **[Bug report](.github/ISSUE_TEMPLATE/bug_report.md)**. Identify the affected area (market engine, BuckMe settlement, phone, F7 desk or Luau companion). Include the Hoodwink version or commit and flat install layout, Windows build, GTA VI build, VISE and runner versions, other plugins and relevant overrides where applicable. Give numbered steps from a known starting state, expected and actual results, frequency and any checks you tried. For a trade, give the ticker, quantity, quote and balances before and after settlement. For UI issues, include F6 or F7, input device and display mode.
- **[Feature request](.github/ISSUE_TEMPLATE/feature_request.md)**. Show a concrete scenario, what happens today, the desired outcome and how to test it. Describe alternatives and what should stay unchanged. Discuss broad changes before coding.

Remove tokens, account IDs, usernames and local paths. Share only short sanitized excerpts. Omit saves, dumps, binaries, game files and private artwork.

## Security

For vulnerabilities, use GitHub's private **Report a vulnerability** option if available. Otherwise ask for a private contact without disclosing details. Keep security reports out of public issues and PRs.

## Pull requests

Branch from current `main`. Link the issue if one exists and use the [PR checklist](.github/pull_request_template.md). Explain the behavior change, scope, risks and rollback steps. Separate unrelated formatting or dependency updates.

Keep simulation changes independent of the game runtime. Add deterministic cases under `tests/` and use the generated UI fixtures. Check config defaults against user overrides and flag changes to saved positions or BuckMe settlement. Keep private Tequila packages and preview artwork out of patches.

Run these offline checks from the repository root in a fresh x64 Visual Studio Developer PowerShell with MSVC C++20, CMake 3.24+ and Ninja. Use an empty build directory. No game installation is required.

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=cl
cmake --build build --parallel 4
ctest --test-dir build --output-on-failure --no-tests=error
```

Record commands, results and untested cases. For documentation changes, verify links and examples. Back up saves before any optional offline story checks.

Submit original code under the [MIT license](LICENSE). Preserve the [VISE notice](third_party/vise/LICENSE). Identify the source, license and redistribution rights for any third-party material. Leave out anything you lack permission to share.
