@echo off
echo ========================================
echo Bundle Runtime DLLs to vendor folder
echo ========================================
echo.

:: Source paths - Edit these to match your installation
set QT_BIN=C:\Newfolder\congty\6.10.3\msvc2022_64\bin
set QT_PLUGINS=C:\Newfolder\congty\6.10.3\msvc2022_64\plugins
set OPENCV_BIN=C:\Newfolder\congty\opencv\build\x64\vc16\bin
set VCPKG_BIN=C:\Newfolder\congty\vcpkg\installed\x64-windows\bin

:: Vendor paths
set VENDOR_QT=%~dp0vendor\qt6
set VENDOR_OPENCV=%~dp0vendor\opencv\bin
set VENDOR_VCPKG=%~dp0vendor\vcpkg\bin

:: Create directories if not exist
if not exist "%VENDOR_QT%\bin" mkdir "%VENDOR_QT%\bin"
if not exist "%VENDOR_QT%\plugins\platforms" mkdir "%VENDOR_QT%\plugins\platforms"
if not exist "%VENDOR_QT%\plugins\styles" mkdir "%VENDOR_QT%\plugins\styles"
if not exist "%VENDOR_QT%\plugins\multimedia" mkdir "%VENDOR_QT%\plugins\multimedia"
if not exist "%VENDOR_QT%\plugins\imageformats" mkdir "%VENDOR_QT%\plugins\imageformats"
if not exist "%VENDOR_OPENCV%" mkdir "%VENDOR_OPENCV%"
if not exist "%VENDOR_VCPKG%" mkdir "%VENDOR_VCPKG%"

echo.
echo ----------------------------------------
echo Copying Qt6 Runtime DLLs...
echo ----------------------------------------
copy "%QT_BIN%\Qt6Core.dll" "%VENDOR_QT%\bin\"
copy "%QT_BIN%\Qt6Gui.dll" "%VENDOR_QT%\bin\"
copy "%QT_BIN%\Qt6Widgets.dll" "%VENDOR_QT%\bin\"
copy "%QT_BIN%\Qt6Multimedia.dll" "%VENDOR_QT%\bin\"
copy "%QT_BIN%\Qt6MultimediaWidgets.dll" "%VENDOR_QT%\bin\"
copy "%QT_BIN%\Qt6OpenGL.dll" "%VENDOR_QT%\bin\"
copy "%QT_BIN%\Qt6OpenGLWidgets.dll" "%VENDOR_QT%\bin\"
copy "%QT_BIN%\Qt6Network.dll" "%VENDOR_QT%\bin\"
copy "%QT_BIN%\Qt6SerialPort.dll" "%VENDOR_QT%\bin\" 2>nul
copy "%QT_BIN%\Qt6Concurrent.dll" "%VENDOR_QT%\bin\"

echo.
echo Copying Qt6 plugins...
copy "%QT_PLUGINS%\platforms\qwindows.dll" "%VENDOR_QT%\plugins\platforms\"
copy "%QT_PLUGINS%\styles\qwindowsvistastyle.dll" "%VENDOR_QT%\plugins\styles\" 2>nul
copy "%QT_PLUGINS%\multimedia\*.dll" "%VENDOR_QT%\plugins\multimedia\" 2>nul
copy "%QT_PLUGINS%\imageformats\qgif.dll" "%VENDOR_QT%\plugins\imageformats\"
copy "%QT_PLUGINS%\imageformats\qico.dll" "%VENDOR_QT%\plugins\imageformats\"
copy "%QT_PLUGINS%\imageformats\qjpeg.dll" "%VENDOR_QT%\plugins\imageformats\"
copy "%QT_PLUGINS%\imageformats\qsvg.dll" "%VENDOR_QT%\plugins\imageformats\" 2>nul

echo.
echo ----------------------------------------
echo Copying OpenCV Runtime DLL...
echo ----------------------------------------
copy "%OPENCV_BIN%\opencv_world4120.dll" "%VENDOR_OPENCV%\"

echo.
echo ----------------------------------------
echo Copying vcpkg Runtime DLLs...
echo ----------------------------------------
copy "%VCPKG_BIN%\tiff.dll" "%VENDOR_VCPKG%\"
copy "%VCPKG_BIN%\zlib1.dll" "%VENDOR_VCPKG%\"
copy "%VCPKG_BIN%\jpeg62.dll" "%VENDOR_VCPKG%\"
copy "%VCPKG_BIN%\liblzma.dll" "%VENDOR_VCPKG%\"
copy "%VCPKG_BIN%\libcurl.dll" "%VENDOR_VCPKG%\" 2>nul
copy "%VCPKG_BIN%\libssl-3-x64.dll" "%VENDOR_VCPKG%\" 2>nul
copy "%VCPKG_BIN%\libcrypto-3-x64.dll" "%VENDOR_VCPKG%\" 2>nul

echo.
echo ========================================
echo Bundle Complete!
echo ========================================
echo.
echo Vendor folder contents:
echo.
echo Qt6 DLLs:
dir /b "%VENDOR_QT%\bin\*.dll" 2>nul
echo.
echo OpenCV DLLs:
dir /b "%VENDOR_OPENCV%\*.dll" 2>nul
echo.
echo vcpkg DLLs:
dir /b "%VENDOR_VCPKG%\*.dll" 2>nul
echo.
echo ToupCam SDK (already bundled):
dir /b "%~dp0libs\toupcam\lib\*.dll" 2>nul
echo.
echo ----------------------------------------
echo Total size:
powershell -Command "'{0:N2} MB' -f ((Get-ChildItem -Path '%~dp0vendor' -Recurse | Measure-Object -Property Length -Sum).Sum / 1MB)"
echo ----------------------------------------