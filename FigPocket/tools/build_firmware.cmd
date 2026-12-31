@echo off
setlocal
title HYC firmware build
pushd "%~dp0"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0build_firmware.ps1" %*
set "RC=%ERRORLEVEL%"
popd
echo.
if "%RC%"=="0" (
    echo Build finished OK.
) else (
    echo Build FAILED with exit code %RC%.
)
echo.
pause
exit /b %RC%
