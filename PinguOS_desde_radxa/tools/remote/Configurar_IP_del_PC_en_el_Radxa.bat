@echo off
rem ===========================================================================
rem  PinguOS Portable - dice al Radxa a que PC conectarse.
rem  Se usa cuando cambia la IP de Tailscale del PC (o el primer dia).
rem  Necesita que el PC pueda entrar por SSH al Radxa (usuario radxa).
rem ===========================================================================
setlocal
title PinguOS - configurar PC de destino

set /p PADRAX=IP del Radxa en tu red (ej. 192.168.1.149): 
if "%PADRAX%"=="" goto :fin

echo.
echo IP de Tailscale de este PC:
where tailscale >nul 2>nul && tailscale ip -4
echo.
set /p TSIP=IP de Tailscale de este PC (ej. 100.111.228.88): 
if "%TSIP%"=="" goto :fin

echo.
echo Configurando el Radxa (%PADRAX%) para conectar a %TSIP%:7111 ...
ssh -o StrictHostKeyChecking=no radxa@%PADRAX% "echo host=%TSIP% > ~/rc.conf && echo port=7111 >> ~/rc.conf && echo radxa | sudo -S install -D -m 644 ~/rc.conf /etc/pinguos/remote.conf && echo radxa | sudo -S systemctl restart pinguos && cat /etc/pinguos/remote.conf"

echo.
echo Listo: abre el icono "Escritorio remoto" en el Radxa.
pause
exit /b 0

:fin
echo Cancelado.
pause

