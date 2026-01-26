@echo off
REM PathoCam Release Packaging Script
REM Creates a distributable package with all dependencies

setlocal enabledelayedexpansion

echo ============================================
echo PathoCam Release Packaging
echo ============================================

set BUILD_DIR=build_release
set PACKAGE_DIR=PathoCam_Release
set VERSION=1.0.0

REM Check if build exists
if not exist "%BUILD_DIR%\wsi_gui\Release\wsi_gui.exe" (
    echo Error: Release build not found. Run build_release.bat first.
    exit /b 1
)

REM Clean and create package directory
if exist %PACKAGE_DIR% rmdir /s /q %PACKAGE_DIR%
mkdir %PACKAGE_DIR%
mkdir %PACKAGE_DIR%\bin
mkdir %PACKAGE_DIR%\web
mkdir %PACKAGE_DIR%\samples

echo.
echo Copying executables...
copy "%BUILD_DIR%\wsi_gui\Release\wsi_gui.exe" "%PACKAGE_DIR%\bin\" >nul
copy "%BUILD_DIR%\wsi_server\Release\wsi_server.exe" "%PACKAGE_DIR%\bin\" >nul

echo Copying web files...
xcopy /s /q "wsi_server\web\*" "%PACKAGE_DIR%\web\" >nul

echo Copying OpenCV DLLs...
if exist "%OPENCV_DIR%\x64\vc16\bin" (
    copy "%OPENCV_DIR%\x64\vc16\bin\opencv_world*.dll" "%PACKAGE_DIR%\bin\" >nul 2>&1
)

echo Copying Qt DLLs...
REM Qt deployment tool
if exist "%Qt6_DIR%\..\..\..\bin\windeployqt6.exe" (
    "%Qt6_DIR%\..\..\..\bin\windeployqt6.exe" "%PACKAGE_DIR%\bin\wsi_gui.exe" --release --no-translations >nul 2>&1
)

echo Copying TIFF DLLs...
if exist "%BUILD_DIR%\wsi_server\Release\tiff.dll" (
    copy "%BUILD_DIR%\wsi_server\Release\*.dll" "%PACKAGE_DIR%\bin\" >nul 2>&1
)

REM Create launcher scripts
echo Creating launcher scripts...

(
echo @echo off
echo cd /d "%%~dp0bin"
echo start wsi_gui.exe
) > "%PACKAGE_DIR%\PathoCam.bat"

(
echo @echo off
echo cd /d "%%~dp0bin"
echo echo Starting PathoCam Web Server...
echo echo.
echo echo Usage: wsi_server.exe --port PORT --image IMAGE_PATH
echo echo.
echo echo Once started, open http://localhost:PORT in your browser
echo echo.
echo wsi_server.exe %%*
echo pause
) > "%PACKAGE_DIR%\StartServer.bat"

REM Create README
(
echo PathoCam - Manual WSI Scanner v%VERSION%
echo ==========================================
echo.
echo QUICK START:
echo 1. Run PathoCam.bat to start the desktop application
echo 2. Connect your USB microscope camera
echo 3. Click "Start Scanning" and slowly move the stage
echo 4. Use Save to export your stitched image
echo.
echo WEB VIEWER:
echo 1. Export your scan as TIFF format
echo 2. Run: StartServer.bat --port 8080 --image your_scan.tiff
echo 3. Open http://localhost:8080 in browser
echo.
echo CAMERA SETTINGS:
echo - Blur Threshold: Higher = require sharper images
echo - Min Movement: Minimum pixels to move before capture
echo - Max Movement: Reject frames if moving too fast
echo - Min Matches: Feature matches required for stitching
echo.
echo TIPS FOR BEST QUALITY:
echo - Use flat-field calibration for even brightness
echo - Move stage slowly and steadily
echo - Ensure good focus before starting
echo - Use adequate lighting
echo.
echo Created by PathoCam Team
) > "%PACKAGE_DIR%\README.txt"

echo.
echo ============================================
echo Package created successfully!
echo ============================================
echo.
echo Package location: %PACKAGE_DIR%
echo.
echo Contents:
dir /b %PACKAGE_DIR%
echo.
echo To distribute:
echo   Zip the %PACKAGE_DIR% folder

endlocal
