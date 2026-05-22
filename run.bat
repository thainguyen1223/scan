@echo off
setlocal

echo ========================================
echo ABT Scanner - Manual WSI Scanner
echo ========================================
echo.

set EXE_PATH=build_tmp\wsi_gui\Release\ABTScanner.exe
set QT_PATH=C:\Newfolder\congty\6.10.3\msvc2022_64
set TOUPCAM_LIB=libs\toupcam\lib
set VCRT_PATH=C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Redist\MSVC\14.44.35112\x64\Microsoft.VC143.CRT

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

:: Add Qt to PATH
set PATH=%QT_PATH%\bin;%PATH%

:: Deploy Qt DLLs if not present
if not exist "build_tmp\wsi_gui\Release\Qt6Core.dll" (
    echo Deploying Qt DLLs...
    "%QT_PATH%\bin\windeployqt.exe" "%EXE_PATH%"
)

:: Copy ToupCam DLL if not present
if not exist "build_tmp\wsi_gui\Release\toupcam.dll" (
    echo Copying ToupCam DLL...
    copy "%TOUPCAM_LIB%\toupcam.dll" "build_tmp\wsi_gui\Release\" >nul 2>&1
)

:: Copy VC runtime DLLs if not present
if not exist "build_tmp\wsi_gui\Release\vcruntime140.dll" (
    echo Copying VC runtime DLLs...
    copy "%VCRT_PATH%\vcruntime140.dll" "build_tmp\wsi_gui\Release\" >nul 2>&1
    copy "%VCRT_PATH%\vcruntime140_1.dll" "build_tmp\wsi_gui\Release\" >nul 2>&1
    copy "%VCRT_PATH%\msvcp140.dll" "build_tmp\wsi_gui\Release\" >nul 2>&1
    copy "%VCRT_PATH%\msvcp140_1.dll" "build_tmp\wsi_gui\Release\" >nul 2>&1
    copy "%VCRT_PATH%\msvcp140_2.dll" "build_tmp\wsi_gui\Release\" >nul 2>&1
)

:: Run the application
echo.
echo Starting ABT Scanner...
echo.
cd build_tmp\wsi_gui\Release
start "" ABTScanner.exe

exit /b 0
