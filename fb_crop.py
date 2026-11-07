import zlib
import struct

W, H = 800, 480
raw = open('/tmp/fb.raw', 'rb').read()

# region a recortar (tarjeta del reloj) y zoom
CX1, CY1, CX2, CY2 = 520, 0, 800, 90
Z = 3
cw = (CX2 - CX1) * Z
ch = (CY2 - CY1) * Z

rows = []
for y in range(CY1, CY2):
    line = raw[y * W * 4:(y + 1) * W * 4]
    row = bytearray(b'\x00')
    for x in range(CX1, CX2):
        b, g, r, a = line[x * 4:x * 4 + 4]
        row += bytes((r, g, b)) * Z
    for _ in range(Z):
        rows.append(bytes(row))

idat = zlib.compress(b''.join(rows), 9)


def chunk(t, d):
    c = struct.pack('>I', len(d)) + t + d
    return c + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)


png = (b'\x89PNG\r\n\x1a\n'
       + chunk(b'IHDR', struct.pack('>IIBBBBB', cw, ch, 8, 2, 0, 0, 0))
       + chunk(b'IDAT', idat)
       + chunk(b'IEND', b''))
open('/tmp/crop.png', 'wb').write(png)
print('CROP_OK', cw, ch)
