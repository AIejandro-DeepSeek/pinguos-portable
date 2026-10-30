#!/usr/bin/env bash
# ============================================================================
#  PinguOS Portable - Instalación del kernel base
# ============================================================================
#  - Compila el kernel
#  - Instala el binario en /opt/pinguos/bin
#  - Instala el servicio systemd
#  - Activa el modo "sin terminal" (kiosko)
#  - Prepara la pantalla DSI (overlay de plantilla en /boot/dtbo)
#
#  USO:  sudo tools/install.sh
# ============================================================================
set -euo pipefail

if [ "$(id -u)" -ne 0 ]; then
    echo "[install] se requiere root. Usa: sudo tools/install.sh"
    exit 1
fi

HERE="$(cd "$(dirname "$0")/.." && pwd)"
PREFIX="/opt/pinguos"
BINDIR="$PREFIX/bin"
SERVICE_DIR="/etc/systemd/system"
VAR_DIR="/var/lib/pinguos"
RUN_DIR="/run/pinguos"

echo "==> [1/5] Compilando kernel PinguOS"
make -C "$HERE" clean all

echo "==> [2/5] Instalando binario y directorios"
mkdir -p "$BINDIR" "$VAR_DIR" "$RUN_DIR"
install -m 0755 "$HERE/build/pinguos-kernel" "$BINDIR/pinguos-kernel"
echo "      $BINDIR/pinguos-kernel"

echo "==> [3/5] Instalando servicio systemd"
install -m 0644 "$HERE/sys/pinguos.service" "$SERVICE_DIR/pinguos.service"
systemctl daemon-reload
echo "      pinguos.service instalado"

echo "==> [4/5] Modo sin terminal (kiosko)"
bash "$HERE/sys/off-console.sh" || true

echo "==> [5/5] Overlay de pantalla DSI 4.3\" 800x480"
DTBO="rock-3c-dsi-43-800x480.dtbo"
if [ -d /boot/dtbo ]; then
    if command -v dtc >/dev/null 2>&1; then
        if dtc -@ -I dts -O dtb -o "/tmp/$DTBO" \
              "$HERE/overlay/rock-3c-dsi-43-800x480.dts" 2>/dev/null; then
            # Validación previa: el overlay debe aplicar sobre el DTB de la placa
            BASE_DTB="/usr/lib/linux-image-$(uname -r)/rockchip/rk3566-rock-3c.dtb"
            if command -v fdtoverlay >/dev/null 2>&1 && [ -f "$BASE_DTB" ]; then
                if fdtoverlay -i "$BASE_DTB" -o /tmp/.pinguos-dsi-test.dtb \
                       "/tmp/$DTBO" 2>/dev/null; then
                    echo "      overlay validado sobre $BASE_DTB (fdtoverlay OK)"
                else
                    echo "      [AVISO] el overlay NO aplica sobre el DTB actual"
                fi
                rm -f /tmp/.pinguos-dsi-test.dtb
            fi

            # Se instala como .disabled: queda PREPARADO pero NO se aplica en el
            # arranque (evita perder la salida de vídeo si el panel no está).
            install -m 0644 "/tmp/$DTBO" "/boot/dtbo/$DTBO.disabled"
            echo "      overlay en /boot/dtbo/$DTBO.disabled"

            # El panel 4.3\" 800x480 de interfaz Raspberry Pi (TC358762) funciona
            # con el overlay de fábrica del ROCK 3C:
            if [ -f /boot/dtbo/rock-3c-raspberrypi-7inch-touchscreen.dtbo ]; then
                echo "      ya activo el overlay de fábrica (TC358762) ✅"
            else
                echo "      Para ACTIVARLO (panel conectado):"
                echo "        sudo mv /boot/dtbo/rock-3c-raspberrypi-7inch-touchscreen.dtbo{.disabled,} \\"
                echo "          || sudo mv /boot/dtbo/$DTBO{.disabled,}"
                echo "        sudo u-boot-update && sudo reboot"
            fi
            echo "      ⚠️ activa SOLO UN overlay de pantalla (usan dsi1/video_phy1)"
        else
            echo "      [AVISO] el overlay no compiló (revisa el .dts)"
        fi
    else
        echo "      [AVISO] falta dtc (device-tree-compiler)"
    fi
else
    echo "      [AVISO] no existe /boot/dtbo (¿Radxa OS?)"
fi

echo "==> [6/6] Reglas udev (hot-plug de sensores)"
if [ -d /etc/udev/rules.d ]; then
    install -m 0644 "$HERE/sys/99-pinguos.rules" \
            /etc/udev/rules.d/99-pinguos.rules
    udevadm control --reload-rules 2>/dev/null || true
    echo "      99-pinguos.rules instalada"
fi

echo ""
echo "===================================================="
echo "  PinguOS instalado."
echo "  Para activar todo (sin terminal + UI) reinicia:"
echo "     sudo reboot"
echo "===================================================="
