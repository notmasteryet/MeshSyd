# MeshSyd for Anbernic RG35XX handhelds (H700, aarch64) on muOS: the desktop app (touch view, D-pad
# navigation, userspace USB CDC-ACM) cross-compiled from a Mac or Linux. `make` -> dist/MeshSyd/;
# copy that folder to MUOS/application/MeshSyd/ on the SD card.
#
# Needs: an aarch64 Linux cross compiler (TOOLCHAIN / CROSS), SDL2 2.x headers (SDL_INC; the program
# links against muOS's own libSDL2 at run time), and LVGL 8.3 + mbedTLS sources (from a desktop CMake
# build: host/build/_deps, or LVGL_SRC / MBEDTLS_SRC).

ROOT      := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../..)
HOST      := $(ROOT)/host
UI        := $(ROOT)/ui
TOOLCHAIN ?= $(HOME)/Meshtastic/RG35xx/toolchain/aarch64-unknown-linux-gnu
CROSS     ?= $(TOOLCHAIN)/bin/aarch64-unknown-linux-gnu-
SDL_INC   ?= $(HOME)/Meshtastic/RG35xx/Meshtard/third_party/SDL2/include
LVGL_SRC  ?= $(HOST)/build/_deps/lvgl-src
MBEDTLS_SRC ?= $(HOST)/build/_deps/mbedtls-src
CC  := $(CROSS)gcc
CXX := $(CROSS)g++
AR  := $(CROSS)ar
NM  := $(CROSS)nm

BUILD  := build
OUTDIR := dist/MeshSyd

DEFS := -DMESHSYD_HOST -DCYD_LVGL -DMESHSYD_DPI -DMESHSYD_MAX_W=4096 -DPIN_LED_R=4 -DPIN_LED_G=17 -DPIN_LED_B=16 \
        -DMESHSYD_HANDHELD -DLV_CONF_INCLUDE_SIMPLE -DMESHSYD_QR
INCS := -I$(HOST)/compat -I$(UI) -I$(HOST)/platform/posix -I$(HOST)/platform/linux -I$(HOST)/mqtt \
        -I$(HOST)/companion -I$(LVGL_SRC) -I$(SDL_INC) -I$(MBEDTLS_SRC)/include
OPT  := -O2 -ffunction-sections -fdata-sections
CXXFLAGS := -std=c++17 $(OPT) -w -MMD -MP $(DEFS) $(INCS)
CFLAGS   := $(OPT) -w -MMD -MP $(DEFS) $(INCS)
LDFLAGS  := -static-libgcc -static-libstdc++ -Wl,--gc-sections

APP_SRC := $(HOST)/app/main_sdl.cpp $(HOST)/app/Pictures.cpp $(HOST)/compat/HostMesh.cpp \
           $(HOST)/mqtt/MqttFeed.cpp $(HOST)/mqtt/SecureStream.cpp $(HOST)/mqtt/Coop.cpp \
           $(HOST)/companion/Framer.cpp $(HOST)/companion/Client.cpp $(HOST)/companion/Console.cpp \
           $(HOST)/platform/posix/SerialPort.cpp $(HOST)/platform/posix/TcpSocket.cpp \
           $(HOST)/platform/linux/UsbCdcPort.cpp \
           $(wildcard $(UI)/core/*.cpp) $(wildcard $(UI)/touch/*.cpp) $(wildcard $(UI)/fonts/hd/*.cpp)
FONT_SRC := $(wildcard $(UI)/fonts/*.c) $(wildcard $(UI)/fonts/hd/*.c)
LV_SRC   := $(shell find $(LVGL_SRC)/src -name '*.c')
TLS_SRC  := $(wildcard $(MBEDTLS_SRC)/library/*.c)

obj = $(patsubst $(ROOT)/%,$(BUILD)/%.o,$(1))
APP_OBJ  := $(call obj,$(APP_SRC))
FONT_OBJ := $(call obj,$(FONT_SRC))
LV_OBJ   := $(patsubst $(LVGL_SRC)/%,$(BUILD)/lvgl/%.o,$(LV_SRC))
TLS_OBJ  := $(patsubst $(MBEDTLS_SRC)/%,$(BUILD)/mbedtls/%.o,$(TLS_SRC))
STUB_SO  := $(BUILD)/libSDL2-2.0.so.0

.PHONY: all clean
all: $(OUTDIR)/meshsyd $(OUTDIR)/mux_launch.sh $(OUTDIR)/glyph/meshsyd.png

$(BUILD)/%.cpp.o: $(ROOT)/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@
$(BUILD)/%.c.o: $(ROOT)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/lvgl/%.c.o: $(LVGL_SRC)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/mbedtls/%.c.o: $(MBEDTLS_SRC)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(OPT) -w -I$(MBEDTLS_SRC)/include -c $< -o $@

$(BUILD)/liblvgl.a: $(LV_OBJ)
	$(AR) rcs $@ $^
$(BUILD)/libmbedtls.a: $(TLS_OBJ)
	$(AR) rcs $@ $^

# link against a stub with libSDL2's soname; the real library is muOS's own
$(STUB_SO): $(APP_OBJ)
	@echo "/* SDL2 link stub */" > $(BUILD)/sdl2_stub.c
	@$(NM) -u $(APP_OBJ) | awk '/ SDL_/ {print "void " $$2 "(void){}"}' | sort -u >> $(BUILD)/sdl2_stub.c
	$(CC) -shared -fPIC -nostdlib -Wl,-soname,libSDL2-2.0.so.0 $(BUILD)/sdl2_stub.c -o $@

$(OUTDIR)/meshsyd: $(APP_OBJ) $(FONT_OBJ) $(BUILD)/liblvgl.a $(BUILD)/libmbedtls.a $(STUB_SO)
	@mkdir -p $(OUTDIR)
	$(CXX) $(APP_OBJ) $(FONT_OBJ) $(BUILD)/liblvgl.a $(BUILD)/libmbedtls.a -o $@ -L$(BUILD) -l:libSDL2-2.0.so.0 -lm -lpthread $(LDFLAGS)
	$(CROSS)strip $@

# the launcher on its own: editing it needs no relink
$(OUTDIR)/mux_launch.sh: mux_launch.sh
	@mkdir -p $(OUTDIR)
	cp $< $@; chmod 755 $@
$(OUTDIR)/glyph/meshsyd.png: glyph.png
	@mkdir -p $(dir $@)
	cp $< $@

# header and .inc changes rebuild what includes them
-include $(APP_OBJ:.o=.d) $(FONT_OBJ:.o=.d)

clean:
	rm -rf $(BUILD) dist
