@echo off
REM Open the serial monitor (USB-Serial-JTAG). Usage: monitor.cmd [COM_PORT]
setlocal
call "%~dp0..\idf-env.cmd"
cd /d "%~dp0"
set "PORT=%~1"
if "%PORT%"=="" set "PORT=COM9"
idf.py -p %PORT% monitor
set RC=%ERRORLEVEL%
endlocal & exit /b %RC%
