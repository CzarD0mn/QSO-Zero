# QSO-Zero build
#   make                 native build (on the Cardputer Zero itself)
#   make CROSS=aarch64-linux-gnu- BUILD=build-arm64   cross build from a PC
#                        (keep cross and native objects in separate BUILD dirs)
#   make test            run DSP loopback tests on the build host

CROSS   ?=
CC      := $(CROSS)gcc
ARCH    := $(shell $(CC) -dumpmachine)

OPT     ?= -O2
ifneq (,$(findstring aarch64,$(ARCH)))
  # Cortex-A53 (RP3A0 / BCM2710A1)
  OPT   += -mcpu=cortex-a53 -ffast-math -ftree-vectorize
else ifneq (,$(findstring arm-linux-gnueabihf,$(ARCH)))
  # 32-bit Raspberry Pi OS on the A53: ARMv8 NEON in AArch32
  OPT   += -mcpu=cortex-a53 -mfpu=neon-fp-armv8 -mfloat-abi=hard -ffast-math -ftree-vectorize
else
  OPT   += -ffast-math
endif

CFLAGS  += -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare \
           -Wno-missing-field-initializers -Wno-format-truncation $(OPT) -Isrc -Ithird_party -MMD
LDLIBS  += -lm -lpthread -ldl

FT8_SRC := third_party/ft8/constants.c third_party/ft8/crc.c third_party/ft8/decode.c \
           third_party/ft8/encode.c third_party/ft8/ldpc.c third_party/ft8/message.c \
           third_party/ft8/text.c third_party/common/monitor.c
FFT_SRC := third_party/fft/kiss_fft.c third_party/fft/kiss_fftr.c
WSPRD_SRC := third_party/wsprd/wsprd.c third_party/wsprd/fano.c third_party/wsprd/nhash.c \
           third_party/wsprd/tab.c third_party/wsprd/wsprd_utils.c third_party/wsprd/wsprsim_utils.c
DSP_SRC := src/dsp/beacon.c src/dsp/cwdec.c src/dsp/js8.c src/dsp/js8_varicode.c src/dsp/ft8w.c src/dsp/wspr.c src/dsp/wsprrx.c
CORE_SRC:= $(DSP_SRC) $(FT8_SRC) $(FFT_SRC) $(WSPRD_SRC)

APP_SRC := src/main.c src/core/app.c src/core/devices.c src/core/battery.c src/core/log.c src/core/bench.c src/core/config.c src/core/clock.c src/core/scheduler.c src/core/js8auto.c \
           src/rig/rigctl.c src/rig/radios.c src/net/uplink.c src/net/logbook.c src/net/pskreporter.c src/gps/gps.c src/audio/audio_alsa.c src/audio/mixer.c \
           src/ui/fb.c src/ui/gfx.c src/ui/font.c src/ui/input.c src/ui/theme.c src/ui/views.c

# PLATFORM=uconsole: ClockworkPi uConsole build - a full-screen SDL2 window
# (src/ui/sdlwin.c) instead of the framebuffer and evdev keyboard
PLATFORM ?= cardputer
ifeq ($(PLATFORM),uconsole)
  APP_SRC := $(filter-out src/ui/fb.c src/ui/input.c,$(APP_SRC)) src/ui/sdlwin.c
  CFLAGS  += -DQSOZERO_UCONSOLE
endif

VERSION ?= 0.3.0
CFLAGS  += -DQSOZERO_VERSION=\"$(VERSION)\"
# 32-bit ARM: 64-bit inode numbers/offsets, or readdir() fails with EOVERFLOW
CFLAGS  += -D_FILE_OFFSET_BITS=64

BUILD   ?= $(if $(filter uconsole,$(PLATFORM)),build-uconsole,build)
CORE_OBJ:= $(CORE_SRC:%.c=$(BUILD)/%.o)
APP_OBJ := $(APP_SRC:%.c=$(BUILD)/%.o)

all: $(BUILD)/qso-zero

$(BUILD)/qso-zero: $(APP_OBJ) $(CORE_OBJ)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD)/third_party/%.o: third_party/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -w -c -o $@ $<

$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<

TESTS := $(BUILD)/test_beacon $(BUILD)/test_js8 $(BUILD)/test_ft8 $(BUILD)/test_wspr $(BUILD)/test_wsprrx $(BUILD)/test_varicode $(BUILD)/test_engine $(BUILD)/test_uplink $(BUILD)/test_input $(BUILD)/test_qsy $(BUILD)/test_devices $(BUILD)/test_modes $(BUILD)/test_battery $(BUILD)/test_mixer $(BUILD)/test_log $(BUILD)/test_logbook $(BUILD)/test_pskreporter $(BUILD)/test_sdlwin $(BUILD)/test_gps
ENGINE_OBJ := $(filter-out $(BUILD)/src/main.o $(BUILD)/src/ui/fb.o $(BUILD)/src/ui/input.o,$(APP_OBJ))
$(BUILD)/test_input: tests/test_input.c $(BUILD)/src/ui/input.o
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)
$(BUILD)/test_uplink: tests/test_uplink.c $(BUILD)/src/net/uplink.o $(BUILD)/src/core/clock.o $(BUILD)/src/core/log.o
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)
$(BUILD)/test_engine $(BUILD)/test_qsy $(BUILD)/test_modes $(BUILD)/test_battery: $(BUILD)/test_%: tests/test_%.c $(ENGINE_OBJ) $(CORE_OBJ)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)
$(BUILD)/test_logbook: tests/test_logbook.c $(BUILD)/src/net/logbook.o $(BUILD)/src/net/uplink.o $(BUILD)/src/core/clock.o $(BUILD)/src/core/log.o
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)
$(BUILD)/test_pskreporter: tests/test_pskreporter.c $(BUILD)/src/net/pskreporter.o $(BUILD)/src/core/log.o
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)
$(BUILD)/test_sdlwin: tests/test_sdlwin.c $(BUILD)/src/ui/sdlwin.o $(BUILD)/src/ui/gfx.o $(BUILD)/src/ui/font.o $(BUILD)/src/core/log.o
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)
$(BUILD)/test_gps: tests/test_gps.c $(BUILD)/src/gps/gps.o $(BUILD)/src/core/clock.o $(BUILD)/src/core/log.o
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)
$(BUILD)/test_log: tests/test_log.c $(BUILD)/src/core/log.o
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)
$(BUILD)/test_mixer: tests/test_mixer.c $(BUILD)/src/audio/mixer.o
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)
$(BUILD)/test_devices: tests/test_devices.c $(BUILD)/src/core/devices.o $(BUILD)/src/rig/radios.o
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)
$(BUILD)/test_%: tests/test_%.c $(CORE_OBJ)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

test: $(TESTS)
	@for t in $(TESTS); do echo "### $$t"; $$t || exit 1; done

$(BUILD)/preview: tools/preview.c $(filter-out $(BUILD)/src/main.o $(BUILD)/src/ui/fb.o $(BUILD)/src/ui/input.o,$(APP_OBJ)) $(CORE_OBJ)
	$(CC) $(CFLAGS) -DQSOZERO_PREVIEW -o $@ $^ $(LDLIBS)

clean:
	rm -rf $(BUILD)

-include $(shell find $(BUILD) -name '*.d' 2>/dev/null)
.PHONY: all test clean

PREFIX ?= /usr/local
install: $(BUILD)/qso-zero
	install -D -m 755 $(BUILD)/qso-zero $(DESTDIR)$(PREFIX)/bin/qso-zero
	install -D -m 644 data/js8.jsc $(DESTDIR)$(PREFIX)/share/qso-zero/js8.jsc
	install -D -m 644 dist/qso-zero.conf.example $(DESTDIR)$(PREFIX)/share/qso-zero/qso-zero.conf.example

install-service: install
	install -D -m 644 dist/qso-zero@.service /etc/systemd/system/qso-zero@.service
	systemctl daemon-reload
	@echo "enable with: sudo systemctl enable --now qso-zero@$$USER"

# Debian architecture of the package: the build machine's own, or when
# cross-compiling the one CROSS targets (override with DEB_ARCH=...)
ifneq (,$(CROSS))
  DEB_ARCH ?= $(if $(findstring aarch64,$(ARCH)),arm64,$(if $(findstring arm-linux-gnueabihf,$(ARCH)),armhf,$(if $(findstring x86_64,$(ARCH)),amd64,$(error cannot tell the Debian architecture of $(ARCH): set DEB_ARCH))))
endif
PKG_ENV = VERSION=$(VERSION) BUILD=$(BUILD) CROSS=$(CROSS) DEB_ARCH=$(DEB_ARCH)

deb: $(BUILD)/qso-zero
	$(PKG_ENV) packaging/build-deb.sh

# ClockworkPi uConsole package: make deb-uconsole (builds with PLATFORM=uconsole)
deb-uconsole:
	$(MAKE) PLATFORM=uconsole deb-uconsole-pkg
deb-uconsole-pkg: $(BUILD)/qso-zero
	$(PKG_ENV) packaging/uconsole/build-deb.sh

.PHONY: install install-service deb deb-uconsole deb-uconsole-pkg
