@echo off
rem ===========================================================================
rem  PinguOS Portable - inicia el host del escritorio remoto en este PC.
rem  Doble clic en este archivo y ya esta.
rem ===========================================================================
setlocal
title PinguOS - Escritorio remoto (host)
cd /d "%~dp0"

where python >nul 2>nul
if errorlevel 1 (
    echo [ERROR] No encuentro Python en el PATH.
    echo Instalalo desde https://www.python.org/downloads/
    echo y marca la casilla "Add python.exe to PATH" durante la instalacion.
    echo.
    pause
    exit /b 1
)

echo Comprobando dependencias (solo la primera vez tarda)...
python -c "import PIL" >nul 2>nul || python -m pip install --user pillow
python -c "import vgamepad" >nul 2>nul || python -m pip install --user vgamepad

echo.
echo IP de Tailscale de este PC (el Radxa se conecta a esta):
where tailscale >nul 2>nul && tailscale ip -4

echo.
echo Escuchando en 0.0.0.0:7111. Deja esta ventana abierta.
echo Pulsa Ctrl+C para parar.
echo.
python pinguos_remote_host.py --port 7111 --quality 55 --fps 15

echo.
echo El host se ha detenido.
pause
