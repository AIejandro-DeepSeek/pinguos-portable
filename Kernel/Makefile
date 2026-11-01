# ============================================================================
#  PinguOS Portable - Kernel Base (corre sobre el kernel de Linux)
#  Plataforma: Radxa ROCK 3C (RK3566) - Debian 11
# ============================================================================

CC       ?= gcc
PKGCONF  := pkg-config
CFLAGS   ?= -std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter
CFLAGS   += -pthread -Iinclude -Isrc -I../OS/Boot -I../OS/UI -I../OS/Gui -I../OS/Gui/lockscreen
CFLAGS   += -I../OS/UI/lvgl
CFLAGS   += -DLV_CONF_INCLUDE_SIMPLE -I../OS/UI -I../OS/Gui -I../OS/Gui/lockscreen
CFLAGS   += $(shell $(PKGCONF) --cflags libdrm 2>/dev/null)
LDFLAGS  := -pthread -lrt -lm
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
	../OS/Gui/lockscreen/lockscreen.c ../OS/Gui/lockscreen/wallpaper_data.c \
	src/core/memory.c \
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
