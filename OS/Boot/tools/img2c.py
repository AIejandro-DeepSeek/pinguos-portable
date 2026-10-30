#!/usr/bin/env python3
"""
Convierte el logo JPG del splash a un array C RGB565 blitable al framebuffer.
Uso:  python img2c.py <entrada.jpg> <salida.h> <nombre_array> [escala_X] [escala_Y]
El logo original es 270x100 px aprox; lo mantenemos a 2x (540x200) para
que se vea bien en 800x480 sin interpolación.
"""
import sys
from PIL import Image


def main() -> int:
    if len(sys.argv) < 4:
        print(__doc__)
        return 1

    src, dst, name = sys.argv[1], sys.argv[2], sys.argv[3]
    sx = int(sys.argv[4]) if len(sys.argv) > 4 else 2
    sy = int(sys.argv[5]) if len(sys.argv) > 5 else 2

    img = Image.open(src).convert("RGBA")

    # fondo negro plano: compone el logo sobre negro y recorta transparencia
    bg = Image.new("RGBA", img.size, (0, 0, 0, 255))
    img = Image.alpha_composite(bg, img).convert("RGB")
    img = img.resize((img.width * sx, img.height * sy), Image.NEAREST)

    w, h = img.size
    px = img.load()

    lines = []
    for y in range(h):
        row = []
        for x in range(w):
            r, g, b = px[x, y]
            rgb565 = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)
            row.append(f"0x{rgb565:04X}")
        lines.append("\t" + ", ".join(row) + ",")

    body = "\n".join(lines).rstrip(",")

    header = f"""/* Auto-generado por OS/Boot/tools/img2c.py -- NO EDITAR A MANO */
#ifndef {name.upper()}_H
#define {name.upper()}_H

#include <stdint.h>

#define {name.upper()}_W {w}
#define {name.upper()}_H {h}

/* RGB565 little-endian, orden por filas (y * W + x) */
static const uint16_t {name}[{w} * {h}] = {{
{body}
}};

#endif /* {name.upper()}_H */
"""
    with open(dst, "w", newline="\n") as f:
        f.write(header)
    print(f"OK: {dst} ({w}x{h}, {len(body)} bytes de datos)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
