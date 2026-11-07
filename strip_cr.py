import sys

for path in sys.argv[1:]:
    data = open(path, 'rb').read()
    data = data.replace(b'\r\n', b'\n').replace(b'\r', b'\n')
    open(path, 'wb').write(data)
    print('cr_stripped', path, len(data))
