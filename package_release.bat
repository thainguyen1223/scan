@echo off
REM ABT Scanner Release Packaging Script
REM Creates a distributable package with all dependencies

setlocal enabledelayedexpansion

echo ============================================
echo ABT Scanner Release Packaging
echo ============================================

REM Configuration - EDIT THESE PATHS TO MATCH YOUR SYSTEM
set QT6_PATH=C:\Qt\6.10.2\msvc2022_64
set OPENCV_PATH=C:\Users\Admin\Downloads\opencv\build
set VCPKG_PATH=C:\Users\Admin\Downloads\vcpkg

set BUILD_DIR=build_release
set PACKAGE_DIR=ABTScanner_Release
set VERSION=2.0.0

REM Check if build exists
if not exist "%BUILD_DIR%\wsi_gui\Release\ABTScanner.exe" (
    echo ============================================
    echo ERROR: Release build not found!
    echo ============================================
    echo.
    echo Please run build_release.bat first:
    echo   .\build_release.bat
    echo.
    pause
    exit /b 1
)

REM Clean and create package directory
echo.
echo [1/6] Creating package directory...
if exist %PACKAGE_DIR% rmdir /s /q %PACKAGE_DIR%
mkdir %PACKAGE_DIR%
mkdir %PACKAGE_DIR%\bin
mkdir %PACKAGE_DIR%\web
mkdir %PACKAGE_DIR%\samples

echo [2/6] Copying executables and toupcam DLL...
copy "%BUILD_DIR%\wsi_gui\Release\ABTScanner.exe" "%PACKAGE_DIR%\bin\" >nul
if exist "%BUILD_DIR%\wsi_server\Release\wsi_server.exe" (
    copy "%BUILD_DIR%\wsi_server\Release\wsi_server.exe" "%PACKAGE_DIR%\bin\" >nul
)
copy "libs\toupcam\lib\toupcam.dll" "%PACKAGE_DIR%\bin\" >nul 2>&1

echo [3/6] Copying OpenCV DLLs...
copy "%OPENCV_PATH%\x64\vc16\bin\opencv_world*.dll" "%PACKAGE_DIR%\bin\" >nul 2>&1
copy "%OPENCV_PATH%\x64\vc16\bin\opencv_videoio_ffmpeg*.dll" "%PACKAGE_DIR%\bin\" >nul 2>&1
if not exist "%PACKAGE_DIR%\bin\opencv_world*.dll" (
    echo    WARNING: OpenCV DLLs not found at expected path!
)

echo [4/6] Copying vcpkg DLLs (tiff, lzma, zlib, etc.)...
if exist "%VCPKG_PATH%\installed\x64-windows\bin" (
    REM Copy specific vcpkg DLLs (NOT Qt6* to avoid version conflicts)
    copy "%VCPKG_PATH%\installed\x64-windows\bin\tiff.dll" "%PACKAGE_DIR%\bin\" >nul 2>&1
    copy "%VCPKG_PATH%\installed\x64-windows\bin\jpeg62.dll" "%PACKAGE_DIR%\bin\" >nul 2>&1
    copy "%VCPKG_PATH%\installed\x64-windows\bin\zlib1.dll" "%PACKAGE_DIR%\bin\" >nul 2>&1
    copy "%VCPKG_PATH%\installed\x64-windows\bin\liblzma.dll" "%PACKAGE_DIR%\bin\" >nul 2>&1
    copy "%VCPKG_PATH%\installed\x64-windows\bin\libpng16.dll" "%PACKAGE_DIR%\bin\" >nul 2>&1
    copy "%VCPKG_PATH%\installed\x64-windows\bin\libsharpyuv.dll" "%PACKAGE_DIR%\bin\" >nul 2>&1
    copy "%VCPKG_PATH%\installed\x64-windows\bin\libwebp.dll" "%PACKAGE_DIR%\bin\" >nul 2>&1
    copy "%VCPKG_PATH%\installed\x64-windows\bin\libwebpdecoder.dll" "%PACKAGE_DIR%\bin\" >nul 2>&1
    copy "%VCPKG_PATH%\installed\x64-windows\bin\libwebpdemux.dll" "%PACKAGE_DIR%\bin\" >nul 2>&1
    copy "%VCPKG_PATH%\installed\x64-windows\bin\libwebpmux.dll" "%PACKAGE_DIR%\bin\" >nul 2>&1
    copy "%VCPKG_PATH%\installed\x64-windows\bin\icuuc*.dll" "%PACKAGE_DIR%\bin\" >nul 2>&1
    copy "%VCPKG_PATH%\installed\x64-windows\bin\icuin*.dll" "%PACKAGE_DIR%\bin\" >nul 2>&1
    copy "%VCPKG_PATH%\installed\x64-windows\bin\icudt*.dll" "%PACKAGE_DIR%\bin\" >nul 2>&1
    copy "%VCPKG_PATH%\installed\x64-windows\bin\bz2.dll" "%PACKAGE_DIR%\bin\" >nul 2>&1
    copy "%VCPKG_PATH%\installed\x64-windows\bin\brotli*.dll" "%PACKAGE_DIR%\bin\" >nul 2>&1
    copy "%VCPKG_PATH%\installed\x64-windows\bin\deflate.dll" "%PACKAGE_DIR%\bin\" >nul 2>&1
    copy "%VCPKG_PATH%\installed\x64-windows\bin\Lerc.dll" "%PACKAGE_DIR%\bin\" >nul 2>&1
    copy "%VCPKG_PATH%\installed\x64-windows\bin\zstd.dll" "%PACKAGE_DIR%\bin\" >nul 2>&1
    echo    Copied vcpkg DLLs.
) else (
    echo    WARNING: vcpkg bin folder not found!
)

echo [5/6] Running Qt deployment tool (windeployqt)...
REM Run windeployqt to copy Qt6 DLLs (correct version 6.10.1)
if exist "%QT6_PATH%\bin\windeployqt.exe" (
    "%QT6_PATH%\bin\windeployqt.exe" "%PACKAGE_DIR%\bin\ABTScanner.exe" --release --no-translations
    echo    Qt DLLs deployed successfully (Qt 6.10.1).
) else (
    echo    ERROR: windeployqt not found! Qt DLLs will be missing.
    echo    Please check Qt6_PATH: %QT6_PATH%
)

echo [6/6] Copying web files...
if exist "wsi_server\web" (
    xcopy /s /q "wsi_server\web\*" "%PACKAGE_DIR%\web\" >nul 2>&1
)

REM Create launcher scripts
echo Creating launcher scripts...

(
echo @echo off
echo cd /d "%%~dp0bin"
echo start ABTScanner.exe
) > "%PACKAGE_DIR%\ABTScanner.bat"

(
echo @echo off
echo cd /d "%%~dp0bin"
echo echo ============================================
echo echo ABT Scanner - Image Viewer Server
echo echo ============================================
echo echo.
echo if "%%1"=="" ^(
echo     echo Please drag and drop a TIFF image file onto this script,
echo     echo or provide the image path as argument.
echo     echo.
echo     set /p "IMAGE_PATH=Enter image path: "
echo ^) else ^(
echo     set "IMAGE_PATH=%%~1"
echo ^)
echo echo.
echo echo Starting server for: %%IMAGE_PATH%%
echo echo.
echo echo Opening browser at http://localhost:8080
echo echo Press Ctrl+C to stop the server.
echo echo.
echo start http://localhost:8080
echo wsi_server.exe -p 8080 "%%IMAGE_PATH%%"
echo pause
) > "%PACKAGE_DIR%\StartServer.bat"

REM Create README
(
echo ABT Scanner - Manual WSI Scanner v%VERSION%
echo ==========================================
echo.
echo SYSTEM REQUIREMENTS:
echo - Windows 10/11 64-bit
echo - Visual C++ Redistributable 2015-2022 ^(REQUIRED^)
echo   Download: https://aka.ms/vs/17/release/vc_redist.x64.exe
echo.
echo QUICK START:
echo 1. Install VC++ Redistributable if not already installed
echo 2. Run ABTScanner.bat to start the desktop application
echo 3. Connect your USB microscope camera
echo 4. Click "Start Scanning" and slowly move the stage
echo 5. Use Save to export your stitched image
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
echo TROUBLESHOOTING:
echo - If app won't start: Install VC++ Redistributable
echo - If camera not detected: Check USB connection
echo - Missing DLL error: Re-download the package
echo.
echo Created by ABT Team
) > "%PACKAGE_DIR%\README.txt"

echo.
echo ============================================
echo Package created successfully!
echo ============================================
echo.
echo Package location: %PACKAGE_DIR%
echo.
echo Folder size:
for /f "tokens=3" %%a in ('dir "%PACKAGE_DIR%" /s ^| findstr "File(s)"') do echo    %%a bytes total
echo.
echo Contents:
dir /b %PACKAGE_DIR%
echo.
echo ============================================
echo NEXT STEPS:
echo ============================================
echo.
echo 1. TEST: Run %PACKAGE_DIR%\ABTScanner.bat to verify it works
echo.
echo 2. ZIP: Right-click %PACKAGE_DIR% folder -^> Send to -^> Compressed folder
echo    Or use: powershell Compress-Archive -Path %PACKAGE_DIR% -DestinationPath ABTScanner_v%VERSION%.zip
echo.
echo 3. SHARE: Send the ZIP file to others
echo.
echo 4. RECIPIENT REQUIREMENTS:
echo    - Windows 10/11 64-bit
echo    - VC++ Redistributable: https://aka.ms/vs/17/release/vc_redist.x64.exe
echo.
pause

endlocal
