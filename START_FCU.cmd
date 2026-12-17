@echo off
setlocal
node "%~dp0FCU-Panel\server.cjs" --open
if errorlevel 1 pause
