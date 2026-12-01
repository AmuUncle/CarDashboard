# MotoNav-1.75C-IDF — 一键编译（AI 自行编译用；老大只需烧录/真机验收）
# 用法：powershell -File scripts\build.ps1
param(
    [switch]$Fullclean,
    [switch]$Size
)
$ErrorActionPreference = "Stop"
. "$PSScriptRoot\idf-env.ps1"
$ProjectDir = Split-Path -Parent $PSScriptRoot
Set-Location $ProjectDir
# 工作区 Y: 是网络映射（\\172.16.192.31\...）。CMake/Ninja 的编译器自检会用
# cmd.exe /C "cd . && ..."，CMD 不支持 UNC 作为当前目录 → 必须把 build 目录放本地盘。
# 工程源码与 sdkconfig 仍在 Y: 工作区，只是中间产物落 D:。
$BuildDir = "D:\esp556_build\motonav_175c"
if ($Fullclean) { idf.py -C "$ProjectDir" -B "$BuildDir" fullclean }
idf.py -C "$ProjectDir" -B "$BuildDir" set-target esp32s3
idf.py -C "$ProjectDir" -B "$BuildDir" build
if ($Size) { idf.py -C "$ProjectDir" -B "$BuildDir" size }
