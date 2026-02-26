@echo off
cd /d "%~dp0bin"
start "" wsi_server.exe
echo IIIF server started. Open http://localhost:8080 in your browser.
pause
