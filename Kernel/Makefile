# ============================================================================
#  PinguOS Portable - Kernel Base (corre sobre el kernel de Linux)
#  Plataforma: Radxa ROCK 3C (RK3566) - Debian 11
# ============================================================================

CC       ?= gcc
PKGCONF  := pkg-config
CFLAGS   ?= -std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter
CFLAGS   += -pthread -Iinclude -Isrc -I../OS/Boot
CFLAGS   += $(shell $(PKGCONF) --cflags libdrm 2>/dev/null)
LDFLAGS  := -pthread -lrt -lm
LDFLAGS  += $(shell $(PKGCONF) --libs libdrm 2>/dev/null)

BIN      := build/pinguos-kernel

SRCS := \
	src/main.c \
	src/kernel/kernel.c \
	../OS/Boot/boot.c \
	../OS/Boot/splash.c \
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
	@mkdir -p build

build/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BIN): $(OBJS)
	$(CC) $(CFLAGS) $(OBJS) -o $(BIN) $(LDFLAGS)
	@echo ""
	@echo ">>> PinguOS kernel compilado: $(BIN)"
	@echo ">>> Tamaño: $$(du -h $(BIN) | cut -f1)"

clean:
	rm -rf build

.PHONY: all clean dirs
