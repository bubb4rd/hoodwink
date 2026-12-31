param([string]$Root, [string]$Catalog)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

# Contrasting opaque shapes exercise both WIC decoding and the rectangle mosaic.
function Write-TestPattern([string]$Name, [int]$Width, [int]$Height) {
    $path = Join-Path $Root "$Name.png"
    [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($path))
    $bitmap = [Drawing.Bitmap]::new($Width, $Height)
    try {
        $graphics = [Drawing.Graphics]::FromImage($bitmap)
        try {
            $graphics.Clear([Drawing.Color]::Teal)
            $graphics.FillEllipse([Drawing.Brushes]::White, 0, 0, $Width, $Height)
        } finally { $graphics.Dispose() }
        $bitmap.Save($path, [Drawing.Imaging.ImageFormat]::Png)
    } finally { $bitmap.Dispose() }
}

foreach ($ticker in (Get-Content -LiteralPath $Catalog -Raw -Encoding UTF8 | ConvertFrom-Json).tickers) {
    if ($ticker.symbol -cnotmatch '^[A-Z0-9]+$') { throw 'Unexpected fixture symbol' }
    Write-TestPattern "logos/$($ticker.symbol)" 96 96
}
Write-TestPattern 'logos/HOODWINK' 128 90
Write-TestPattern 'logos/HOODWINK_APP' 256 256
foreach ($symbol in 'FLC', 'RON', 'YHT', 'BKM') {
    Write-TestPattern "brands/wordmarks/${symbol}_wordmark" 320 80
}
Write-TestPattern 'brands/world/xero_gas' 320 80
foreach ($eventName in 'ron_depot_blast', 'fleeca_bank_heist', 'fib_office_raid') {
    Write-TestPattern "events/$eventName" 256 160
}
