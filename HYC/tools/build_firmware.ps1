#Requires -Version 5.1
# One-click full firmware build for HYC.
#
# Usage (from any directory):
#   powershell -ExecutionPolicy Bypass -File HYC\tools\build_firmware.ps1
#
# Steps:
#   1. Activate the fixed ESP-IDF PowerShell environment below.
#   2. idf.py fullclean (skipped with -Incremental) then idf.py build.
#   3. Pack build\HYC_full.bin via tools\build_full_flash_bin.ps1 (skipped with -NoFullImage).
#
# Exit code is 0 only when every step succeeded.

param(
    [switch]$Incremental,   # skip fullclean (faster, for small edits)
    [switch]$NoFullImage    # stop after idf.py build (no merged HYC_full.bin)
)

$ErrorActionPreference = 'Stop'

# Fixed ESP-IDF environment (do not change to a lookup: the toolchain lives here).
$IdfProfile = 'D:\Espressif\Espressif\tools\Microsoft.v5.5.6.PowerShell_profile.ps1'

$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$HYC = Split-Path -Parent $ScriptDir
$BuildDir = Join-Path $HYC 'build'
$LogDir = Join-Path $BuildDir 'logs'
if (-not (Test-Path -LiteralPath $LogDir -PathType Container)) {
    New-Item -ItemType Directory -Path $LogDir -Force | Out-Null
}
$LogFile = Join-Path $LogDir 'build_firmware.log'
$Started = Get-Date

function Write-Step([string]$Text) {
    Write-Host ""
    Write-Host "== $Text ==" -ForegroundColor Cyan
}

function Invoke-Step([string]$Label, [string]$Exe, [string[]]$NativeArgs, [string]$WorkDir) {
    Write-Host "   > $Exe $($NativeArgs -join ' ')"
    Push-Location -LiteralPath $WorkDir
    $prevEap = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'   # native stderr lines must not abort the pipeline in PowerShell 5.1
    try {
        # Tee everything into the log while still showing it on the console.
        & $Exe @NativeArgs 2>&1 | ForEach-Object {
            $line = $_.ToString()
            Write-Host $line
            Add-Content -LiteralPath $LogFile -Value $line -Encoding UTF8
        }
        $code = $LASTEXITCODE
    } finally {
        $ErrorActionPreference = $prevEap
        Pop-Location
    }
    if ($code -ne 0) {
        throw "$Label failed (exit code $code)"
    }
}

function Format-Size([long]$Bytes) {
    if ($Bytes -ge 1MB) { return ("{0:N2} MiB ({1:N0} bytes)" -f ($Bytes / 1MB), $Bytes) }
    if ($Bytes -ge 1KB) { return ("{0:N1} KiB ({1:N0} bytes)" -f ($Bytes / 1KB), $Bytes) }
    return ("{0:N0} bytes" -f $Bytes)
}

try {
    if (-not (Test-Path -LiteralPath $IdfProfile -PathType Leaf)) {
        throw "ESP-IDF profile not found: $IdfProfile"
    }

    Set-Content -LiteralPath $LogFile -Value ("HYC full build - " + $Started.ToString('yyyy-MM-dd HH:mm:ss')) -Encoding UTF8

    Write-Step "Activate ESP-IDF environment"
    Write-Host "   $IdfProfile"
    . $IdfProfile
    foreach ($cmd in @('idf.py', 'python', 'esptool.py')) {
        if (-not (Get-Command $cmd -ErrorAction SilentlyContinue)) {
            throw "'$cmd' is not available after activating $IdfProfile"
        }
    }
    Write-Host ("   IDF_PATH = {0}" -f $env:IDF_PATH)

    if (-not $Incremental) {
        Write-Step "Clean build directory"
        # idf.py fullclean refuses unless build\CMakeCache.txt exists (a partially cleaned directory has none),
        # so clear the build tree ourselves and keep only the logs folder.
        if (Test-Path -LiteralPath $BuildDir -PathType Container) {
            Get-ChildItem -LiteralPath $BuildDir -Force |
                Where-Object { $_.Name -ne 'logs' } |
                ForEach-Object {
                    Write-Host ("   removing {0}" -f $_.Name)
                    Remove-Item -LiteralPath $_.FullName -Recurse -Force
                }
        }
        if (-not (Test-Path -LiteralPath $LogDir -PathType Container)) {
            New-Item -ItemType Directory -Path $LogDir -Force | Out-Null
        }
    } else {
        Write-Host ""
        Write-Host "Skipping clean (-Incremental)."
    }

    Write-Step "Build firmware (idf.py build)"
    Invoke-Step -Label 'idf.py build' -Exe 'idf.py' -NativeArgs @('build') -WorkDir $HYC

    $AppBin = Join-Path $BuildDir 'HYC.bin'
    if (-not (Test-Path -LiteralPath $AppBin -PathType Leaf)) {
        throw "Build finished but app image is missing: $AppBin"
    }

    $FullBin = Join-Path $BuildDir 'HYC_full.bin'
    if (-not $NoFullImage) {
        Write-Step "Pack full flash image (HYC_full.bin)"
        $Packer = Join-Path $ScriptDir 'build_full_flash_bin.ps1'
        if (-not (Test-Path -LiteralPath $Packer -PathType Leaf)) {
            throw "Packer script is missing: $Packer"
        }
        # No -Build / -RegenerateAssets: the build above is the one packed.
        Invoke-Step -Label 'pack full image' -Exe 'powershell' -NativeArgs @(
            '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $Packer, '-BuildDir', $BuildDir, '-Output', $FullBin
        ) -WorkDir $HYC
    }

    $Elapsed = (Get-Date) - $Started
    Write-Host ""
    Write-Host "Build succeeded in $([int]$Elapsed.TotalMinutes)m $($Elapsed.Seconds)s." -ForegroundColor Green
    Write-Host ("  App image : {0}  {1}" -f $AppBin, (Format-Size (Get-Item -LiteralPath $AppBin).Length))
    if (-not $NoFullImage -and (Test-Path -LiteralPath $FullBin -PathType Leaf)) {
        Write-Host ("  Full image: {0}  {1}" -f $FullBin, (Format-Size (Get-Item -LiteralPath $FullBin).Length))
    }
    Write-Host "  Log       : $LogFile"
    Write-Host ""
    Write-Host "Flash app (keeps settings):"
    Write-Host "  idf.py -p COM3 flash"
    if (-not $NoFullImage) {
        Write-Host "Flash full image (erases NVS/settings):"
        Write-Host "  esptool.py --chip esp32s3 --port COM3 write_flash 0x0 `"$FullBin`""
    }
    exit 0
} catch {
    Write-Host ""
    Write-Host "Build FAILED: $($_.Exception.Message)" -ForegroundColor Red
    Write-Host "  Log: $LogFile"
    exit 1
}
