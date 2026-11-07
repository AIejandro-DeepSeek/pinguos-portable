#!/usr/bin/env bash
set -e
cd /home/radxa/PinguOS/System

git checkout -b fix-lockscreen 2>/dev/null || git checkout fix-lockscreen
git add -A

git commit -q -F - <<'MSG'
fix(lockscreen): arreglar SEGV tras el splash y fundido sin capas

- ui_splash: LVGL guardaba el puntero al po_display_t del llamador, que
  vivia en la pila de po_kernel_init. Al volver de init esa pila se
  reutilizaba y flush_cb() leia d->fb / d->pitch corruptos, provocando un
  SEGV en el primer refresco de la pantalla de bloqueo. Ahora LVGL usa una
  copia estatica propia (s_disp_ctx), valida durante toda la vida del kernel.

- lockscreen: el fundido ya no usa lv_obj_set_style_opa(), que obliga a
  LVGL a renderizar el objeto en una capa de 800x480 px que no cabe en el
  pool LV_MEM_SIZE (48 KB); ahora se anima con img_opa / text_opa. Tambien
  se comprueba que exista un indev activo antes de leer el punto de toque.

- Eliminado el resto vacio third_party/lvgl.
MSG

git log --oneline -2
git status -s
