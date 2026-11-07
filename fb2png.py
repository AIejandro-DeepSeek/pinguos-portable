import zlib
import struct

W, H = 800, 480
raw = open('/tmp/fb.raw', 'rb').read()
rows = []
for y in range(H):
    line = raw[y * W * 4:(y + 1) * W * 4]
    out = bytearray(b'\x00')
    for x in range(W):
        b, g, r, a = line[x * 4:x * 4 + 4]
        out += bytes((r, g, b))
    rows.append(bytes(out))

idat = zlib.compress(b''.join(rows), 9)


def chunk(t, d):
    c = struct.pack('>I', len(d)) + t + d
    return c + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)


png = (b'\x89PNG\r\n\x1a\n'
       + chunk(b'IHDR', struct.pack('>IIBBBBB', W, H, 8, 2, 0, 0, 0))
       + chunk(b'IDAT', idat)
       + chunk(b'IEND', b''))
open('/tmp/pantalla.png', 'wb').write(png)
print('PNG_OK', len(png))
