# (a rule for one file comes before all: below)
.DEFAULT_GOAL = all
CC = cc
# `make COV=1 coverage`: the suites built with clang's source-based
# coverage, objects and test binaries of their own (build-cov/), run, and
# what they ran reported per directory (tools/coverage.py; HTML:
# build/cov/html/). Continuous (%c): the counters live in the file from
# the start, so a process killed at the end (a helper) counts too
COV ?=
ifneq ($(COV),)
ifneq ($(SAN)$(TSAN),)
$(error COV can't be combined with SAN or TSAN)
endif
CC = clang
COV_CFLAGS = -fprofile-instr-generate -fcoverage-mapping -fprofile-continuous
export LLVM_PROFILE_FILE = $(CURDIR)/build/cov/raw/%c%p-%m.profraw
endif
# `make FUZZ=1 fuzz` (or build-fuzz/bin/fuzz-NAME): tools/fuzz/NAME.c as
# a libFuzzer binary (clang, ASan + UBSan), objects of their own
# (build-fuzz/); tools/fuzz.py builds and runs them
FUZZ ?=
ifneq ($(FUZZ),)
ifneq ($(SAN)$(TSAN)$(COV),)
$(error FUZZ can't be combined with SAN, TSAN or COV)
endif
CC = clang
FUZZ_CFLAGS = -fsanitize=fuzzer-no-link,address,undefined \
  -fno-sanitize-recover=all -fno-omit-frame-pointer
endif
# `make WIN=1`: Windows (x86-64, UCRT), cross-built: clang targeting
# mingw-w64, static, the codecs from tools/win-deps.sh's prefix; objects in
# build-win*/, the suites as .exe run under wine (a prefix of our own).
# Audio through WASAPI, MIDI through WinMM (src/io/*_win.c); the window
# Win32's (w2)
WIN ?=
PKG_CONFIG = pkg-config
ifneq ($(WIN),)
ifneq ($(SAN)$(TSAN)$(COV)$(FUZZ),)
$(error WIN can't be combined with SAN, TSAN, COV or FUZZ)
endif
CC = clang --target=x86_64-w64-mingw32
WIN_DEPS ?= $(HOME)/.cache/ctui-daw/mingw
PKG_CONFIG = PKG_CONFIG_LIBDIR=$(WIN_DEPS)/lib/pkgconfig pkg-config --static
endif
UDSP_DIR = vendor/c-µdsp
CTUI_DIR = vendor/ctui
# Steinberg's generated C API of VST3 (the helper and the test plugin only)
VST3_DIR = vendor/vst3_c_api

# -ffp-contract=off: no fused multiply-adds, so a render is the same bits
# on every build (gcc contracts in GNU mode, clang by default) -- what
# lets tests/utrk_test.c compare against utracker's renders to the bit
CFLAGS = -std=c11 -Wall -Wextra -O2 -g -ffp-contract=off -Isrc \
  -I$(UDSP_DIR)/src -I$(CTUI_DIR)/src/undo
CFLAGS += -Wstrict-prototypes -Wold-style-definition -Wpointer-arith -Wundef \
  -Walloca -Wnested-externs
ifneq ($(shell $(CC) --version 2>/dev/null | grep -c 'Free Software'),0)
CFLAGS += -Wduplicated-cond -Wduplicated-branches
endif
SNDFILE_CFLAGS := $(shell $(PKG_CONFIG) --cflags sndfile)
SNDFILE_LIBS := $(shell $(PKG_CONFIG) --libs sndfile)
ifeq ($(WIN),)
PW_CFLAGS := $(shell pkg-config --cflags libpipewire-0.3)
PW_LIBS := $(shell pkg-config --libs libpipewire-0.3)
endif
# the decoders (src/io/decode/, lifted): libFLAC, minimp3 (vendored),
# libvorbisfile / libopusfile
DECODE_CFLAGS := $(shell $(PKG_CONFIG) --cflags flac opusfile vorbisfile) \
  -Ivendor/minimp3
DECODE_LIBS := $(shell $(PKG_CONFIG) --libs flac opusfile vorbisfile)
CFLAGS += $(SNDFILE_CFLAGS) $(PW_CFLAGS) $(DECODE_CFLAGS) -pthread
LIBS = $(SNDFILE_LIBS) $(PW_LIBS) $(DECODE_LIBS) -lm -pthread $(ARCH_LDFLAGS)

# ARCH: x86-64-v3 by default (AVX2: Haswell, Zen and later), c-µdsp's
# vector paths at their widest -- the same bits as SSE2 (-ffp-contract
# =off), ~15 % less of a core. -z x86-64-v3 marks the binaries, so
# glibc's loader refuses them on an older CPU ("CPU ISA level is lower
# than required") instead of an illegal instruction mid-render (musl
# doesn't check). `make ARCH=`: the portable SSE2 build, in build*-sse2;
# any other ARCH takes a BUILD of its own
ARCH ?= -march=x86-64-v3
CFLAGS += $(ARCH)
ifeq ($(strip $(ARCH)),-march=x86-64-v3)
ifeq ($(WIN),)
ARCH_LDFLAGS = -Wl,-z,x86-64-v3
endif
endif
# Windows: stat's and lseek's 64-bit sizes; WaitOnAddress's library
# (os_win.c's futex), COM's, MMCSS's and WinMM's (src/io/*_win.c)
ifneq ($(WIN),)
CFLAGS += -D_FILE_OFFSET_BITS=64
LIBS += -static -lsynchronization -lole32 -lavrt -lwinmm
endif

# `make SAN=1 test`: ASan + UBSan, objects of their own
BUILD = build
ifneq ($(SAN),)
CFLAGS += -fsanitize=address,undefined,float-cast-overflow \
  -fno-sanitize-recover=all -fno-omit-frame-pointer
BUILD = build-san
endif
# tools/lsan.supp: the leaks that aren't ours
export LSAN_OPTIONS = suppressions=$(CURDIR)/tools/lsan.supp:print_suppressions=0

# `make TSAN=1 test`: ThreadSanitizer (the engine's two sides, the
# drivers' threads)
ifneq ($(TSAN),)
CFLAGS += -fsanitize=thread -fno-omit-frame-pointer
BUILD = build-tsan
# TSan's _exit() flushes stdio: a forked child's exit would write its
# parent's buffered lines again (tools/run_tests.sh)
export TEST_WRAP = stdbuf -oL
endif

# `make PROFILE=1`: the plan's own clock compiled in (engine/profile.h:
# every instance's process() and the plan's steps timed), objects of
# their own; `make PROFILE=1 bench` shows where a block's time goes
ifneq ($(PROFILE),)
CFLAGS += -DDAW_PROFILE
BUILD = build-prof
endif
ifneq ($(COV),)
CFLAGS += $(COV_CFLAGS)
BUILD = build-cov
endif
ifneq ($(FUZZ),)
CFLAGS += $(FUZZ_CFLAGS)
BUILD = build-fuzz
endif
ifneq ($(WIN),)
BUILD = build-win
endif
ifeq ($(strip $(ARCH)),)
BUILD := $(BUILD)-sse2
endif

# the engine (headless: no I/O, no ctui -- `make boundary`), the
# importers, the I/O, c-µdsp's DSP
ENGINE_SRC = $(wildcard src/engine/*.c src/engine/*/*.c)
IMPORT_SRC = $(wildcard src/import/*.c src/import/*/*.c)
IO_SRC = $(wildcard src/io/*.c src/io/*/*.c)
# Windows: WASAPI and WinMM (*_win.c) for PipeWire, no wine bridge, and the
# plugins' helper reached through Windows' own (vst3link_win.c)
ifneq ($(WIN),)
IO_SRC := $(filter-out src/io/pw.c src/io/pw_midi.c src/io/plugins/wine.c \
  src/io/plugins/vst3link_posix.c,$(IO_SRC))
else
IO_SRC := $(filter-out src/io/%_win.c,$(IO_SRC))
endif
UDSP_SRC = $(wildcard $(UDSP_DIR)/src/*/*.c)
# the screen's logic (keys, layout: no ctui, in the suites) and the
# screen itself (ctui: only the binary links it)
UI_SRC = $(wildcard src/ui/*.c src/ui/arrange/*.c)
SCREEN_SRC = $(wildcard src/ui/screen/*.c)
# the command line (src/cli/: main and the commands): only the binary
# links it
CLI_SRC = $(wildcard src/cli/*.c)
# the terminal under `play`: cli_tty.c POSIX's, cli_tty_win.c Windows'
ifneq ($(WIN),)
CLI_SRC := $(filter-out src/cli/cli_tty.c,$(CLI_SRC))
else
CLI_SRC := $(filter-out src/cli/%_win.c,$(CLI_SRC))
endif
CTUI_SRC = $(wildcard $(CTUI_DIR)/src/*.c $(CTUI_DIR)/src/core/*.c \
  $(CTUI_DIR)/src/widgets/*.c $(CTUI_DIR)/src/json/*.c \
  $(CTUI_DIR)/src/look/*.c $(CTUI_DIR)/src/link/*.c)
# the platform layer (src/os/): what POSIX and Windows do differently
OS_SRC = src/os/os.c $(if $(WIN),src/os/os_win.c,src/os/os_posix.c)
LIB_SRC = $(ENGINE_SRC) $(IMPORT_SRC) $(IO_SRC) $(UI_SRC) $(OS_SRC)
# Windows: not ctui-link (the Linux window host's wire), but src/win/'s
# loop wait and the hostwin that says there's no host
ifneq ($(WIN),)
CTUI_SRC := $(filter-out $(CTUI_DIR)/src/link/%.c,$(CTUI_SRC)) \
  $(CTUI_DIR)/src/win/wait.c $(CTUI_DIR)/src/win/hostwin_none.c
endif

obj = $(patsubst %.c,$(BUILD)/obj/%.o,$(subst $(UDSP_DIR)/,udsp/,$(1)))
LIB_OBJ = $(call obj,$(LIB_SRC))
# the engine's undo is ctui's (src/undo/: libc only, the one part of ctui
# src/engine/ may include)
LIB_OBJ += $(BUILD)/obj/ctui/undo/undo.o
UDSP_OBJ = $(patsubst $(UDSP_DIR)/src/%.c,$(BUILD)/obj/udsp/%.o,$(UDSP_SRC))
WINDRES = x86_64-w64-mingw32-windres -I src/os -DDAW_VERSION_NUM=$(shell \
  sed -n 's/^\#define DAW_VERSION "\([0-9]*\)\.\([0-9]*\)\.\([0-9]*\).*/\1,\2,\3,0/p' src/version.h)
# Windows: the manifest (UTF-8 as the code page, long paths) in every
# program, the suites too
ifneq ($(WIN),)
WIN_RES = $(BUILD)/obj/src/os/ctui-daw.res.o
LIB_OBJ += $(WIN_RES)
$(WIN_RES): src/os/ctui-daw.rc src/os/ctui-daw.manifest src/os/ctui-daw.ico \
  src/version.h
	@mkdir -p $(dir $@)
	$(WINDRES) -o $@ $<
endif
SCREEN_OBJ = $(call obj,$(SCREEN_SRC))
CLI_OBJ = $(call obj,$(CLI_SRC))
CTUI_OBJ = $(patsubst $(CTUI_DIR)/src/%.c,$(BUILD)/obj/ctui/%.o,$(CTUI_SRC))
CTUI_LIB = $(BUILD)/libctui.a
# the window of its own (`-w`): ctui's src/vk/host.h, src/vk/ painting
# into a Wayland window (ctui-mus's way). Built where Vulkan, glslc, xxd,
# wayland-client and its scanner and protocols, xkbcommon and fontconfig
# (the glyphs its font lacks) are; without them, or with `make HOST=`, -w
# is ctui-host's or nothing. The protocols' glue, the
# painter's shaders and its font are generated under $(BUILD)/host-gen/,
# never inside vendor/ctui; only the binary links them
# Windows (w2): src/vk/ into a Win32 window (ctui's src/win/), Vulkan's
# loader Windows' own (its headers and import library tools/win-deps.sh's)
HOST ?= auto
HOST_PKGS = vulkan wayland-client wayland-protocols xkbcommon fontconfig
ifeq ($(HOST),auto)
ifneq ($(WIN),)
HOST_OK := $(shell command -v glslc >/dev/null && command -v xxd >/dev/null && \
  test -f $(WIN_DEPS)/lib/libvulkan-1.a && echo 1)
else
HOST_OK := $(shell command -v glslc >/dev/null && \
  command -v wayland-scanner >/dev/null && command -v xxd >/dev/null && \
  pkg-config --exists $(HOST_PKGS) && echo 1)
endif
endif
ifeq ($(HOST_OK),1)
HOST_GEN = $(BUILD)/host-gen
HOST_SPV = $(HOST_GEN)/vk/shaders/cells.spv.h \
  $(HOST_GEN)/vk/shaders/cells_direct.spv.h
HOST_FONT = $(HOST_GEN)/vk/fonts/JetBrainsMono-Regular.ttf.h
ifneq ($(WIN),)
HOST_CTUI_SRC = $(addprefix $(CTUI_DIR)/src/,vk/vk.c vk/ttf.c vk/present.c \
  vk/host.c win/win32.c)
HOST_OBJ = $(patsubst $(CTUI_DIR)/src/%.c,$(BUILD)/obj/ctui/%.o,$(HOST_CTUI_SRC))
HOST_INC = -I$(HOST_GEN) -I$(HOST_GEN)/vk -isystem $(WIN_DEPS)/include
# Vulkan's DLL loaded at its first call: a machine without one still runs
# the command line, and the screen says what's missing
VULKAN_DELAY = $(BUILD)/libvulkan-delay.a
$(VULKAN_DELAY): $(wildcard $(WIN_DEPS)/src/Vulkan-Loader-*/loader/vulkan-1.def)
	@mkdir -p $(dir $@)
	x86_64-w64-mingw32-dlltool -D vulkan-1.dll -d $< -y $@
HOST_LIBS = $(VULKAN_DELAY) -ldelayimp -lgdi32
else
WL_PROTOCOLS := $(shell pkg-config --variable=pkgdatadir wayland-protocols)
HOST_XML = $(addprefix $(WL_PROTOCOLS)/,stable/xdg-shell/xdg-shell.xml \
  stable/viewporter/viewporter.xml staging/fractional-scale/fractional-scale-v1.xml \
  staging/cursor-shape/cursor-shape-v1.xml stable/tablet/tablet-v2.xml \
  stable/presentation-time/presentation-time.xml \
  unstable/xdg-decoration/xdg-decoration-unstable-v1.xml)
HOST_NAMES = $(basename $(notdir $(HOST_XML)))
HOST_H = $(patsubst %,$(HOST_GEN)/%-client-protocol.h,$(HOST_NAMES))
HOST_PROTO_C = $(patsubst %,$(HOST_GEN)/%-protocol.c,$(HOST_NAMES))
HOST_CTUI_SRC = $(addprefix $(CTUI_DIR)/src/,vk/vk.c vk/ttf.c vk/present.c \
  vk/host.c wl/wl.c wl/dnd.c)
HOST_OBJ = $(patsubst $(CTUI_DIR)/src/%.c,$(BUILD)/obj/ctui/%.o,$(HOST_CTUI_SRC)) \
  $(patsubst $(HOST_GEN)/%.c,$(BUILD)/obj/host-gen/%.o,$(HOST_PROTO_C))
HOST_INC = -I$(HOST_GEN) -I$(HOST_GEN)/vk \
  $(shell pkg-config --cflags vulkan wayland-client xkbcommon fontconfig)
HOST_LIBS = $(shell pkg-config --libs vulkan wayland-client xkbcommon fontconfig)
endif
# screen.c opens the window when it's built in
HOST_SCREEN_CFLAGS = -DDAW_OWN_WINDOW $(HOST_INC)
endif
# ctui's headers for the screen, ctui's own sources and the presets (its
# JSON) only
SCREEN_CFLAGS = -I$(CTUI_DIR)/src

TESTS = $(patsubst tests/%.c,%,$(wildcard tests/*_test.c))
# Windows: the suites are .exe (the linker names them so), run under wine
# in a prefix of our own; driver_test.c is PipeWire's (Windows':
# wasapi_test.c)
EXE = $(if $(WIN),.exe)
ifneq ($(WIN),)
TESTS := $(filter-out driver_test,$(TESTS))
else
TESTS := $(filter-out wasapi_test,$(TESTS))
endif
ifneq ($(WIN),)
# (no debugger: a crash ends the suite instead of waiting in winedbg)
export TEST_WRAP = env WINEPREFIX=$(or $(WINHOST_PREFIX),$(HOME)/.cache/ctui-daw/winhost) \
  WINEDEBUG=-all WINEDLLOVERRIDES=winedbg.exe=d wine
endif

# ctui-daw-vst3, the process a VST3 plugin lives in (src/vst3/: the only
# code that includes the VST3 header or loads a plugin), over ctui's JSON
# (Windows: what the suites scan with in their own process; the helper's
# built below, WIN_HELPER_SRC)
ifneq ($(WIN),)
VST3_SRC = $(addprefix src/vst3/,scan.c host.c lists.c instance.c module_win.c)
else
VST3_SRC = $(filter-out src/vst3/main.c src/vst3/%_win.c,$(wildcard src/vst3/*.c))
endif
VST3_OBJ = $(call obj,$(VST3_SRC))
VST3_CFLAGS = -isystem $(VST3_DIR) $(SCREEN_CFLAGS)
OS_OBJ = $(call obj,$(OS_SRC))
HELPER_OBJ = $(BUILD)/obj/src/vst3/main.o $(VST3_OBJ) $(OS_OBJ) \
  $(BUILD)/obj/src/io/plugins/vst3_bundle.o $(BUILD)/obj/src/io/plugins/wine.o \
  $(BUILD)/obj/src/engine/bridge.o

ifneq ($(WIN),)
# Windows: the command line and the screen in a window of its own, and the
# plugins' helper, the one the wine bridge uses too (below)
all: ctui-daw.exe ctui-daw-vst3.exe
WIN_OBJ = $(CLI_OBJ) $(LIB_OBJ) $(SCREEN_OBJ) $(CTUI_OBJ) $(UDSP_OBJ) $(HOST_OBJ)
ctui-daw.exe: $(WIN_OBJ) $(VULKAN_DELAY)
	$(CC) $(CFLAGS) -o $@ $(WIN_OBJ) $(LIBS) $(HOST_LIBS)
# the same as a windowed program: no console opens with it (cli_gui_win.c).
# The package's ctui-daw.exe; the one above is its ctui-daw.com
$(BUILD)/bin/ctui-daw-gui.exe: $(WIN_OBJ) $(VULKAN_DELAY)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -mwindows -o $@ $(WIN_OBJ) $(LIBS) $(HOST_LIBS)
# the zip for Windows, of what's in the tree
dist-win: ctui-daw.exe $(BUILD)/bin/ctui-daw-gui.exe ctui-daw-vst3.exe
	tools/dist-win.sh $(BUILD)/bin/ctui-daw-gui.exe
else
all: ctui-daw ctui-daw-vst3
endif

# ./ctui-daw is one file whichever flavour links it (ARCH=, SAN=1, TSAN=1...,
# objects in BUILD): a change of flavour relinks it, else make sees it newer
# than the other flavour's objects and leaves the last one there
FLAVOUR = build/.flavour
$(FLAVOUR): FORCE
	@mkdir -p build
	@[ "$$(cat $@ 2>/dev/null)" = "$(BUILD)" ] || echo "$(BUILD)" > $@

ctui-daw: $(FLAVOUR) $(CLI_OBJ) $(LIB_OBJ) $(SCREEN_OBJ) $(CTUI_OBJ) \
  $(UDSP_OBJ) $(HOST_OBJ)
	$(CC) $(CFLAGS) -o $@ $(filter-out $(FLAVOUR),$^) $(LIBS) $(HOST_LIBS)

ctui-daw-vst3: $(FLAVOUR) $(HELPER_OBJ) $(CTUI_LIB)
	$(CC) $(CFLAGS) -o $@ $(filter-out $(FLAVOUR),$^) -ldl -lxcb -pthread \
	  $(ARCH_LDFLAGS)
# the suites' own, built as theirs (SAN, TSAN)
$(BUILD)/bin/ctui-daw-vst3: $(HELPER_OBJ) $(CTUI_LIB)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -o $@ $^ -ldl -lxcb -pthread $(ARCH_LDFLAGS)

$(BUILD)/obj/src/vst3/%.o: src/vst3/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(VST3_CFLAGS) -MMD -MP -c -o $@ $<

$(BUILD)/obj/src/ui/screen/%.o: src/ui/screen/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(SCREEN_CFLAGS) $(HOST_SCREEN_CFLAGS) -MMD -MP -c -o $@ $<

# the importers over ctui's JSON, XML and inflate: presets, the project
# file, .dawproject (a zip), Kilohearts' states (a zip of JSON),
# iZotope's (zlib, JSON: the Imagers', Ozone 11's)
JSON_OBJ = $(call obj,src/import/preset.c src/import/devjson.c \
  src/import/autosave.c src/import/project.c src/import/project_files.c src/import/project_import.c \
  src/import/project_outline.c src/import/library.c src/import/library_vary.c \
  src/import/project_write.c \
  src/import/zip.c \
  src/import/pack.c \
  $(wildcard src/import/dawproject/*.c) \
  src/import/khs/khs.c src/import/khs/khs_build.c \
  src/import/khs/khs_racks.c src/import/flp/flp_khs.c \
  src/import/flp/flp_imager.c src/import/flp/flp_ozone.c \
  src/import/flp/flp_serumfx.c)
$(JSON_OBJ): $(BUILD)/obj/src/import/%.o: src/import/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(SCREEN_CFLAGS) -MMD -MP -c -o $@ $<

# the VST3 scans and their cache, the live pool's hint, the config file,
# in ctui's JSON too
$(BUILD)/obj/src/io/plugins/vst3scan.o $(BUILD)/obj/src/io/livehint.o \
  $(BUILD)/obj/src/io/config.o: \
  $(BUILD)/obj/src/io/%.o: src/io/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(SCREEN_CFLAGS) -MMD -MP -c -o $@ $<

# the themes' files, config.json's keys and the recent projects, in ctui's
# JSON
$(BUILD)/obj/src/ui/theme.o $(BUILD)/obj/src/ui/actions.o \
  $(BUILD)/obj/src/ui/recent.o: \
  $(BUILD)/obj/src/ui/%.o: src/ui/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(SCREEN_CFLAGS) -MMD -MP -c -o $@ $<

# the device views' pen over ctui's pixel primitives (look/paint.h:
# an RGBA buffer, no terminal -- still headless, in the suites)
PAINT_OBJ = $(call obj,src/ui/pen.c)
$(PAINT_OBJ): $(BUILD)/obj/src/ui/%.o: src/ui/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(SCREEN_CFLAGS) -MMD -MP -c -o $@ $<

$(CLI_OBJ): $(BUILD)/obj/src/cli/%.o: src/cli/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -MMD -MP -c -o $@ $<

$(BUILD)/obj/src/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -MMD -MP -c -o $@ $<

# ctui's sources at its own warnings: a vendored library, not ours to
# hold to the stricter set
$(BUILD)/obj/ctui/%.o: $(CTUI_DIR)/src/%.c
	@mkdir -p $(dir $@)
	$(CC) -std=c11 -O2 -g $(ARCH) $(filter -fsanitize%,$(CFLAGS)) \
	  -fno-omit-frame-pointer -I$(CTUI_DIR)/src $(CTUI_HOST_INC) -MMD -MP -c -o $@ $<

ifeq ($(HOST_OK),1)
# the window's half of ctui, over the generated glue
$(HOST_OBJ): CTUI_HOST_INC = $(HOST_INC)
$(BUILD)/obj/ctui/wl/wl.o $(BUILD)/obj/ctui/wl/dnd.o: $(HOST_H)
$(BUILD)/obj/ctui/vk/vk.o: $(HOST_SPV) $(HOST_FONT)
$(BUILD)/obj/src/ui/screen/screen.o: $(HOST_H)
$(BUILD)/obj/host-gen/%.o: $(HOST_GEN)/%.c
	@mkdir -p $(dir $@)
	$(CC) -std=c11 -O2 -g $(ARCH) $(filter -fsanitize%,$(CFLAGS)) \
	  -fno-omit-frame-pointer $(HOST_INC) -c -o $@ $<
vpath %.xml $(sort $(dir $(HOST_XML)))
$(HOST_GEN)/%-client-protocol.h: %.xml
	@mkdir -p $(dir $@)
	wayland-scanner client-header $< $@
$(HOST_GEN)/%-protocol.c: %.xml
	@mkdir -p $(dir $@)
	wayland-scanner private-code $< $@
$(HOST_GEN)/vk/shaders/cells.spv.h: $(CTUI_DIR)/src/vk/shaders/cells.comp
	@mkdir -p $(dir $@)
	glslc --target-env=vulkan1.0 -O -mfmt=c -o $@ $<
$(HOST_GEN)/vk/shaders/cells_direct.spv.h: $(CTUI_DIR)/src/vk/shaders/cells.comp
	@mkdir -p $(dir $@)
	glslc --target-env=vulkan1.0 -O -mfmt=c -DDIRECT -o $@ $<
$(HOST_FONT): $(CTUI_DIR)/src/vk/fonts/JetBrainsMono-Regular.ttf
	@mkdir -p $(dir $@)
	xxd -i -n ctui_vk_font_ttf $< | sed 's/^unsigned/static const unsigned/' > $@
.SECONDARY: $(HOST_PROTO_C)
endif

$(BUILD)/obj/udsp/%.o: $(UDSP_DIR)/src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -MMD -MP -c -o $@ $<

# the suites link tests/rt_guard.c and wrap the allocator and the
# mutexes: under rt_guard, the realtime side calling any of them counts
# as a violation (tests/rt_guard.h)
RT_WRAP = -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free \
  -Wl,--wrap=pthread_mutex_lock
ifneq ($(WIN),)
RT_WRAP += -Wl,--wrap=_aligned_malloc,--wrap=_aligned_free
else
RT_WRAP += -Wl,--wrap=aligned_alloc,--wrap=posix_memalign
endif

$(BUILD)/test/%$(EXE): tests/%.c tests/daw_test.h tests/rt_guard.c $(LIB_OBJ) \
  $(UDSP_OBJ) $(CTUI_LIB)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Itests -o $@ $< tests/rt_guard.c $(LIB_OBJ) $(UDSP_OBJ) \
	  $(CTUI_LIB) $(RT_WRAP) $(LIBS)
# the suites' VST3 plugin (tests/vst3/plugin.c) as bundles: itself, and
# one crashing and one hanging as they're scanned
ifneq ($(WIN),)
VST3_ARCH = x86_64-win
VST3_EXT = vst3
VST3_LDFLAGS = -static -luser32
VST3_HELPER = $(BUILD)/bin/ctui-daw-vst3.exe
$(VST3_HELPER): build/winhost/ctui-daw-vst3.exe
	@mkdir -p $(dir $@)
	cp $< $@
else
VST3_ARCH = $(shell uname -m)-linux
VST3_EXT = so
VST3_LDFLAGS = -fPIC
VST3_HELPER = $(BUILD)/bin/ctui-daw-vst3
endif
VST3_TEST = $(BUILD)/test/vst3
VST3_BUNDLES = $(foreach b,test crash hang,\
  $(VST3_TEST)/ctui-daw-$(b).vst3/Contents/$(VST3_ARCH)/ctui-daw-$(b).$(VST3_EXT))
$(VST3_TEST)/ctui-daw-test.vst3/%.$(VST3_EXT): VARIANT =
$(VST3_TEST)/ctui-daw-crash.vst3/%.$(VST3_EXT): VARIANT = -DDAW_TEST_PLUGIN_CRASH
$(VST3_TEST)/ctui-daw-hang.vst3/%.$(VST3_EXT): VARIANT = -DDAW_TEST_PLUGIN_HANG
$(VST3_BUNDLES): tests/vst3/plugin.c
	@mkdir -p $(dir $@)
	$(CC) -std=c11 -Wall -Wextra -O2 -g -shared $(VARIANT) \
	  -isystem $(VST3_DIR) -o $@ $< $(VST3_LDFLAGS) -lm
# the suites over the plugin: its bundles and the helper built first
VST3_SUITES = $(patsubst %,$(BUILD)/test/%$(EXE),vst3_test bridge_test \
  plugins_test)
$(VST3_SUITES): $(BUILD)/test/%$(EXE): tests/%.c tests/daw_test.h \
  tests/test_proc.h tests/rt_guard.c \
  $(LIB_OBJ) $(VST3_OBJ) $(UDSP_OBJ) $(CTUI_LIB) $(VST3_BUNDLES) \
  $(VST3_HELPER)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(VST3_CFLAGS) -Itests -DVST3_TEST='"../$(VST3_TEST)"' \
	  -DVST3_HELPER='"../$(VST3_HELPER)"' -o $@ $< \
	  tests/rt_guard.c $(LIB_OBJ) $(VST3_OBJ) $(UDSP_OBJ) $(CTUI_LIB) \
	  $(RT_WRAP) $(LIBS) $(if $(WIN),,-ldl -lxcb)

# its zips are made with ctui's deflate (tests/zip_write.h)
ZIP_SUITES = $(patsubst %,$(BUILD)/test/%$(EXE),dawproject_test plugins_test \
  flp_test khs_test)
$(ZIP_SUITES): CFLAGS += $(SCREEN_CFLAGS)
$(ZIP_SUITES): tests/zip_write.h
# the config file's suite reads it with ctui's JSON
$(BUILD)/test/config_test$(EXE) $(BUILD)/test/theme_test$(EXE) \
  $(BUILD)/test/actions_test$(EXE) $(BUILD)/test/recent_test$(EXE): \
  CFLAGS += $(SCREEN_CFLAGS)

# ctui as an archive for the suites: the presets' JSON (src/import/
# preset.c) pulls in only what it needs
$(CTUI_LIB): $(CTUI_OBJ)
	rm -f $@
	ar rcs $@ $^

# T=NAME: only the suites whose name has NAME in it. Side by side, a line
# each, a failed one's whole output (tools/run_tests.sh); every suite's
# output in build/test-out/. TEST_JOBS=1: one after the other
TEST_RUN = $(addprefix $(BUILD)/test/,$(addsuffix $(EXE),$(if $(T),$(foreach t,$(TESTS),\
  $(if $(findstring $(T),$(t)),$(t))),$(TESTS))))
TEST_JOBS ?= $(shell nproc)
test: boundary $(TEST_RUN)
	@tools/run_tests.sh $(TEST_JOBS) $(TEST_RUN)

# before a commit, in one word: the suites under ASan+UBSan, then under
# TSan, then the SSE2 build's and clang's (the same bits as the default
# x86-64-v3 gcc build: CLAUDE.md "Bits"), then the plain build and its
# suites (so ./ctui-daw isn't left sanitized), then lint
check:
	$(MAKE) --no-print-directory -j$(shell nproc) SAN=1 TSAN= test
	$(MAKE) --no-print-directory -j$(shell nproc) SAN= TSAN=1 test
	$(MAKE) --no-print-directory -j$(shell nproc) SAN= TSAN= ARCH= test
	$(MAKE) --no-print-directory -j$(shell nproc) SAN= TSAN= CC=clang \
	  BUILD=build-clang test
	$(MAKE) --no-print-directory -j$(shell nproc) SAN= TSAN= all test
	$(MAKE) --no-print-directory SAN= TSAN= lint
	$(MAKE) --no-print-directory SAN= TSAN= docs-check

# the engine does no I/O and knows no screen (snprintf for its errors
# is all it takes from stdio); an X_internal.h (a split file's shared
# state, CLAUDE.md "Files") is included only beside it
boundary:
	@! grep -rnE --include='*.[ch]' '#include *[<"](sndfile|ctui|pipewire|spa/)' src/engine \
	  || { echo "src/engine/ includes I/O or ctui"; exit 1; }
	@! grep -nE '#include *[<"](ctui|core/|look/|widgets/)' src/ui/*.[ch] src/ui/arrange/*.[ch] \
	  | grep -v '^src/ui/pen.c:[0-9]*:#include "look/paint.h"' \
	  || { echo "src/ui/ (the screen's logic) includes ctui (bar pen.c's look/paint.h)"; exit 1; }
	@! grep -rnE --include='*.[ch]' '#include *"os/' src/engine | grep -v '"os/thread.h"' \
	  || { echo "src/engine/ may include os/thread.h only (no files)"; exit 1; }
	@! grep -rlE --include='*.[ch]' '#include *<windows\.h>' src \
	  | grep -vE '^src/os/os_win\.c$$|^src/(vst3|io|io/plugins|cli)/[a-z_0-9]+_win\.c$$|^src/io/wasapi_internal\.h$$' \
	  || { echo "windows.h only in a _win.c file (its names clash with ours)"; exit 1; }
	@! grep -rlE --include='*.[ch]' --exclude-dir=vst3 '#include *[<"](vst3_c_api|vst3/)' src \
	  || { echo "only src/vst3/ (the helper) may include VST3"; exit 1; }
	@for f in $$(grep -rlE '#include "[a-z_/]+_internal\.h"' src tests tools); do \
	  for h in $$(grep -oE '[a-z_]+_internal\.h' $$f); do \
	    [ -f $$(dirname $$f)/$$h ] || { echo "$$f: $$h is another \
	directory's (a split file's shared state stays in its directory)"; \
	    exit 1; }; \
	  done; \
	done

# ctui's style (.clang-format): `make format` rewrites our sources in
# place, lint fails on one that isn't (the lifted code keeps its own:
# src/import/utrk/'s utracker files, src/io/decode/'s lifted decoders)
FMT_SRC = $(wildcard src/cli/*.[ch] src/os/*.[ch] src/engine/*.[ch] src/engine/*/*.[ch] \
  src/import/*.[ch] $(patsubst %,src/import/%/*.[ch],flp khs dawproject sfz smf) \
  src/io/*.[ch] src/io/plugins/*.[ch] src/ui/*.[ch] src/ui/*/*.[ch] src/vst3/*.[ch] \
  src/import/utrk/fx_names.c tests/*.[ch] tests/vst3/*.c tools/*.c \
  tools/fuzz/*.c)
format:
	clang-format -i $(FMT_SRC)

# the fuzzers: each harness (tools/fuzz/NAME.c) linked with the whole
# library -- the engine, the importers, the I/O, ctui -- so a parser is
# fuzzed as the app builds it. tools/fuzz.py builds (FUZZ=1) and runs
# them: the corpora and crashes live in ~/.cache/ctui-daw/fuzz/. The
# harnesses also build in a plain build, for lint
FUZZ_SRC = $(wildcard tools/fuzz/*.c)
FUZZ_BIN = $(patsubst tools/fuzz/%.c,$(BUILD)/bin/fuzz-%,$(FUZZ_SRC))
$(BUILD)/obj/tools/fuzz/%.o: tools/fuzz/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(SCREEN_CFLAGS) -MMD -MP -c -o $@ $<
$(BUILD)/bin/fuzz-%: $(BUILD)/obj/tools/fuzz/%.o $(LIB_OBJ) $(UDSP_OBJ) \
  $(CTUI_LIB)
	@[ -n "$(FUZZ)" ] || { echo "fuzzers build with FUZZ=1"; exit 1; }
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -fsanitize=fuzzer -o $@ $^ $(LIBS)
fuzz: $(FUZZ_BIN)

# the screens as text (tools/screens.c, run by tools/screens.py) on
# vendor/ctui's pty harness (its tools/harness/), linked with ctui only
HARNESS_SRC = $(wildcard $(CTUI_DIR)/tools/harness/*.c)
$(BUILD)/bin/screens: tools/screens.c $(HARNESS_SRC) $(CTUI_LIB)
	@mkdir -p $(dir $@)
	$(CC) -std=c11 -Wall -Wextra -O2 -g -I$(CTUI_DIR)/tools -I$(CTUI_DIR)/src \
	  -o $@ tools/screens.c $(HARNESS_SRC) $(CTUI_LIB) -lm
screens: $(BUILD)/bin/screens

# real-sized projects made up for measuring the engine (tools/genproj.c):
# `$(BUILD)/bin/genproj DIR [dubstep|house|dnb]`
$(BUILD)/bin/genproj: tools/genproj.c $(LIB_OBJ) $(UDSP_OBJ) $(CTUI_LIB)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -o $@ $< $(LIB_OBJ) $(UDSP_OBJ) $(CTUI_LIB) $(LIBS)
# a project's render timed a quantum at a time (tools/dawbench.c):
# `$(BUILD)/bin/dawbench PROJECT... [--block N] [--runs N]`
$(BUILD)/bin/dawbench: tools/dawbench.c $(LIB_OBJ) $(UDSP_OBJ) $(CTUI_LIB)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -o $@ $< $(LIB_OBJ) $(UDSP_OBJ) $(CTUI_LIB) $(LIBS)
# a heavy dynamics chain's dirt measured (tools/dirt.c, notes/dirt.md):
# `$(BUILD)/bin/dirt [e1..e5]... [--csv FILE]`
$(BUILD)/bin/dirt: tools/dirt.c $(LIB_OBJ) $(UDSP_OBJ) $(CTUI_LIB)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -o $@ $< $(LIB_OBJ) $(UDSP_OBJ) $(CTUI_LIB) $(LIBS)
dirt: $(BUILD)/bin/dirt
genproj: $(BUILD)/bin/genproj $(BUILD)/bin/dawbench
# the baseline: the three made-up projects made again (the same bytes)
# and rendered a quantum at a time (BLOCK, default 256)
BENCH_DIR = $(BUILD)/bench
bench: genproj
	$(BUILD)/bin/genproj $(BENCH_DIR) >/dev/null
	$(BUILD)/bin/dawbench $(BENCH_DIR)/dubstep $(BENCH_DIR)/house \
	  $(BENCH_DIR)/dnb --block $(or $(BLOCK),256)

# the plugins' editors, on an X server of the suites' own (WIN=1: the
# Windows helper's windows, under wine there)
test-x: $(addprefix $(BUILD)/test/,$(addsuffix $(EXE),$(TESTS)))
	tools/x-private.sh $(MAKE) WIN=$(WIN) test T=bridge

# the PipeWire cases, against a PipeWire of the test's own
test-pw: $(addprefix $(BUILD)/test/,$(TESTS))
	tools/pw-private.sh $(MAKE) test T=driver

# the WASAPI driver and WinMM under wine (`make WIN=1 test-wasapi`), on a
# PipeWire, its Pulse server and a session manager of their own
test-wasapi: $(addprefix $(BUILD)/test/,$(addsuffix $(EXE),$(TESTS)))
	tools/pulse-private.sh $(MAKE) WIN=1 test T=wasapi

# Windows plugins measured under wine (tools/winhost/:
# notes/vst-replace.md): the VST3 and VST2 hosts and the suites' plugin
# as a Windows DLL, built with mingw; test-wine runs the host on that plugin
# in a scratch prefix (tools/winhost/check.sh)
WIN_CC = x86_64-w64-mingw32-gcc
WIN_FLAGS = -std=c11 -Wall -Wextra -O2 -g -static -isystem $(VST3_DIR)
WIN_OUT = build/winhost
winhost: $(WIN_OUT)/vst3host.exe $(WIN_OUT)/vst2host.exe \
  $(WIN_OUT)/ctui-daw-test.vst3 ctui-daw-vst3.exe
$(WIN_OUT)/vst2host.exe: tools/winhost/vst2host.c
	@mkdir -p $(dir $@)
	$(WIN_CC) $(WIN_FLAGS) -o $@ $<
$(WIN_OUT)/vst3host.exe: tools/winhost/vst3host.c src/vst3/host.c \
  src/vst3/lists.c src/vst3/instance.c src/io/plugins/vstpreset.c $(wildcard src/vst3/*.h)
	@mkdir -p $(dir $@)
	$(WIN_CC) $(WIN_FLAGS) -Isrc -o $@ $(filter %.c,$^) -lpsapi -lm
# the plugin helper for Windows plugins (io/plugins/wine.h: the bridge under wine)
WIN_HELPER_SRC = src/vst3/main_win.c src/vst3/hosting_win.c \
  src/vst3/editor_win.c \
  src/vst3/module_win.c src/vst3/hostcore.c src/vst3/scan.c src/vst3/host.c \
  src/vst3/lists.c src/vst3/instance.c src/engine/bridge.c \
  tools/winhost/json_lite.c
$(WIN_OUT)/ctui-daw-vst3.exe: $(WIN_HELPER_SRC) $(wildcard src/vst3/*.h) \
  tools/winhost/inc/json/json.h $(WIN_OUT)/manifest.o
	@mkdir -p $(dir $@)
	$(WIN_CC) $(WIN_FLAGS) -pthread -Itools/winhost/inc -Isrc \
	  -I$(CTUI_DIR)/src -o $@ $(WIN_HELPER_SRC) $(WIN_OUT)/manifest.o \
	  -lole32 -lavrt -lgdi32
# UTF-8 as its code page, as ctui-daw.exe's: a bundle's path comes in it
$(WIN_OUT)/manifest.o: src/os/ctui-daw.rc src/os/ctui-daw.manifest \
  src/os/ctui-daw.ico src/version.h
	@mkdir -p $(dir $@)
	$(WINDRES) -o $@ $<
# beside ctui-daw, where io/plugins/wine.c looks for it
ctui-daw-vst3.exe: $(WIN_OUT)/ctui-daw-vst3.exe
	cp $< $@
$(WIN_OUT)/ctui-daw-test.vst3: tests/vst3/plugin.c
	@mkdir -p $(dir $@)
	$(WIN_CC) $(WIN_FLAGS) -shared -o $@ $< -lm
# then the bridge's cases on that plugin through the helper under wine
# (io/plugins/wine.h), in the same prefix
WIN_PREFIX = $(or $(WINHOST_PREFIX),$(HOME)/.cache/ctui-daw/winhost)
test-wine: winhost $(BUILD)/test/bridge_test $(BUILD)/bin/ctui-daw-vst3
	tools/winhost/check.sh $(WIN_OUT)
	cd tests && DAW_TEST_WINE=$(abspath $(WIN_OUT))/ctui-daw-test.vst3 \
	  CTUI_DAW_WINE=$(WIN_PREFIX) \
	  CTUI_DAW_VST3_EXE=$(abspath $(WIN_OUT))/ctui-daw-vst3.exe \
	  ../$(BUILD)/test/bridge_test

# the suites' coverage (COV=1 above): T=NAME narrows the run (the report
# then shows what those suites reach); `tools/coverage.py --help` for
# more. The app itself is built (its objects are the report's map of
# src/ui/screen/) but nothing here runs it: SCREENS=1 also plays the
# screens (tools/screens.c) with the instrumented binary
coverage: ctui-daw $(TEST_RUN) $(if $(SCREENS),$(BUILD)/bin/screens)
	@[ -n "$(COV)" ] || { echo "coverage builds with COV=1"; exit 1; }
	rm -rf build/cov/raw
	$(if $(SCREENS),@mkdir -p build/cov/screens)
	-@tools/run_tests.sh $(TEST_JOBS) $(TEST_RUN) | tail -n 1
	$(if $(SCREENS),-$(BUILD)/bin/screens -o build/cov/screens ./ctui-daw)
	tools/coverage.py --html $(TEST_RUN) $(BUILD)/bin/ctui-daw-vst3 ./ctui-daw

# clang's warnings and static analyzer, clang-tidy and cppcheck over our
# sources (not vendor/), against tools/lint-baseline.txt: only new
# findings fail (tools/lint.py --help). Its compilation database is
# build/lint/'s, made from this Makefile's own compile lines; `make
# compile_commands.json` copies it to the top for clangd
LINT_BIN = ctui-daw $(BUILD)/bin/ctui-daw-vst3 \
  $(patsubst tools/fuzz/%.c,$(BUILD)/obj/tools/fuzz/%.o,$(FUZZ_SRC)) $(addprefix $(BUILD)/test/,$(TESTS)) \
  $(BUILD)/bin/screens $(BUILD)/bin/genproj $(BUILD)/bin/dawbench $(BUILD)/bin/dirt
build/lint/compile_commands.json: Makefile tools/lint.py $(wildcard src src/*/ src/*/*/ tests tests/vst3 tools tools/fuzz)
	@mkdir -p $(dir $@)
	$(MAKE) --no-print-directory -nB SAN= TSAN= PROFILE= $(LINT_BIN) | \
	  tools/lint.py compdb --cc '$(CC)' > $@.tmp && mv $@.tmp $@

lint: build/lint/compile_commands.json
	tools/lint.py
	@if command -v clang-format >/dev/null; then \
	  clang-format --dry-run -Werror $(FMT_SRC) && echo "clang-format: clean"; \
	else echo "clang-format: not installed, skipped"; fi
	@if command -v ruff >/dev/null; then \
	  ruff check --quiet $(PY_SRC) && echo "ruff: clean"; \
	else echo "ruff: not installed, skipped"; fi
	@if command -v shellcheck >/dev/null; then \
	  shellcheck -S warning $(SH_SRC) && echo "shellcheck: clean"; \
	else echo "shellcheck: not installed, skipped"; fi

# the tools' other languages: Python (ruff, ruff.toml),
# POSIX sh (shellcheck); each skipped when not installed
SCRIPTS = $(filter-out %.c %.h %.md %.txt %.json %.supp %.conf,\
  $(shell git ls-files -co --exclude-standard tools 2>/dev/null | grep -v /seeds/))
# a script's language by its first line
shebang = $(shell awk 'FNR == 1 && /^\#!$(1)/ { print FILENAME } { nextfile }' \
  $(SCRIPTS) 2>/dev/null)
PY_SRC = $(sort $(filter %.py,$(SCRIPTS)) $(call shebang,\/usr\/bin\/env python3))
SH_SRC = $(call shebang,\/bin\/(ba)?sh)

compile_commands.json: build/lint/compile_commands.json
	cp $< $@

# `make install [PREFIX=/usr/local] [DESTDIR=]`: the binary in bin/, the
# helper in lib/ctui-daw/, the presets in share/ctui-daw/ (src/io/installed.h
# finds them from the binary); not while `make check` runs, it relinks them
PREFIX ?= /usr/local
install: all
	install -Dm755 ctui-daw $(DESTDIR)$(PREFIX)/bin/ctui-daw
	install -Dm755 ctui-daw-vst3 $(DESTDIR)$(PREFIX)/lib/ctui-daw/ctui-daw-vst3
	if [ -f ctui-daw-vst3.exe ]; then install -Dm755 ctui-daw-vst3.exe \
	  $(DESTDIR)$(PREFIX)/lib/ctui-daw/ctui-daw-vst3.exe; fi
	mkdir -p $(DESTDIR)$(PREFIX)/share/ctui-daw
	cp -R presets $(DESTDIR)$(PREFIX)/share/ctui-daw/
	install -Dm644 LICENSE $(DESTDIR)$(PREFIX)/share/doc/ctui-daw/LICENSE
	install -Dm644 README.md $(DESTDIR)$(PREFIX)/share/doc/ctui-daw/README.md
	install -Dm644 CHANGELOG.md $(DESTDIR)$(PREFIX)/share/doc/ctui-daw/CHANGELOG.md
	install -Dm644 -t $(DESTDIR)$(PREFIX)/share/doc/ctui-daw/docs docs/*.md
	install -Dm644 -t $(DESTDIR)$(PREFIX)/share/doc/ctui-daw/docs/images \
	  docs/images/*.png
	install -Dm644 docs/ctui-daw.1 $(DESTDIR)$(PREFIX)/share/man/man1/ctui-daw.1

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/ctui-daw
	rm -rf $(DESTDIR)$(PREFIX)/lib/ctui-daw $(DESTDIR)$(PREFIX)/share/ctui-daw \
	  $(DESTDIR)$(PREFIX)/share/doc/ctui-daw \
	  $(DESTDIR)$(PREFIX)/share/man/man1/ctui-daw.1

# `make docs`: what's generated in docs/ (keys from help.c and actions.c, the devices'
# tables from their types); `make check` fails on a page out of date
docs: all
	tools/gen_keys.py
	tools/gen_devices.py --build $(BUILD)

docs-check: all
	tools/gen_keys.py --check
	tools/gen_devices.py --check --build $(BUILD)

# `make dist`: the release's source, submodules in it (GitHub's own archives
# leave them out)
dist:
	tools/dist.sh

clean:
	rm -rf build build-* ctui-daw ctui-daw-vst3 ctui-daw.exe ctui-daw-vst3.exe \
	  compile_commands.json

-include $(shell find $(BUILD) -name '*.d' 2>/dev/null)

FORCE:

.PHONY: FORCE docs docs-check install uninstall dist dist-win fuzz all test test-pw test-wasapi test-wine test-x dirt winhost boundary format clean screens check lint coverage \
	genproj bench
