@echo off
REM ABT Scanner Release Build Script
REM Builds both GUI application and IIIF server

echo ============================================
echo ABT Scanner Release Build
echo ============================================

REM Check for Visual Studio compiler
where cl >nul 2>&1
if %errorlevel% equ 0 goto :vs_ready

echo Visual Studio compiler not found in PATH.
echo Attempting to find and initialize VS environment...

set "VCVARS="

REM Try VS 2022 Community
if exist "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" (
    set "VCVARS=C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
    echo Found VS 2022 Community
    goto :init_vs
)

REM Try VS 2022 Professional
if exist "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat" (
    set "VCVARS=C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat"
    echo Found VS 2022 Professional
    goto :init_vs
)

REM Try VS 2022 Enterprise
if exist "C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat" (
    set "VCVARS=C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat"
    echo Found VS 2022 Enterprise
    goto :init_vs
)

REM Try VS 2019 Community
if exist "C:\Program Files (x86)\Microsoft Visual Studio\2019\Community\VC\Auxiliary\Build\vcvars64.bat" (
    set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\2019\Community\VC\Auxiliary\Build\vcvars64.bat"
    echo Found VS 2019 Community
    goto :init_vs
)

echo Error: Could not find Visual Studio installation.
echo Please install Visual Studio 2019 or 2022 with C++ tools.
echo.
echo Or run this script from Developer Command Prompt for VS.
exit /b 1

:init_vs
call "%VCVARS%"
if %errorlevel% neq 0 (
    echo Error: Failed to initialize Visual Studio environment.
    exit /b 1
)
echo Visual Studio environment initialized successfully.

:vs_ready
setlocal enabledelayedexpansion

REM Set paths - adjust these for your system
REM Check if setup_env.bat has been run or variables are set
if not defined OPENCV_DIR (
    if exist "setup_env.bat" (
        echo Calling setup_env.bat...
        call setup_env.bat
    )
)

if not defined OPENCV_DIR (
    echo Error: OPENCV_DIR not set. Please run setup_env.bat first.
    exit /b 1
)

if not defined Qt6_DIR (
    echo Error: Qt6_DIR not set. Please run setup_env.bat first.
    exit /b 1
)

REM Check if OpenCV path exists
if not exist "%OPENCV_DIR%" (
    echo Warning: OpenCV not found at %OPENCV_DIR%
    echo Please set OPENCV_DIR environment variable or edit this script.
)

REM Create build directory
set BUILD_DIR=build_release
if exist %BUILD_DIR% rmdir /s /q %BUILD_DIR%
mkdir %BUILD_DIR%
cd %BUILD_DIR%

echo.
echo Configuring CMake...
cmake .. ^
    -G "Visual Studio 17 2022" ^
    -A x64 ^
    -DCMAKE_BUILD_TYPE=Release ^
    -DBUILD_GUI=ON ^
    -DBUILD_SERVER=ON ^
    -DBUILD_TESTS=OFF ^
    -DOpenCV_DIR="%OPENCV_DIR%" ^
    -DQt6_DIR="%Qt6_DIR%"

if %errorlevel% neq 0 (
    echo CMake configuration failed!
    exit /b 1
)

echo.
echo Building Release...
cmake --build . --config Release --parallel

if %errorlevel% neq 0 (
    echo Build failed!
    exit /b 1
)

echo.
echo ============================================
echo Build successful!
echo ============================================

cd ..

REM Copy required DLLs to Release folder
echo.
echo Copying required DLLs...
if exist "copy_dlls.bat" (
    call copy_dlls.bat
) else (
    echo Warning: copy_dlls.bat not found. You may need to copy Qt and OpenCV DLLs manually.
)

echo.
echo Output files:
echo   GUI:    %BUILD_DIR%\wsi_gui\Release\wsi_gui.exe
echo   Server: %BUILD_DIR%\wsi_server\Release\wsi_server.exe
echo.
echo To run the GUI application:
echo   %BUILD_DIR%\wsi_gui\Release\wsi_gui.exe
echo.
echo To run the Web Server:
echo   %BUILD_DIR%\wsi_server\Release\wsi_server.exe --port 8080 --image your_image.tiff
echo   Then open http://localhost:8080 in browser

endlocal
