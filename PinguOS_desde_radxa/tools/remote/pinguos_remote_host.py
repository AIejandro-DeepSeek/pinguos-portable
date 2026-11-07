#!/usr/bin/env python3
"""
PinguOS Portable - host de escritorio remoto (se ejecuta en el PC).

Escucha en el puerto 7111 (el Radxa se conecta a traves de Tailscale) y le
manda la pantalla como fotogramas JPEG. Recibe del Radxa los toques y los
convierte en movimientos/click del raton, rueda y algunas teclas.

Uso:
    pip install pillow
    python pinguos_remote_host.py                # escucha en 0.0.0.0:7111
    python pinguos_remote_host.py --quality 55 --fps 20

Protocolo:
    PC -> Radxa : [u32 BE longitud][JPEG]
    Radxa -> PC : [u8 tipo][s16 x][s16 y][u8 a]
                  tipo 1 mover, 2 pulsar, 3 soltar,
                  tipo 4 rueda (a = delta), 5 tecla (x = 1 bajar / 0 subir,
                                                        a = codigo VK),
                  tipo 6 movimiento relativo (trackpad), 7 clic sin mover
                  (a = 1 izquierdo / 2 derecho),
                  tipo 8 eje de gamepad (x = eje, y = valor),
                  tipo 9 boton de gamepad (x = boton, a = 1 pulsar / 0 soltar)

Gamepad: si esta instalado 'vgamepad' (necesita el driver ViGEmBus) la PC ve
un mando Xbox 360 de verdad y recibe los botones/ejes del mando conectado al
Radxa.  Instalacion:  pip install vgamepad  +  ViGEmBus.
"""
import argparse
import ctypes
import io
import socket
import struct
import sys
import threading
import time

try:
    from PIL import ImageGrab, Image
except ImportError:  # pragma: no cover
    sys.exit("Falta Pillow:  pip install pillow")

W, H = 800, 402   # area de video en el Radxa (debajo de la barra de estado)

# --- raton/teclado de Windows ------------------------------------------------
_u32 = ctypes.windll.user32

# Sin esto, con escalado DPI (125/150 %) GetSystemMetrics devuelve medidas
# virtualizadas y la captura sale RECORTADA. Hay que declararse DPI-aware
# antes de leer cualquier tamano de pantalla.
try:
    ctypes.windll.shcore.SetProcessDpiAwareness(2)      # PER_MONITOR_DPI_AWARE
except Exception:
    try:
        _u32.SetProcessDPIAware()
    except Exception:
        pass

MOUSEEVENTF_MOVE = 0x0001
MOUSEEVENTF_ABSOLUTE = 0x8000
MOUSEEVENTF_LEFTDOWN = 0x0002
MOUSEEVENTF_LEFTUP = 0x0004
MOUSEEVENTF_RIGHTDOWN = 0x0008
MOUSEEVENTF_RIGHTUP = 0x0010
MOUSEEVENTF_WHEEL = 0x0800
KEYEVENTF_KEYUP = 0x0002


def screen_size():
    """Tamano del escritorio virtual completo (todos los monitores)."""
    sm_xv = 76   # SM_XVIRTUALSCREEN
    sm_yv = 77   # SM_YVIRTUALSCREEN
    sm_cxv = 78  # SM_CXVIRTUALSCREEN
    sm_cyv = 79  # SM_CYVIRTUALSCREEN
    x = _u32.GetSystemMetrics(sm_xv)
    y = _u32.GetSystemMetrics(sm_yv)
    w = _u32.GetSystemMetrics(sm_cxv)
    h = _u32.GetSystemMetrics(sm_cyv)
    if w <= 0 or h <= 0:
        return 0, 0
    return x, y, w, h


def move_mouse(nx, ny):
    ox, oy, w, h = screen_size()
    if w <= 0:
        return
    x = ox + int(nx * (w - 1) / 32767)
    y = oy + int(ny * (h - 1) / 32767)
    _u32.SetCursorPos(x, y)


class _POINT(ctypes.Structure):
    _fields_ = [("x", ctypes.c_long), ("y", ctypes.c_long)]


def cursor_pos():
    pt = _POINT()
    if not _u32.GetCursorPos(ctypes.byref(pt)):
        return None
    return pt.x, pt.y


def move_relative(dx, dy):
    """Movimiento relativo (trackpad): mantiene el cursor donde esta."""
    p = cursor_pos()
    if p is None:
        return
    ox, oy, w, h = screen_size()
    if w <= 0:
        return
    x = max(ox, min(ox + w - 1, p[0] + int(dx)))
    y = max(oy, min(oy + h - 1, p[1] + int(dy)))
    _u32.SetCursorPos(x, y)


def click_here(button):
    """Clic sin mover el cursor (toque corto en el trackpad)."""
    down = MOUSEEVENTF_LEFTDOWN if button == 1 else MOUSEEVENTF_RIGHTDOWN
    up = MOUSEEVENTF_LEFTUP if button == 1 else MOUSEEVENTF_RIGHTUP
    _u32.mouse_event(down, 0, 0, 0, 0)
    _u32.mouse_event(up, 0, 0, 0, 0)


def mouse(flags):
    _u32.mouse_event(flags, 0, 0, 0, 0)


def wheel(delta):
    _u32.mouse_event(MOUSEEVENTF_WHEEL, 0, 0, int(delta) * 120, 0)


def key(vk, down):
    _u32.keybd_event(vk, 0, 0 if down else KEYEVENTF_KEYUP, 0)


# --- mando Xbox virtual (el Radxa manda los botones del mando conectado) -----
try:
    import vgamepad as vg
    _pad = vg.VX360Gamepad()
    print("[PinguOS] gamepad virtual Xbox listo (vgamepad)")
except Exception as _exc:                     # driver o modulo no disponibles
    _pad = None
    print(f"[PinguOS] gamepad virtual no disponible ({_exc}); "
          f"instala ViGEmBus y 'pip install vgamepad' para usarlo")

_pad_axes = [0, 0, 0, 0]          # LX, LY, RX, RY
_pad_trig = [0, 0]                # LT, RT

if _pad is not None:
    _pad_buttons = {
        0:  vg.XUSB_BUTTON.XUSB_GAMEPAD_A,
        1:  vg.XUSB_BUTTON.XUSB_GAMEPAD_B,
        2:  vg.XUSB_BUTTON.XUSB_GAMEPAD_X,
        3:  vg.XUSB_BUTTON.XUSB_GAMEPAD_Y,
        4:  vg.XUSB_BUTTON.XUSB_GAMEPAD_LEFT_SHOULDER,
        5:  vg.XUSB_BUTTON.XUSB_GAMEPAD_RIGHT_SHOULDER,
        6:  vg.XUSB_BUTTON.XUSB_GAMEPAD_START,
        7:  vg.XUSB_BUTTON.XUSB_GAMEPAD_BACK,
        8:  vg.XUSB_BUTTON.XUSB_GAMEPAD_LEFT_THUMB,
        9:  vg.XUSB_BUTTON.XUSB_GAMEPAD_RIGHT_THUMB,
        10: vg.XUSB_BUTTON.XUSB_GAMEPAD_DPAD_UP,
        11: vg.XUSB_BUTTON.XUSB_GAMEPAD_DPAD_DOWN,
        12: vg.XUSB_BUTTON.XUSB_GAMEPAD_DPAD_LEFT,
        13: vg.XUSB_BUTTON.XUSB_GAMEPAD_DPAD_RIGHT,
    }
else:
    _pad_buttons = {}


def pad_axis(ax, val):
    if _pad is None:
        return
    val = max(-32768, min(32767, int(val)))
    if ax in (0, 1):
        _pad_axes[0 if ax == 0 else 1] = val
        _pad.left_joystick(x_value=_pad_axes[0], y_value=_pad_axes[1])
    elif ax in (2, 3):
        _pad_axes[2 if ax == 2 else 3] = val
        _pad.right_joystick(x_value=_pad_axes[2], y_value=_pad_axes[3])
    elif ax == 4:
        _pad_trig[0] = max(0, min(255, val // 128))
        _pad.left_trigger(value=_pad_trig[0])
    elif ax == 5:
        _pad_trig[1] = max(0, min(255, val // 128))
        _pad.right_trigger(value=_pad_trig[1])
    else:
        return
    _pad.update()


def pad_button(btn, down):
    if _pad is None:
        return
    b = _pad_buttons.get(btn)
    if b is None:
        return
    if down:
        _pad.press_button(button=b)
    else:
        _pad.release_button(button=b)
    _pad.update()


def apply(msg):
    kind, x, y, a = msg
    if kind == 1:
        move_mouse(x, y)
    elif kind == 2:
        move_mouse(x, y)
        mouse(MOUSEEVENTF_LEFTDOWN if a == 1 else MOUSEEVENTF_RIGHTDOWN)
    elif kind == 3:
        mouse(MOUSEEVENTF_LEFTUP if a == 1 else MOUSEEVENTF_RIGHTUP)
    elif kind == 4:
        wheel(a)
    elif kind == 5:
        key(a, x != 0)
    elif kind == 6:
        move_relative(x, y)
    elif kind == 7:
        click_here(a)
    elif kind == 8:
        pad_axis(x, y)
    elif kind == 9:
        pad_button(x, a != 0)


def control_loop(conn):
    """Lee los eventos del Radxa hasta que se corte la conexion."""
    buf = b""
    while True:
        try:
            chunk = conn.recv(6 - len(buf))
        except OSError:
            return
        if not chunk:
            return
        buf += chunk
        if len(buf) < 6:
            continue
        kind, x, y, a = struct.unpack("<Bhhb", buf)
        buf = b""
        try:
            apply((kind, x, y, a))
        except Exception as exc:      # nunca tumbar el hilo por un evento raro
            print(f"[PinguOS] evento ignorado: {exc}")


def capture(quality):
    """Captura TODO el escritorio virtual y la ajusta a 800x480.

    Se usa 'contain' (nada se corta: si la proporcion no coincide quedan
    bandas negras) y se dibuja el cursor encima, porque GDI no lo captura.
    """
    from PIL import ImageDraw

    ox, oy, sw, sh = screen_size()
    if sw <= 0 or sh <= 0:
        return None

    img = ImageGrab.grab(bbox=(ox, oy, ox + sw, oy + sh), all_screens=True)
    scale = min(W / img.width, H / img.height)
    nw, nh = max(1, int(img.width * scale)), max(1, int(img.height * scale))
    img = img.resize((nw, nh), Image.BILINEAR)

    canvas = Image.new("RGB", (W, H), (0, 0, 0))
    offx, offy = (W - nw) // 2, (H - nh) // 2
    canvas.paste(img, (offx, offy))

    # --- cursor dibujado a mano (la captura de Windows no lo incluye) ---
    p = cursor_pos()
    if p is not None:
        cx = offx + int((p[0] - ox) * scale)
        cy = offy + int((p[1] - oy) * scale)
        if 0 <= cx < W and 0 <= cy < H:
            d = ImageDraw.Draw(canvas)
            pts = [(cx, cy), (cx, cy + 16), (cx + 4, cy + 12), (cx + 10, cy + 12)]
            d.polygon(pts, fill=(255, 255, 255), outline=(0, 0, 0))
            d.line([(cx, cy), (cx, cy + 16), (cx + 4, cy + 12), (cx + 10, cy + 12),
                    (cx, cy)], fill=(0, 0, 0), width=1)

    return canvas


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="0.0.0.0")
    ap.add_argument("--port", type=int, default=7111)
    ap.add_argument("--quality", type=int, default=55)
    ap.add_argument("--fps", type=float, default=15.0)
    args = ap.parse_args()

    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind((args.host, args.port))
    srv.listen(1)
    print(f"[PinguOS] escuchando en {args.host}:{args.port} (Ctrl+C para salir)")

    frame_time = 1.0 / max(args.fps, 1.0)

    while True:
        conn, addr = srv.accept()
        conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        print(f"[PinguOS] Radxa conectada desde {addr[0]}")
        threading.Thread(target=control_loop, args=(conn,), daemon=True).start()

        try:
            while True:
                t0 = time.time()
                img = capture(args.quality)
                if img is None:
                    time.sleep(0.5)
                    continue
                buf = io.BytesIO()
                img.save(buf, format="JPEG", quality=args.quality, optimize=False)
                data = buf.getvalue()
                conn.sendall(struct.pack(">I", len(data)) + data)
                dt = time.time() - t0
                if dt < frame_time:
                    time.sleep(frame_time - dt)
        except (OSError, KeyboardInterrupt):
            print("[PinguOS] conexion terminada")
        finally:
            try:
                conn.close()
            except OSError:
                pass


if __name__ == "__main__":
    main()


