import sys
import struct


def info(path):
    d = open(path, 'rb').read()
    assert d[:8] == b'\x89PNG\r\n\x1a\n', 'no png'
    w, h, bit, ctype = struct.unpack('>IIBB', d[16:26])
    names = {0: 'gray', 2: 'rgb', 3: 'palette', 4: 'gray+alpha', 6: 'rgba'}
    print('%-45s %4dx%-4d bit=%d type=%s' % (path.split('/')[-1], w, h, bit,
                                             names.get(ctype, ctype)))


for p in sys.argv[1:]:
    try:
        info(p)
    except Exception as exc:
        print(p, 'ERROR', exc)
