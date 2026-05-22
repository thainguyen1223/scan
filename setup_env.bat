@echo off
echo ========================================
echo ABT Scanner Environment Setup
echo ========================================
echo.

:: IMPORTANT: Edit these paths to match your installation
:: Qt6 installation path
@REM set QT6_PATH=C:\Qt\6.10.2\msvc2022_64

set QT6_PATH=C:\Newfolder\congty\6.10.3\msvc2022_64

:: OpenCV installation path
@REM set OPENCV_PATH=C:\Users\Admin\Downloads\opencv\build
set OPENCV_PATH=C:\Newfolder\congty\opencv\build
:: vcpkg installation path (for libtiff, OpenSSL)
@REM set VCPKG_PATH=C:\Users\Admin\Downloads\vcpkg
set VCPKG_PATH=C:\Newfolder\congty\vcpkg

:: ========================================
:: Set environment variables
:: ========================================

set Qt6_DIR=%QT6_PATH%\\\cmake\Qt6
set OpenCV_DIR=%OPENCV_PATH%

:: Add to PATH
set PATH=%QT6_PATH%\bin;%OPENCV_PATH%\x64\vc16\bin;%PATH%

:: vcpkg toolchain (if using vcpkg)
if exist "%VCPKG_PATH%\scripts\buildsystems\vcpkg.cmake" (
    set CMAKE_TOOLCHAIN_FILE=%VCPKG_PATH%\scripts\buildsystems\vcpkg.cmake
)

echo Environment configured:
echo   Qt6_DIR=%Qt6_DIR%
echo   OpenCV_DIR=%OpenCV_DIR%
echo.
echo You can now run build.bat
echo.

exit /b
