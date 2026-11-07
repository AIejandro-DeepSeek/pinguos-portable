#!/bin/bash
# Hace persistente el contexto de display de po_kernel_init (evita SEGV en flush_cb).
set -e
F=/home/radxa/PinguOS/System/Kernel/src/kernel/kernel.c
python3 - "$F" <<'PY'
import sys
p = sys.argv[1]
s = open(p).read()
old = "        po_display_t disp;\n        memset(&disp, 0, sizeof(disp));"
new = ("        /* static: el contexto debe sobrevivir a esta funcion porque el splash,\n"
       "         * la pantalla de bloqueo y los drivers de LVGL guardan punteros a el.\n"
       "         * Antes era una local de pila -> puntero colgando -> SEGV en flush_cb. */\n"
       "        static po_display_t disp;\n"
       "        memset(&disp, 0, sizeof(disp));")
if old not in s:
    print("PATRON NO ENCONTRADO (ya parcheado?)")
    sys.exit(0)
s = s.replace(old, new, 1)
open(p, "w").write(s)
print("OK: kernel.c parcheado")
PY
sed -n '158,172p' "$F"
