@echo off
title PathoCam IIIF Viewer Server
cd /d "%~dp0bin"

echo ============================================
echo   PathoCam - IIIF Image Viewer Server
echo ============================================
echo.

REM Check if image path was provided (drag-and-drop or argument)
if "%~1"=="" (
    REM No argument - check for files in samples folder
    set "SCAN_DIR=%~dp0samples"
    if exist "%~dp0samples\*.svs" (
        echo Found images in samples folder. Starting server...
        echo.
        echo Server: http://localhost:8080
        echo Press Ctrl+C to stop.
        echo.
        start http://localhost:8080
        wsi_server.exe -d "%~dp0samples" -w "%~dp0web"
    ) else if exist "%~dp0samples\*.tiff" (
        echo Found images in samples folder. Starting server...
        echo.
        echo Server: http://localhost:8080
        echo Press Ctrl+C to stop.
        echo.
        start http://localhost:8080
        wsi_server.exe -d "%~dp0samples" -w "%~dp0web"
    ) else if exist "%~dp0samples\*.tif" (
        echo Found images in samples folder. Starting server...
        echo.
        echo Server: http://localhost:8080
        echo Press Ctrl+C to stop.
        echo.
        start http://localhost:8080
        wsi_server.exe -d "%~dp0samples" -w "%~dp0web"
    ) else (
        echo No images found!
        echo.
        echo How to use:
        echo   1. Place .svs or .tiff files in the "samples" folder, then run this script
        echo   2. Or drag-and-drop images/folder onto this script
        echo   3. Or run from command line: StartServer.bat "C:\path\to\images"
        echo.
        set /p "IMAGE_PATH=Enter image/folder path: "
        if defined IMAGE_PATH (
            echo.
            echo Starting server...
            echo Server: http://localhost:8080
            echo Press Ctrl+C to stop.
            echo.
            start http://localhost:8080
            wsi_server.exe -d "%IMAGE_PATH%" -w "%~dp0web"
        )
    )
) else (
    REM Argument provided - check if it's a directory or file
    if exist "%~1\" (
        echo Starting server for folder: %~1
        echo.
        echo Server: http://localhost:8080
        echo Press Ctrl+C to stop.
        echo.
        start http://localhost:8080
        wsi_server.exe -d "%~1" -w "%~dp0web"
    ) else (
        echo Starting server for: %~nx1
        echo.
        echo Server: http://localhost:8080
        echo Press Ctrl+C to stop.
        echo.
        start http://localhost:8080
        wsi_server.exe "%~1" -w "%~dp0web"
    )
)

echo.
echo Server stopped.
pause
