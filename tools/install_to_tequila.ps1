param(
    [Parameter(Mandatory)][string]$TequilaRoot,
    [Parameter(Mandatory)][string]$PackageRoot,
    [string]$ZipOut = "",
    [switch]$PreserveConfig
)

$ErrorActionPreference = "Stop"

if ([string]::IsNullOrWhiteSpace($ZipOut)) {
    $repoRoot = Split-Path -Parent $PSScriptRoot
    $version = "0.1.1"
    $cmakeFile = Join-Path $repoRoot "CMakeLists.txt"
    if (Test-Path $cmakeFile) {
        $match = Select-String -Path $cmakeFile -Pattern 'project\(Hoodwink\s+VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)' | Select-Object -First 1
        if ($match) {
            $version = $match.Matches[0].Groups[1].Value
        }
    }
    $ZipOut = Join-Path $repoRoot "packages\hoodwink-$version-win64.zip"
}

$asiSrc = Join-Path $PackageRoot "plugins\hoodwink.asi"
$cfgSrc = Join-Path $PackageRoot "config"
$logosSrc = Join-Path $PackageRoot "assets\logos"
$brandsSrc = Join-Path $PackageRoot "assets\brands"
$eventsSrc = Join-Path $PackageRoot "assets\events"
$scriptsSrc = Join-Path $PackageRoot "scripts"
$brandBuckets = @("apps", "tickers", "wordmarks", "world")
$runtimeConfigs = @("hoodwink.json", "market_catalog.json", "world_catalysts.json", "event_thumbnails.json")

# Private artwork workflow only. Validate before touching either installation.
if (-not (Test-Path (Join-Path $PackageRoot "vise.mod.json") -PathType Leaf)) {
    throw "Expected a private package with vise.mod.json. For source builds use the README."
}
if (-not (Test-Path $asiSrc)) { throw "Missing built plugin: $asiSrc" }
if (-not (Test-Path $cfgSrc)) { throw "Missing config dir: $cfgSrc" }
if (-not (Test-Path $logosSrc)) { throw "Missing logos dir: $logosSrc" }
if (-not (Test-Path $scriptsSrc)) { throw "Missing scripts dir: $scriptsSrc" }

function Copy-RuntimeConfigs([string]$dstCfgDir, [bool]$preserveUserCfg) {
    $count = 0
    foreach ($cfgName in $runtimeConfigs) {
        $srcFile = Join-Path $cfgSrc $cfgName
        $dstFile = Join-Path $dstCfgDir $cfgName
        if (-not (Test-Path $srcFile)) { continue }
        if ($preserveUserCfg -and $cfgName -eq "hoodwink.json" -and (Test-Path $dstFile)) {
            Write-Host "[KEEP] Preserved existing $dstFile (use hoodwink.user.json for persistent overrides)"
            $count++
            continue
        }
        Copy-Item -Force $srcFile $dstFile
        $count++
    }
    # Remove unused legacy brand_assets.json if present from older installs
    $legacyBrandCfg = Join-Path $dstCfgDir "brand_assets.json"
    if (Test-Path $legacyBrandCfg) {
        Remove-Item -Force $legacyBrandCfg -ErrorAction SilentlyContinue
    }
    return $count
}

function Copy-CuratedBrands([string]$dstAssetsRoot) {
    $count = 0
    if (-not (Test-Path $brandsSrc)) {
        return $count
    }
    foreach ($bucket in $brandBuckets) {
        $srcDir = Join-Path $brandsSrc $bucket
        if (Test-Path $srcDir) {
            $dstDir = Join-Path $dstAssetsRoot "brands\$bucket"
            New-Item -ItemType Directory -Force -Path $dstDir | Out-Null
            $pngs = @(Get-ChildItem -Path $srcDir -Filter "*.png" -File -ErrorAction SilentlyContinue)
            if ($pngs.Count -gt 0) {
                Copy-Item -Force -Path (Join-Path $srcDir "*.png") -Destination $dstDir
                $count += $pngs.Count
            }
        }
    }
    return $count
}

function Copy-EventThumbnails([string]$dstAssetsRoot) {
    $count = 0
    if (-not (Test-Path $eventsSrc)) {
        return $count
    }
    $dstDir = Join-Path $dstAssetsRoot "events"
    New-Item -ItemType Directory -Force -Path $dstDir | Out-Null
    $imgs = @(Get-ChildItem -Path $eventsSrc -File -ErrorAction SilentlyContinue | Where-Object { $_.Extension -in @(".jpg", ".jpeg", ".png") })
    foreach ($img in $imgs) {
        Copy-Item -Force -Path $img.FullName -Destination (Join-Path $dstDir $img.Name)
        $count++
    }
    return $count
}

function Install-Target([string]$rootDir) {
    $pluginsDir = Join-Path $rootDir "plugins"
    if (-not (Test-Path $pluginsDir)) {
        Write-Host "[SKIP] Not found: $pluginsDir"
        return
    }
    $pkgSub = Join-Path $pluginsDir "hoodwink"
    $cfgDst = Join-Path $pkgSub "config"
    $assetsDst = Join-Path $pkgSub "assets"
    $logosDst = Join-Path $assetsDst "logos"
    $dataDst = Join-Path $pkgSub "data"

    New-Item -ItemType Directory -Force -Path $cfgDst, $logosDst, $dataDst | Out-Null
    Copy-Item -Force $asiSrc (Join-Path $pluginsDir "hoodwink.asi")
    $nCfg = Copy-RuntimeConfigs $cfgDst $PreserveConfig.IsPresent
    Copy-Item -Force (Join-Path $logosSrc "*.png") $logosDst
    $nBrands = Copy-CuratedBrands $assetsDst
    $nEvents = Copy-EventThumbnails $assetsDst

    # Install native GTA VI smartphone app & PAD controller companion script
    $scriptsDst = Join-Path $rootDir "scripts"
    $phoneAssetsDst = Join-Path $scriptsDst "hoodwink"
    New-Item -ItemType Directory -Force -Path $scriptsDst, $phoneAssetsDst | Out-Null
    Copy-Item -Force (Join-Path $scriptsSrc "hoodwink_phone.luau") (Join-Path $scriptsDst "hoodwink_phone.luau")
    if (Test-Path (Join-Path $scriptsSrc "hoodwink\hoodwink_app_icon.png")) {
        Copy-Item -Force (Join-Path $scriptsSrc "hoodwink\hoodwink_app_icon.png") (Join-Path $phoneAssetsDst "hoodwink_app_icon.png")
    }

    $hSrc = (Get-FileHash $asiSrc).Hash
    $hDst = (Get-FileHash (Join-Path $pluginsDir "hoodwink.asi")).Hash
    $nLogos = (Get-ChildItem $logosDst -Filter "*.png").Count
    $hasScript = Test-Path (Join-Path $scriptsDst "hoodwink_phone.luau")
    Write-Host "[OK] Installed to $rootDir (asi_match=$($hSrc -eq $hDst), configs=$nCfg, logos=$nLogos, brands=$nBrands, events=$nEvents, phone_script=$hasScript)"
}

# 1) Install into Tequila Classic and Native
Install-Target $TequilaRoot
Install-Target (Join-Path $TequilaRoot "native")

# 2) Build a clean standalone VISE mod zip (plugins + scripts + vise.mod.json)
$stageZip = Join-Path $env:TEMP "hoodwink_zip_stage"
if (Test-Path $stageZip) { Remove-Item -Recurse -Force $stageZip }
$zipAssetsDst = Join-Path $stageZip "plugins\hoodwink\assets"
New-Item -ItemType Directory -Force -Path `
    (Join-Path $stageZip "plugins\hoodwink\config"), `
    (Join-Path $zipAssetsDst "logos"), `
    (Join-Path $stageZip "scripts\hoodwink") | Out-Null
Copy-Item -Force (Join-Path $PackageRoot "vise.mod.json") (Join-Path $stageZip "vise.mod.json")
Copy-Item -Force $asiSrc (Join-Path $stageZip "plugins\hoodwink.asi")
[void](Copy-RuntimeConfigs (Join-Path $stageZip "plugins\hoodwink\config") $false)
Copy-Item -Force (Join-Path $logosSrc "*.png") (Join-Path $zipAssetsDst "logos")
$nZipBrands = Copy-CuratedBrands $zipAssetsDst
$nZipEvents = Copy-EventThumbnails $zipAssetsDst
Copy-Item -Force (Join-Path $scriptsSrc "hoodwink_phone.luau") (Join-Path $stageZip "scripts\hoodwink_phone.luau")
if (Test-Path (Join-Path $scriptsSrc "hoodwink\hoodwink_app_icon.png")) {
    Copy-Item -Force (Join-Path $scriptsSrc "hoodwink\hoodwink_app_icon.png") (Join-Path $stageZip "scripts\hoodwink\hoodwink_app_icon.png")
}
if (Test-Path $ZipOut) { Remove-Item -Force $ZipOut }
Compress-Archive -Path (Join-Path $stageZip "*") -DestinationPath $ZipOut -CompressionLevel Optimal
Remove-Item -Recurse -Force $stageZip

$zipKb = [math]::Round((Get-Item $ZipOut).Length / 1KB, 1)
Write-Host "[OK] Built distributable zip: $ZipOut ($zipKb KB, brands=$nZipBrands)"
