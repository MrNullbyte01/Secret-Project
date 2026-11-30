@echo off
setlocal
cd /d "%~dp0"
echo [NULL VI] Installing Python requirements...
py -m pip install --upgrade pip
if errorlevel 1 goto error
py -m pip install -r requirements.txt
if errorlevel 1 goto error
echo.
echo Installation complete. Run RUN.bat next.
pause
exit /b 0
:error
echo.
echo Installation failed. Make sure Python 3.10+ and Python Launcher are installed.
pause
exit /b 1
