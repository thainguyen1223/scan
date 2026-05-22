@echo off
setlocal enabledelayedexpansion

echo ========================================
echo ABT Scanner Build Script
echo ========================================
echo.

:: Load environment from setup_env.bat
set QT6_PATH=C:\Newfolder\congty\6.10.3\msvc2022_64
set OPENCV_PATH=C:\Newfolder\congty\opencv\build
set VCPKG_PATH=C:\Newfolder\congty\vcpkg

set Qt6_DIR=%QT6_PATH%\lib\cmake\Qt6
set OpenCV_DIR=%OPENCV_PATH%

:: Check for CMake (try local install first, then PATH)
set CMAKE_EXE=cmake
if exist "C:\Newfolder\congty\Tools\CMake_64\bin\cmake.exe" (
    set CMAKE_EXE=C:\Newfolder\congty\Tools\CMake_64\bin\cmake.exe
) else (
    where cmake >nul 2>&1
    if %errorlevel% neq 0 (
        echo ERROR: CMake not found. Please install CMake and add to PATH.
        exit /b 1
    )
)

:: Check for Visual Studio
set GENERATOR="Visual Studio 17 2022"
if exist "C:\Program Files\Microsoft Visual Studio\2022" (
    set GENERATOR="Visual Studio 17 2022"
) else if exist "C:\Program Files (x86)\Microsoft Visual Studio\2019" (
    set GENERATOR="Visual Studio 16 2019"
) else (
    echo WARNING: Visual Studio not detected. Using default generator.
    set GENERATOR=
)

:: Delete old build if exists (to avoid cache issues)
if exist "build_tmp" (
    echo Cleaning old build directory...
    rmdir /s /q build_tmp
)
mkdir build_tmp
cd build_tmp

:: Configure with CMake
echo.
echo Configuring CMake...
echo   Qt6_DIR: %Qt6_DIR%
echo   OpenCV_DIR: %OpenCV_DIR%
echo.

"%CMAKE_EXE%" .. -G %GENERATOR% -A x64 ^
    -DCMAKE_BUILD_TYPE=Release ^
    -DCMAKE_PREFIX_PATH="%QT6_PATH%;%OPENCV_PATH%" ^
    -DQt6_DIR="%Qt6_DIR%" ^
    -DOpenCV_DIR="%OpenCV_DIR%" ^
    -DCMAKE_TOOLCHAIN_FILE="%VCPKG_PATH%\scripts\buildsystems\vcpkg.cmake" ^
    -DBUILD_GUI=ON ^
    -DBUILD_SERVER=ON ^
    -DBUILD_TESTS=OFF

if %errorlevel% neq 0 (
    echo.
    echo ERROR: CMake configuration failed!
    echo.
    echo Make sure you have installed:
    echo   - Qt6 at %QT6_PATH%
    echo   - OpenCV at %OPENCV_PATH%
    echo   - vcpkg with libtiff and OpenSSL
    echo.
    cd ..
    exit /b 1
)

:: Build
echo.
echo Building ABT Scanner...
echo.
"%CMAKE_EXE%" --build . --config Release --parallel

if %errorlevel% neq 0 (
    echo.
    echo ERROR: Build failed!
    cd ..
    exit /b 1
)

echo.
echo ========================================
echo Build completed successfully!
echo ========================================
echo.
echo Executables are in:
echo   build_tmp\wsi_gui\Release\wsi_gui.exe
echo   build_tmp\wsi_server\Release\wsi_server.exe
echo.

cd ..
