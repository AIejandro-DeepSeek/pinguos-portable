#!/usr/bin/env bash
# ============================================================================
#  PinguOS Portable - Modo sin terminal (kiosko)
# ============================================================================
#  Configura Linux para que NO se muestre ninguna terminal en pantalla:
#
#   1. Quita la consola virtual "console=tty1" del arranque del kernel
#      (la consola de debug queda en ttyFIQ0, la serial).
#   2. Añade parámetros de arranque para ocultar logo y cursor.
#   3. Desactiva los getty (login) en las tty locales.
#   4. El servicio pinguos.service toma el control de la pantalla.
#
#  USO:  sudo tools/off-console.sh  (o via install.sh)
#  BACKUP: se guarda una copia en /etc/kernel/cmdline.pinguos.bak
# ============================================================================
set -euo pipefail

if [ "$(id -u)" -ne 0 ]; then
    echo "[off-console] se requiere root. Usa: sudo $0"
    exit 1
fi

CMDLINE_FILE="/etc/kernel/cmdline"
CMDLINE_BAK="${CMDLINE_FILE}.pinguos.bak"

echo "==> [1/4] Parámetros de arranque del kernel"

if [ -f "$CMDLINE_FILE" ]; then
    [ -f "$CMDLINE_BAK" ] || cp "$CMDLINE_FILE" "$CMDLINE_BAK"
    echo "      Backup en $CMDLINE_BAK"

    # 1) quitar la consola virtual tty1 (no queremos terminal en pantalla)
    # 2) quitar "splash" para evitar el logo de arranque
    # 3) añadir banderas de ocultación
    NEW=$(sed -e 's/\bconsole=tty[0-9]*\b//g' \
              -e 's/\bsplash\b//g' \
              -e 's/\blogo.nologo\b//g' \
              -e 's/\bvt.global_cursor_default=0\b//g' \
              "$CMDLINE_FILE")

    NEW="${NEW} logo.nologo vt.global_cursor_default=0"
    echo "$NEW" > "$CMDLINE_FILE"
    echo "      cmdline actualizado: $NEW"
else
    echo "      (no existe $CMDLINE_FILE, se omite)"
fi

echo "==> [2/4] Desactivando getty locales (terminales en pantalla)"
# Deshabilitamos TODOS los getty de tty (el login en pantalla)
systemctl mask getty@tty1.service 2>/dev/null || true
for i in $(seq 2 6); do
    systemctl mask "getty@tty${i}.service" 2>/dev/null || true
done
# mantenemos la serial (ttyFIQ0) como consola de debug
echo "      getty@tty1..6 desactivados (serial ttyFIQ0 intacta)"

echo "==> [3/4] Consola de texto fuera del framebuffer"
# Evita que el fbcon "pinte" texto sobre la pantalla de LVGL
if [ -e /etc/default/console-setup ]; then
    sed -i 's/^ACTIVE_CONSOLES=.*/ACTIVE_CONSOLES=""/' \
        /etc/default/console-setup 2>/dev/null || true
fi

echo "==> [4/4] Habilitando el servicio PinguOS"
if [ -f /etc/systemd/system/pinguos.service ]; then
    systemctl daemon-reload
    systemctl enable pinguos.service 2>/dev/null || true
    echo "      pinguos.service habilitado (arrancará al reiniciar)"
fi

echo ""
echo "[off-console] LISTO. Reinicia la placa para aplicar:"
echo "              sudo reboot"
