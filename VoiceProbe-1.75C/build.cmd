@echo off
REM Build VoiceProbe-1.75C with the local ESP-IDF v5.5.6 install.
setlocal
call "%~dp0..\idf-env.cmd"
cd /d "%~dp0"
idf.py build
set RC=%ERRORLEVEL%
endlocal & exit /b %RC%
