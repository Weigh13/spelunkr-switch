# SPELUNKR for PC (unofficial)
#   sh scripts/fetch-deps.sh && make        -> build/spelunkr (or spelunkr.exe) + build/assets
# Needs: SDL2, SDL2_ttf, FFmpeg (libavcodec, libavutil, libswscale), libcurl, pkg-config.
# The core is shared with the 3DS app and compiled straight from 3ds/source/core.

CORE    := ../3ds/source/core
ROMFS   := ../3ds/romfs
QJS     := third_party/quickjs
FAAD    := third_party/faad2
OUT     := build

PKGS    := sdl2 SDL2_ttf libavcodec libavutil libswscale libcurl zlib
UNAME   := $(shell uname -s)
BUILD_ID ?= $(shell git rev-parse --short HEAD 2>/dev/null || echo dev)
APP_VERSION ?= 1.1.1
UA      := spelunkr-pc/$(APP_VERSION) (PC; unofficial; +https://spelunkr.tv)

ifneq (,$(findstring MINGW,$(UNAME))$(findstring MSYS,$(UNAME)))
  EXE      := .exe
  PLATFORM := -Isrc/win -include src/win/compat.h -Wno-error=incompatible-pointer-types
  PLATLIBS := -lws2_32 -mwindows
  RES      := $(OUT)/obj/spelunkr_res.o
else
  EXE      :=
  PLATFORM :=
  PLATLIBS := -lpthread
endif

CORE_SRC := $(CORE)/tuner.c $(CORE)/spelunkr.c $(CORE)/http_curl.c $(CORE)/mp4demux.c $(CORE)/engine.c \
            $(CORE)/log.c $(CORE)/audio.c $(CORE)/muzak.c $(CORE)/h264poc.c
QJS_SRC  := $(QJS)/quickjs.c $(QJS)/libregexp.c $(QJS)/libunicode.c $(QJS)/dtoa.c $(wildcard $(QJS)/cutils.c)
FAAD_SRC := $(wildcard $(FAAD)/libfaad/*.c)
APP_SRC  := src/main.c src/dplayer.c src/ui.c src/guide.c src/guide_ui.c src/input.c src/favorites.c src/social.c src/sfx.c src/subs.c src/profiles.c src/views.c src/media.c src/mine.c src/link_host.c src/extras.c src/pip.c src/hwdec.c
SRC      := $(APP_SRC) $(CORE_SRC) $(QJS_SRC) $(FAAD_SRC)
OBJ      := $(patsubst %.c,$(OUT)/obj/%.o,$(subst ../,up/,$(SRC)))

CFLAGS  ?= -O2 -g
CFLAGS  += -DAUDIO_OUT_RATE=48000 -std=gnu11 -Wall -Wno-unused-function -Wno-unused-variable -Wno-sign-compare -Wno-misleading-indentation \
           -I$(CORE) -I$(QJS) -I$(FAAD)/include -I$(FAAD)/libfaad -Isrc \
           -DHAVE_STDINT_H -DHAVE_STRING_H -DHAVE_INTTYPES_H -DHAVE_MEMCPY -DPACKAGE_VERSION=\"2.11.4\" -D_GNU_SOURCE \
           -DBUILD_ID=\"$(BUILD_ID)\" -DAPP_VERSION=\"$(APP_VERSION)\" -DSPK_USER_AGENT="\"$(UA)\"" \
           $(PLATFORM) $(shell pkg-config --cflags $(PKGS))
LIBS    := $(shell pkg-config --libs $(PKGS)) -lm $(PLATLIBS)

all: $(OUT)/spelunkr$(EXE) assets

$(OUT)/spelunkr$(EXE): $(OBJ) $(RES)
	$(CC) -o $@ $^ $(LDFLAGS) $(LIBS)

# Windows: the app icon inside the .exe
$(OUT)/obj/spelunkr_res.o: win/spelunkr.rc win/spelunkr.ico
	@mkdir -p $(dir $@)
	windres -i $< -O coff -o $@

# Third-party code: quieter warnings
$(OUT)/obj/third_party/%.o: CFLAGS += -w
$(OUT)/obj/up/%.o: ../%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@
$(OUT)/obj/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

assets:
	@mkdir -p $(OUT)/assets/fonts
	cp $(ROMFS)/glue.js $(ROMFS)/chat-rooms.json assets/guide.js assets/mychannels.js assets/reactions.bmp assets/tour.bmp assets/TWEMOJI.txt assets/icon.png $(OUT)/assets/
	cp assets/fonts/*.ttf $(OUT)/assets/fonts/
	@[ ! -d assets/scenes ] || cp -r assets/scenes $(OUT)/assets/
	cp ../3ds/fonts/OFL-*.txt $(OUT)/assets/fonts/ 2>/dev/null || true
	@[ ! -f assets/cacert.pem ] || cp assets/cacert.pem $(OUT)/assets/

clean:
	rm -rf $(OUT)

.PHONY: all assets clean
