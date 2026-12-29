#Requires -Version 5.1
# PLAN-016 / PLAN-026: build a single complete flash image for HYC.
#
# Run in an activated ESP-IDF shell, for example:
#   . 'D:\Espressif\Espressif\tools\Microsoft.v5.5.6.PowerShell_profile.ps1'
#   & 'f:\develop\workbench\esp32\S3\CarDashboard\HYC\tools\build_full_flash_bin.ps1'
#
# By default it ONLY packs the current build (no rebuild, no asset regeneration), so the image matches
# the firmware you just tested. Pass -Build to run idf.py build first, -RegenerateAssets to regenerate
# components/figos/assets/dials/dial_bank.bin first.
#
# The image list comes from build/flash_args (bootloader, partition table, otadata, app, srmodels, ...),
# so newly added flash partitions are picked up automatically.
#
# Flashing result:
#   esptool.py --chip esp32s3 --port COM3 write_flash 0x0 build\HYC_full.bin
#
# Warning: the merged image spans 0x0 .. end of the last image and fills gaps with 0xFF. Flashing it
# clears NVS/settings, pairing keys, otadata and both OTA slots. Use it for fresh boards or when losing
# settings/pairing is acceptable. To keep settings, flash the split images with `write_flash @flash_args`.

param(
    [switch]$Build,
    [switch]$RegenerateAssets,
    [string]$BuildDir = '',
    [string]$Output = ''
)

$ErrorActionPreference = 'Stop'

$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$HYC = Split-Path -Parent $ScriptDir
if (-not $BuildDir) { $BuildDir = Join-Path $HYC 'build' }
if (-not $Output) { $Output = Join-Path $BuildDir 'HYC_full.bin' }
$FlashArgs = Join-Path $BuildDir 'flash_args'
$Generator = Join-Path $HYC 'tools\gen_dial_assets.py'

function Assert-Command([string]$Name) {
    if (-not (Get-Command $Name -ErrorAction SilentlyContinue)) {
        throw "Command '$Name' was not found. Activate ESP-IDF first: . 'D:\Espressif\Espressif\tools\Microsoft.v5.5.6.PowerShell_profile.ps1'"
    }
}

function Resolve-Esptool {
    # In an activated shell the profile defines esptool.py as a function. When this script is launched
    # from build_firmware.ps1 it runs in a child powershell -NoProfile process, which has no such
    # function (only the inherited IDF_PATH/PATH), so fall back to running the script with python.
    if (Get-Command 'esptool.py' -ErrorAction SilentlyContinue) {
        return @{ Exe = 'esptool.py'; Prefix = @() }
    }
    if ($env:IDF_PATH) {
        $py = Join-Path $env:IDF_PATH 'components\esptool_py\esptool\esptool.py'
        if ((Test-Path -LiteralPath $py -PathType Leaf) -and (Get-Command 'python' -ErrorAction SilentlyContinue)) {
            return @{ Exe = 'python'; Prefix = @($py) }
        }
    }
    throw "Command 'esptool.py' was not found. Activate ESP-IDF first: . 'D:\Espressif\Espressif\tools\Microsoft.v5.5.6.PowerShell_profile.ps1'"
}

function Assert-File([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        throw "Required file is missing: $Path"
    }
    $item = Get-Item -LiteralPath $Path
    Write-Host ("  {0}  {1:N0} bytes" -f $item.Name, $item.Length)
}

function Invoke-Native([string]$Label, [string]$Exe, [string[]]$NativeArgs) {
    Write-Host ""
    Write-Host "== $Label =="
    & $Exe @NativeArgs
    if ($LASTEXITCODE -ne 0) {
        throw "$Label failed with exit code $LASTEXITCODE"
    }
}

$esptool = Resolve-Esptool

if ($RegenerateAssets) {
    Assert-Command 'python'
    Assert-File $Generator
    Invoke-Native -Label 'Generate dial resource bank' -Exe 'python' -NativeArgs @($Generator)
}
if ($Build) {
    Assert-Command 'idf.py'
    Push-Location $HYC
    try {
        Invoke-Native -Label 'Build firmware' -Exe 'idf.py' -NativeArgs @('build')
    } finally {
        Pop-Location
    }
}

Assert-File $FlashArgs

# Parse flash_args: leading --flash_* options and (offset, file) pairs.
$tokens = Get-Content -LiteralPath $FlashArgs | ForEach-Object { $_ -split '\s+' } | Where-Object { $_ }
$flashOpts = @()
$entries = @()
$pairsStarted = $false
for ($i = 0; $i -lt $tokens.Count; $i++) {
    if (-not $pairsStarted -and $tokens[$i] -like '--*') {
        $flashOpts += $tokens[$i]
        if ($i + 1 -lt $tokens.Count -and $tokens[$i + 1] -notlike '--*') {
            $flashOpts += $tokens[++$i]
        }
    } elseif ($tokens[$i] -match '^0x[0-9a-fA-F]+$' -and $i + 1 -lt $tokens.Count) {
        $pairsStarted = $true
        $entries += [pscustomobject]@{ Offset = $tokens[$i]; File = Join-Path $BuildDir $tokens[++$i] }
    }
}
if ($entries.Count -eq 0) { throw "No (offset, file) entries found in $FlashArgs" }

Write-Host ""
Write-Host "HYC root: $HYC"
Write-Host "Output:   $Output"
Write-Host ""
Write-Host "WARNING: flashing HYC_full.bin clears NVS/settings, pairing keys, otadata and both OTA slots."
Write-Host "         Use it for fresh boards or when losing settings/pairing is acceptable."

Write-Host ""
Write-Host "== Verify image inputs =="
foreach ($e in $entries) { Assert-File $e.File }

if (-not (Test-Path -LiteralPath (Split-Path -Parent $Output) -PathType Container)) {
    New-Item -ItemType Directory -Path (Split-Path -Parent $Output) -Force | Out-Null
}

$mergeArgs = @('--chip', 'esp32s3', 'merge_bin', '-o', $Output) + $flashOpts
foreach ($e in $entries) { $mergeArgs += @($e.Offset, $e.File) }
Invoke-Native -Label 'Merge full flash image' -Exe $esptool.Exe -NativeArgs ($esptool.Prefix + $mergeArgs)
Assert-File $Output

$hash = (Get-FileHash -LiteralPath $Output -Algorithm SHA256).Hash.ToLowerInvariant()
Write-Host ""
Write-Host "Full image ready:"
Write-Host "  $Output"
Write-Host "  SHA256: $hash"
Write-Host ""
Write-Host "Flash it with:"
Write-Host "  esptool.py --chip esp32s3 --port COM3 write_flash 0x0 `"$Output`""
Write-Host "Or flash the split images (keeps NVS/settings):"
Write-Host "  esptool.py --chip esp32s3 --port COM3 write_flash @flash_args"
