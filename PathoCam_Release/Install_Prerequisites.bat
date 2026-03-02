@echo off
title PathoCam - Setup
echo ============================================
echo   PathoCam - First Time Setup
echo ============================================
echo.
echo This will install the Visual C++ Runtime required by PathoCam.
echo (You only need to do this once)
echo.
pause

if exist "%~dp0redist\vc_redist.x64.exe" (
    echo Installing Visual C++ Redistributable...
    "%~dp0redist\vc_redist.x64.exe" /install /quiet /norestart
    echo.
    echo Installation complete!
    echo You can now run PathoCam.bat to start the application.
) else (
    echo ERROR: vc_redist.x64.exe not found in redist folder!
    echo Please download from: https://aka.ms/vs/17/release/vc_redist.x64.exe
)

echo.
pause
