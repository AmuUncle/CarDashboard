#Requires -Version 5.1
# PLAN-016: build the complete flash image for HYC + MotoNav dials.
#
# Run this in an activated ESP-IDF shell, for example:
#   . 'D:\Espressif\Espressif\tools\Microsoft.v5.5.6.PowerShell_profile.ps1'
#   & 'f:\develop\workbench\esp32\S3\CarDashboard\HYC\tools\build_full_flash_bin.ps1'
#
# Run it in the same session as the profile: idf.py is registered there as a session alias.
#
# The script:
#   1. regenerates components/figos/assets/dials/dial_bank.bin from MotoNav sources
#   2. runs idf.py build
#   3. merges bootloader, partition table, ota data, app and dial_bank.bin into build/HYC_full.bin
#
# Flashing result:
#   esptool.py --chip esp32s3 --port COM3 write_flash 0x0 build\HYC_full.bin
#
# Warning: the merged image spans 0x0 .. end of assets_1 and fills gaps with 0xFF. Flashing it clears NVS/settings,
# otadata, both OTA slots and assets_0. Use it for fresh boards or when losing settings/pairing is acceptable.

$ErrorActionPreference = 'Stop'

$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$HYC = Split-Path -Parent $ScriptDir
$BuildDir = Join-Path $HYC 'build'
$Output = Join-Path $BuildDir 'HYC_full.bin'

$Generator = Join-Path $HYC 'tools\gen_dial_assets.py'
$Bank = Join-Path $HYC 'components\figos\assets\dials\dial_bank.bin'
$Bootloader = Join-Path $BuildDir 'bootloader\bootloader.bin'
$PartitionTable = Join-Path $BuildDir 'partition_table\partition-table.bin'
$OtaData = Join-Path $BuildDir 'ota_data_initial.bin'
$App = Join-Path $BuildDir 'HYC.bin'

# assets_1 starts at 0x1020000 in HYC/partitions.csv. assets_0 is 0xC20000 and must NOT be used for the dial bank.
$Assets1Offset = '0x1020000'

function Assert-Command([string]$Name) {
    if (-not (Get-Command $Name -ErrorAction SilentlyContinue)) {
        throw "Command '$Name' was not found. Activate ESP-IDF first: . 'D:\Espressif\Espressif\tools\Microsoft.v5.5.6.PowerShell_profile.ps1'"
    }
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

Assert-Command 'python'
Assert-Command 'idf.py'
Assert-Command 'esptool.py'
Assert-File $Generator

Write-Host ""
Write-Host "HYC root: $HYC"
Write-Host "Output:   $Output"
Write-Host ""
Write-Host "WARNING: flashing HYC_full.bin clears NVS/settings, otadata, OTA slots and assets_0."
Write-Host "         Use it for fresh boards or when losing pairing/settings is acceptable."

# 1. Resources: MotoNav RGB565/index/RLE sources -> RGB888 dial bank.
Invoke-Native -Label 'Generate dial resource bank' -Exe 'python' -NativeArgs @($Generator)
Assert-File $Bank

# 2. Firmware: compile the current PLAN-016 code.
Push-Location $HYC
try {
    Invoke-Native -Label 'Build firmware' -Exe 'idf.py' -NativeArgs @('build')
} finally {
    Pop-Location
}

# 3. Verify all pieces of the merged image.
Write-Host ""
Write-Host "== Verify image inputs =="
Assert-File $Bootloader
Assert-File $PartitionTable
Assert-File $OtaData
Assert-File $App
Assert-File $Bank

if (-not (Test-Path -LiteralPath $BuildDir -PathType Container)) {
    New-Item -ItemType Directory -Path $BuildDir -Force | Out-Null
}

# 4. Merge into one image. 0xFF fills every gap, which is why NVS/settings are cleared on flash.
$mergeArgs = @(
    '--chip', 'esp32s3',
    'merge_bin',
    '-o', $Output,
    '0x0', $Bootloader,
    '0x8000', $PartitionTable,
    '0xf000', $OtaData,
    '0x10000', $App,
    $Assets1Offset, $Bank
)
Invoke-Native -Label 'Merge full flash image' -Exe 'esptool.py' -NativeArgs $mergeArgs
Assert-File $Output

Write-Host ""
Write-Host "Full image ready:"
Write-Host "  $Output"
Write-Host ""
Write-Host "Flash it with:"
Write-Host "  esptool.py --chip esp32s3 --port COM3 write_flash 0x0 `"$Output`""
