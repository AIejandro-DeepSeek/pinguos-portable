# ============================================================================
#  PinguOS Portable - Kernel Base (corre sobre el kernel de Linux)
#  Plataforma: Radxa ROCK 3C (RK3566) - Debian 11
# ============================================================================

CC       ?= gcc
PKGCONF  := pkg-config
CFLAGS   ?= -std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter

# --- Optimizacion para el SoC real ------------------------------------------
# El ROCK 3C lleva 4x Cortex-A55 (ARMv8.2-A) con NEON. Por defecto gcc compila
# para "armv8-a generic", que NO usa NEON ni las instrucciones A55. El coste
# de rasterizado de LVGL en CPU baja mucho con NEON (memcpy/memset/fill en
# 128 bits) y con -O3. Solo se activa en aarch64: en otra arquitectura se
# queda el CFLAGS por defecto.
UNAME_M := $(shell uname -m)
ifeq ($(UNAME_M),aarch64)
  ARCH_FLAGS := -O3 -mcpu=cortex-a55 -mtune=cortex-a55 -ftree-vectorize
else
  ARCH_FLAGS :=
endif
CFLAGS   += $(ARCH_FLAGS)
CFLAGS   += -pthread -Iinclude -Isrc -I../OS/Boot -I../OS/UI -I../OS/Gui -I../OS/Gui/lockscreen
CFLAGS   += -I../OS/UI/lvgl
CFLAGS   += -DLV_CONF_INCLUDE_SIMPLE -I../OS/UI -I../OS/Gui -I../OS/Gui/lockscreen
CFLAGS   += -I../OS/Gui/statusbar -I../OS/Gui/home
CFLAGS   += -I../OS/Apps/remote -I../OS/Apps/term -I../OS/UI/lvgl/src/extra/libs/sjpg
CFLAGS   += $(shell $(PKGCONF) --cflags libdrm 2>/dev/null)
LDFLAGS  := -pthread -lrt -lm -lutil
LDFLAGS  += $(shell $(PKGCONF) --libs libdrm 2>/dev/null)

BIN      := build/pinguos-kernel

# --- LVGL (vendorizado en OS/UI/lvgl) ---------------------------------------
LVGL_DIR  := ../OS/UI/lvgl
LVGL_SRCS := $(shell find $(LVGL_DIR)/src -name '*.c' 2>/dev/null)
LVGL_OBJS := $(patsubst $(LVGL_DIR)/src/%.c,build/lvgl/%.o,$(LVGL_SRCS))

SRCS := \
	src/main.c \
	src/kernel/kernel.c \
	../OS/Boot/boot.c \
	../OS/Boot/splash.c \
	../OS/UI/ui_splash.c \
	../OS/UI/po_input.c \
	../OS/UI/po_sleep.c \
	../OS/UI/po_guard.c \
	../OS/Gui/statusbar/statusbar.c \
	../OS/Gui/home/home.c \
	../OS/Gui/po_app_trans.c \
	../OS/Gui/lockscreen/lockscreen.c ../OS/Gui/lockscreen/wallpaper_data.c \
	../OS/Apps/remote/remote.c \
	../OS/Apps/term/term.c \
	src/core/memory.c \
	src/core/resmon.c \
	src/core/cpu.c \
	src/core/watchdog.c \
	src/core/logger.c \
	src/core/degrade.c \
	src/core/nvs.c \
	src/core/notif.c \
	src/display/display.c \
	src/display/dsi.c \
	src/drivers/manager.c

OBJS := $(SRCS:%.c=build/%.o)

all: dirs $(BIN)

dirs:
	@mkdir -p build build/lvgl

build/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

# LVGL se compila en silencio: son ~100 archivos y ensucian la salida
build/lvgl/%.o: $(LVGL_DIR)/src/%.c
	@mkdir -p $(dir $@)
	@$(CC) $(CFLAGS) -c $< -o $@

$(BIN): $(OBJS) $(LVGL_OBJS)
	$(CC) $(CFLAGS) $(OBJS) $(LVGL_OBJS) -o $(BIN) $(LDFLAGS)
	@echo ""
	@echo ">>> PinguOS kernel compilado: $(BIN)"
	@echo ">>> Tamaño: $$(du -h $(BIN) | cut -f1)"

clean:
	rm -rf build

.PHONY: all clean dirs
