@echo off
setlocal
cd /d "%~dp0"
py null_vi_launcher.py
if errorlevel 1 (
  echo.
  echo Launcher exited with an error. Try running INSTALL.bat first.
  pause
)
