@echo off
:: Use vendor folder (bundled DLLs) - no system installation needed
set SCRIPT_DIR=%~dp0
set GUI_TARGET=%SCRIPT_DIR%build_release\wsi_gui\Release
set SERVER_TARGET=%SCRIPT_DIR%build_release\wsi_server\Release

:: Vendor paths (bundled with project)
set VENDOR_QT=%SCRIPT_DIR%vendor\qt6
set VENDOR_OPENCV=%SCRIPT_DIR%vendor\opencv\bin
set VENDOR_VCPKG=%SCRIPT_DIR%vendor\vcpkg\bin
set TOUPCAM_LIB=%SCRIPT_DIR%libs\toupcam\lib

:: Check if vendor folder exists
if not exist "%VENDOR_QT%\bin\Qt6Core.dll" (
    echo ERROR: vendor folder not found or incomplete!
    echo Please run bundle_vendor.bat first to create vendor folder.
    exit /b 1
)

echo ========================================
echo Copying DLLs for GUI (from vendor folder)
echo ========================================
copy "%VENDOR_QT%\bin\Qt6Core.dll" "%GUI_TARGET%\"
copy "%VENDOR_QT%\bin\Qt6Gui.dll" "%GUI_TARGET%\"
copy "%VENDOR_QT%\bin\Qt6Widgets.dll" "%GUI_TARGET%\"
copy "%VENDOR_QT%\bin\Qt6Multimedia.dll" "%GUI_TARGET%\"
copy "%VENDOR_QT%\bin\Qt6MultimediaWidgets.dll" "%GUI_TARGET%\"
copy "%VENDOR_QT%\bin\Qt6OpenGL.dll" "%GUI_TARGET%\"
copy "%VENDOR_QT%\bin\Qt6OpenGLWidgets.dll" "%GUI_TARGET%\"
copy "%VENDOR_QT%\bin\Qt6Network.dll" "%GUI_TARGET%\"
copy "%VENDOR_QT%\bin\Qt6SerialPort.dll" "%GUI_TARGET%\" >nul 2>&1
copy "%VENDOR_QT%\bin\Qt6Concurrent.dll" "%GUI_TARGET%\"

echo Copying Qt6 plugins for GUI...
if not exist "%GUI_TARGET%\platforms" mkdir "%GUI_TARGET%\platforms"
copy "%VENDOR_QT%\plugins\platforms\qwindows.dll" "%GUI_TARGET%\platforms\"

if not exist "%GUI_TARGET%\styles" mkdir "%GUI_TARGET%\styles"
copy "%VENDOR_QT%\plugins\styles\qwindowsvistastyle.dll" "%GUI_TARGET%\styles\" >nul 2>&1

if not exist "%GUI_TARGET%\multimedia" mkdir "%GUI_TARGET%\multimedia"
copy "%VENDOR_QT%\plugins\multimedia\*.dll" "%GUI_TARGET%\multimedia\" 2>nul

if not exist "%GUI_TARGET%\imageformats" mkdir "%GUI_TARGET%\imageformats"
copy "%VENDOR_QT%\plugins\imageformats\*.dll" "%GUI_TARGET%\imageformats\" 2>nul

echo Copying OpenCV DLL for GUI...
copy "%VENDOR_OPENCV%\opencv_world4120.dll" "%GUI_TARGET%\"

echo Copying vcpkg DLLs for GUI...
copy "%VENDOR_VCPKG%\*.dll" "%GUI_TARGET%\"

echo Copying ToupCam SDK DLL for GUI...
copy "%TOUPCAM_LIB%\toupcam.dll" "%GUI_TARGET%\"

echo.
echo ========================================
echo Copying DLLs for Server
echo ========================================
copy "%VENDOR_OPENCV%\opencv_world4120.dll" "%SERVER_TARGET%\"
copy "%VENDOR_VCPKG%\*.dll" "%SERVER_TARGET%\"

echo.
echo ========================================
echo Done!
echo ========================================
echo.
echo GUI DLLs:
dir "%GUI_TARGET%\*.dll" 2>nul
echo.
echo Server DLLs:
dir "%SERVER_TARGET%\*.dll" 2>nul
