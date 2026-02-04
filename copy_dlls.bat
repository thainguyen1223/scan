@echo off
set GUI_TARGET=F:\Backup\DELL\ABT\PathoCam\build_release\wsi_gui\Release
set SERVER_TARGET=F:\Backup\DELL\ABT\PathoCam\build_release\wsi_server\Release
set QT_BIN=F:\Data\Qt\6.10.1\msvc2022_64\bin
set OPENCV_BIN=C:\Users\Admin\Downloads\opencv\build\x64\vc16\bin

echo ========================================
echo Copying DLLs for GUI
echo ========================================
copy "%QT_BIN%\Qt6Core.dll" "%GUI_TARGET%\"
copy "%QT_BIN%\Qt6Gui.dll" "%GUI_TARGET%\"
copy "%QT_BIN%\Qt6Widgets.dll" "%GUI_TARGET%\"
copy "%QT_BIN%\Qt6Multimedia.dll" "%GUI_TARGET%\"
copy "%QT_BIN%\Qt6MultimediaWidgets.dll" "%GUI_TARGET%\"
copy "%QT_BIN%\Qt6OpenGL.dll" "%GUI_TARGET%\"
copy "%QT_BIN%\Qt6OpenGLWidgets.dll" "%GUI_TARGET%\"
copy "%QT_BIN%\Qt6Network.dll" "%GUI_TARGET%\"
copy "%QT_BIN%\Qt6SerialPort.dll" "%GUI_TARGET%\"
copy "%QT_BIN%\Qt6Concurrent.dll" "%GUI_TARGET%\"

echo Copying Qt6 plugins for GUI...
if not exist "%GUI_TARGET%\platforms" mkdir "%GUI_TARGET%\platforms"
copy "%QT_BIN%\..\plugins\platforms\qwindows.dll" "%GUI_TARGET%\platforms\"

if not exist "%GUI_TARGET%\styles" mkdir "%GUI_TARGET%\styles"
copy "%QT_BIN%\..\plugins\styles\qwindowsvistastyle.dll" "%GUI_TARGET%\styles\" 2>nul

if not exist "%GUI_TARGET%\multimedia" mkdir "%GUI_TARGET%\multimedia"
copy "%QT_BIN%\..\plugins\multimedia\*.dll" "%GUI_TARGET%\multimedia\" 2>nul

if not exist "%GUI_TARGET%\imageformats" mkdir "%GUI_TARGET%\imageformats"
copy "%QT_BIN%\..\plugins\imageformats\*.dll" "%GUI_TARGET%\imageformats\" 2>nul

echo Copying OpenCV DLL for GUI...
copy "%OPENCV_BIN%\opencv_world4120.dll" "%GUI_TARGET%\"

if not exist "%GUI_TARGET%\opencv_world4120.dll" (
    copy "C:\Users\Admin\Downloads\opencv\build\bin\opencv_world4120.dll" "%GUI_TARGET%\"
)

echo Copying ToupCam SDK DLL for GUI...
set TOUPCAM_LIB=F:\Backup\DELL\ABT\PathoCam\libs\toupcam\lib
copy "%TOUPCAM_LIB%\toupcam.dll" "%GUI_TARGET%\"

echo.
echo ========================================
echo Copying DLLs for Server
echo ========================================
copy "%OPENCV_BIN%\opencv_world4120.dll" "%SERVER_TARGET%\"

if not exist "%SERVER_TARGET%\opencv_world4120.dll" (
    copy "C:\Users\Admin\Downloads\opencv\build\bin\opencv_world4120.dll" "%SERVER_TARGET%\"
)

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
