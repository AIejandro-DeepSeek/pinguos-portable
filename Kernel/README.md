# 🐧 PinguOS Portable — Kernel Base

Sistema operativo escrito en **C** que corre **sobre el kernel de Linux** para
el **Radxa ROCK 3C** (RK3566, Debian 11).

Este repositorio contiene el **kernel base** de PinguOS: el proceso que toma el
control de la placa al arrancar, oculta la terminal, prepara la pantalla DSI
para LVGL y gestiona los servicios del sistema.

---

## 🗂️ Estructura

```
pinguos/
├── Makefile                # compilación
├── config.h                # configuración global del kernel
├── include/pinguos.h       # API pública del kernel
├── src/
│   ├── main.c              # punto de entrada
│   ├── kernel/kernel.c     # núcleo: init, prioridades, tick, apagado
│   ├── core/
│   │   ├── memory.c        # gestión RAM (monitor de fugas y kill)
│   │   ├── cpu.c           # gestión CPU + control térmico (throttling)
│   │   ├── watchdog.c      # watchdog de apps (timeout 4s)
│   │   ├── logger.c        # log de errores con códigos de 4 bytes
│   │   ├── degrade.c       # 8 modos de degradación (persistidos en NVS)
│   │   ├── nvs.c           # NVS simulado (archivo con CRC)
│   │   └── notif.c         # cola de notificaciones para la UI (FIFO)
│   ├── display/
│   │   ├── display.c       # backends fbdev + DRM/KMS (buffer para LVGL)
│   │   └── dsi.c           # detección y estado de la pantalla DSI
│   └── drivers/
│       └── manager.c       # gestor de drivers/sensores (hot-plug)
├── sys/
│   ├── pinguos.service     # servicio systemd (arranque sin terminal)
│   └── off-console.sh      # configura "modo kiosko" (sin terminal)
├── overlay/
│   └── rock-3c-dsi-43-800x480.dts  # overlay DSI 4.3" 800x480 (validado)
└── tools/
    └── install.sh          # compila + instala todo
```

## ⚙️ Instalar

```bash
cd ~/pinguos
sudo tools/install.sh
sudo reboot
```

El script:
1. Compila el kernel (`build/pinguos-kernel`, ~48 KB)
2. Instala el binario en `/opt/pinguos/bin/`
3. Instala y habilita `pinguos.service`
4. Activa el **modo sin terminal**: quita `console=tty1`, desactiva los
   getty locales y oculta logo/cursor del arranque
5. Compila el **overlay de la pantalla DSI** y lo deja en `/boot/dtbo/`
   como `.disabled` (plantilla lista pero **inactiva** para no arriesgar
   el arranque)
6. Instala las reglas udev de hot-plug de sensores

> La consola serial `ttyFIQ0` se mantiene para depuración.

## 🖥️ Pantalla DSI 4.3" 800x480 (ACTIVA ✅)

Panel DSI 4.3" IPS 800x480 con **interfaz Raspberry Pi** (puente
**TC358762** + MCU de backlight por I2C). Se conecta al bus MIPI DSI
**`dsi1` (`dsi@fe070000`)** del ROCK 3C — **no** a `&dsi0`.

Los drivers ya vienen **compilados en el kernel** (`5.10.160-36-rk356x`):
`CONFIG_DRM_PANEL_RASPITS_TC358762=y`, `CONFIG_DRM_PANEL_RASPBERRYPI_TOUCHSCREEN=y`,
`CONFIG_ROCKPI_MCU=y`. El modo de vídeo 800x480 lo aporta el driver del panel,
así que **no** se declaran `display-timings`.

El overlay que se está aplicando en el arranque es el de fábrica
`/boot/dtbo/rock-3c-raspberrypi-7inch-touchscreen.dtbo`
(equivalente en fuentes: `overlay/rock-3c-dsi-43-800x480.dts`, validado con
`fdtoverlay` contra `rk3566-rock-3c.dtb` → RC=0).

Convención de Radxa: **solo los `*.dtbo` de `/boot/dtbo/` se aplican**; todo lo
que no uses se renombra a `*.disabled`. Activar / desactivar:

```bash
# activar
sudo mv /boot/dtbo/rock-3c-raspberrypi-7inch-touchscreen.dtbo.disabled \
        /boot/dtbo/rock-3c-raspberrypi-7inch-touchscreen.dtbo
sudo u-boot-update && sudo reboot

# desactivar (volver a HDMI)
sudo mv /boot/dtbo/rock-3c-raspberrypi-7inch-touchscreen.dtbo{,.disabled}
sudo u-boot-update && sudo reboot
```

⚠️ Activa **un solo** overlay de pantalla a la vez (todos usan `dsi1`/`video_phy1`)
y ten en cuenta que este overlay **deshabilita el HDMI** (comparten ruta de vídeo).
El `console=ttyFIQ0` serial queda intacto para depuración.

Comprobación tras reiniciar:

```bash
cat /sys/class/drm/card0-DSI-1/status   # -> connected
ls /sys/class/drm/ /sys/class/backlight/ /dev/fb0
cat /sys/bus/mipi-dsi/devices/*/name 2>/dev/null
dmesg | grep -iE 'dsi|tc358|panel|rockpi'
```

### Integración con LVGL (próximo paso)

`po_display_init()` deja lista la pantalla y expone:

```c
po_display_t disp;
po_display_init(&disp);
// disp.width = 800, disp.height = 480
// disp.fb    = buffer mapeado donde LVGL dibuja
// disp.pitch = bytes por línea
```

Para LVGL usa el driver `lv_linux_fbdev` (sobre `/dev/fb0`) o
`lv_linux_drm` (sobre `/dev/dri/card0`). La resolución coincide con la de la
pantalla DSI.

## 🧠 Filosofía de diseño

- **Prioridad**: el kernel en `SCHED_FIFO 44`, servicios en `SCHED_RR 30`,
  apps en `SCHED_RR 10`.
- **Robustez**: ningún fallo de un módulo detiene el sistema; se registra el
  error (código 4 bytes en NVS) y se degrada.
- **Watchdog**: toda app debe hacer `po_wdt_pet()` cada ≤4 s o se cierra.
- **RAM**: monitor continuo; si baja del 10% libre, cierra el proceso de mayor
  consumo y notifica.
- **Térmica**: >75 °C avisa, >85 °C baja la frecuencia, >94 °C apaga.
- **Sensores**: gestor de drivers con hot-plug y notificaciones
  (`drivers/manager.c`).

## 🐛 Diagnóstico

```bash
# estado del kernel en ejecución
systemctl status pinguos
# logs de PinguOS
sudo journalctl -u pinguos -f
# último error guardado (código de 4 bytes en NVS)
cat /var/lib/pinguos/errors.log
```

## 🚫 Desinstalar

```bash
sudo systemctl disable --now pinguos
sudo systemctl unmask getty@tty1
sudo cp /etc/kernel/cmdline.pinguos.bak /etc/kernel/cmdline 2>/dev/null || true
sudo reboot
```
