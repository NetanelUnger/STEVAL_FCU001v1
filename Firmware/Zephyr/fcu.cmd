@echo off
setlocal
if defined FCU_ZEPHYR_ENV (
    call "%FCU_ZEPHYR_ENV%"
    if errorlevel 1 exit /b 1
) else if not defined ZEPHYR_BASE (
    if exist "D:\NY_ZAPH\env.cmd" call "D:\NY_ZAPH\env.cmd"
)
cd /d "%~dp0"
python -B fcu.py %*
exit /b %errorlevel%
