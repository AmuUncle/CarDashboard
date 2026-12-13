@echo off
REM Flash app + bootloader + partition table + srmodels.bin (model partition).
REM Usage: flash.cmd [COM_PORT]   (default COM9)
REM IMPORTANT: always use `flash`, never `app-flash` — changing the model config
REM requires the model partition to be rewritten, which app-flash does not do.
setlocal
call "%~dp0..\idf-env.cmd"
cd /d "%~dp0"
set "PORT=%~1"
if "%PORT%"=="" set "PORT=COM9"
echo [flash] port = %PORT%
idf.py -p %PORT% flash
set RC=%ERRORLEVEL%
endlocal & exit /b %RC%
