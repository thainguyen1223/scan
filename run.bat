@echo off
setlocal

echo ========================================
echo PathoCam - Manual WSI Scanner
echo ========================================
echo.

set EXE_PATH=build_tmp\wsi_gui\Release\wsi_gui.exe
set QT_PATH=F:\Data\Qt\6.10.1\msvc2022_64
set OPENCV_PATH=C:\Users\Admin\Downloads\opencv\build\x64\vc16\bin

:: Check if executable exists
if not exist "%EXE_PATH%" (
    echo Executable not found. Building project first...
    echo.
    call build.bat
    if %errorlevel% neq 0 (
        echo Build failed!
        pause
        exit /b 1
    )
)

:: Add Qt and OpenCV to PATH
set PATH=%QT_PATH%\bin;%OPENCV_PATH%;%PATH%

:: Copy required DLLs if not present
if not exist "build_tmp\wsi_gui\Release\Qt6Core.dll" (
    echo Deploying Qt DLLs...
    "%QT_PATH%\bin\windeployqt.exe" "%EXE_PATH%"
)

if not exist "build_tmp\wsi_gui\Release\opencv_world4120.dll" (
    echo Copying OpenCV DLL...
    copy "%OPENCV_PATH%\opencv_world4120.dll" "build_tmp\wsi_gui\Release\" >nul 2>&1
)

if not exist "build_tmp\wsi_gui\Release\Qt6Multimedia.dll" (
    echo Copying Qt Multimedia DLLs...
    copy "%QT_PATH%\bin\Qt6Multimedia.dll" "build_tmp\wsi_gui\Release\" >nul 2>&1
    copy "%QT_PATH%\bin\Qt6MultimediaWidgets.dll" "build_tmp\wsi_gui\Release\" >nul 2>&1
    copy "%QT_PATH%\bin\Qt6OpenGL.dll" "build_tmp\wsi_gui\Release\" >nul 2>&1
    copy "%QT_PATH%\bin\Qt6OpenGLWidgets.dll" "build_tmp\wsi_gui\Release\" >nul 2>&1
)

:: Run the application
echo.
echo Starting PathoCam...
echo.
cd build_tmp\wsi_gui\Release
start "" wsi_gui.exe

exit /b 0
