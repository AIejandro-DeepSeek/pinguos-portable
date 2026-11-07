"""Hace persistente el contexto de display de po_kernel_init (evita SEGV en flush_cb)."""
p = "/home/radxa/PinguOS/System/Kernel/src/kernel/kernel.c"
s = open(p).read()
old = "        po_display_t disp;\n        memset(&disp, 0, sizeof(disp));"
new = ("        /* static: el contexto debe sobrevivir a esta funcion porque el splash,\n"
       "         * la pantalla de bloqueo y los drivers de LVGL guardan punteros a el.\n"
       "         * Antes era una local de pila -> puntero colgando -> SEGV en flush_cb. */\n"
       "        static po_display_t disp;\n"
       "        memset(&disp, 0, sizeof(disp));")
if old not in s:
    print("PATRON NO ENCONTRADO (ya parcheado?)")
else:
    open(p, "w").write(s.replace(old, new, 1))
    print("OK: kernel.c parcheado")
print("".join(l for l in open(p).read().splitlines(True)[157:170]))
