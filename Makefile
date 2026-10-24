CC = cc
UDSP_DIR = vendor/c-µdsp
CTUI_DIR = vendor/ctui
# Steinberg's generated C API of VST3 (the helper and the test plugin only)
VST3_DIR = vendor/vst3_c_api

# -ffp-contract=off: no fused multiply-adds, so a render is the same bits
# on every build (gcc contracts in GNU mode, clang by default) -- what
# lets tests/utrk_test.c compare against µOS's renders to the bit
CFLAGS = -std=c11 -Wall -Wextra -O2 -g -ffp-contract=off -Isrc \
  -I$(UDSP_DIR)/src
CFLAGS += -Wstrict-prototypes -Wold-style-definition -Wpointer-arith -Wundef \
  -Walloca -Wnested-externs
ifneq ($(shell $(CC) --version 2>/dev/null | grep -c 'Free Software'),0)
CFLAGS += -Wduplicated-cond -Wduplicated-branches
endif
SNDFILE_CFLAGS := $(shell pkg-config --cflags sndfile)
SNDFILE_LIBS := $(shell pkg-config --libs sndfile)
PW_CFLAGS := $(shell pkg-config --cflags libpipewire-0.3)
PW_LIBS := $(shell pkg-config --libs libpipewire-0.3)
# the decoders (src/io/decode/, ctui-mus's): libFLAC, minimp3 (vendored),
# libvorbisfile / libopusfile
DECODE_CFLAGS := $(shell pkg-config --cflags flac opusfile vorbisfile) \
  -Ivendor/minimp3
DECODE_LIBS := $(shell pkg-config --libs flac opusfile vorbisfile)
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
ARCH_LDFLAGS = -Wl,-z,x86-64-v3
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
endif

# `make PROFILE=1`: the plan's own clock compiled in (engine/profile.h:
# every instance's process() and the plan's steps timed), objects of
# their own; `make PROFILE=1 bench` shows where a block's time goes
ifneq ($(PROFILE),)
CFLAGS += -DDAW_PROFILE
BUILD = build-prof
endif
ifeq ($(strip $(ARCH)),)
BUILD := $(BUILD)-sse2
endif

# the engine (headless: no I/O, no ctui -- `make boundary`), the
# importers, the I/O, c-µdsp's DSP
ENGINE_SRC = $(wildcard src/engine/*.c)
IMPORT_SRC = $(wildcard src/import/*.c src/import/utrk/*.c)
IO_SRC = $(wildcard src/io/*.c src/io/decode/*.c)
UDSP_SRC = $(wildcard $(UDSP_DIR)/src/*/*.c)
# the screen's logic (keys, layout: no ctui, in the suites) and the
# screen itself (ctui: only the binary links it)
UI_SRC = $(wildcard src/ui/*.c)
SCREEN_SRC = $(wildcard src/ui/screen/*.c)
CTUI_SRC = $(wildcard $(CTUI_DIR)/src/*.c $(CTUI_DIR)/src/core/*.c \
  $(CTUI_DIR)/src/widgets/*.c $(CTUI_DIR)/src/json/*.c \
  $(CTUI_DIR)/src/look/*.c)
LIB_SRC = $(ENGINE_SRC) $(IMPORT_SRC) $(IO_SRC) $(UI_SRC)

obj = $(patsubst %.c,$(BUILD)/obj/%.o,$(subst $(UDSP_DIR)/,udsp/,$(1)))
LIB_OBJ = $(call obj,$(LIB_SRC))
UDSP_OBJ = $(patsubst $(UDSP_DIR)/src/%.c,$(BUILD)/obj/udsp/%.o,$(UDSP_SRC))
SCREEN_OBJ = $(call obj,$(SCREEN_SRC))
CTUI_OBJ = $(patsubst $(CTUI_DIR)/src/%.c,$(BUILD)/obj/ctui/%.o,$(CTUI_SRC))
CTUI_LIB = $(BUILD)/libctui.a
# ctui's headers for the screen, ctui's own sources and the presets (its
# JSON) only
SCREEN_CFLAGS = -I$(CTUI_DIR)/src

TESTS = $(patsubst tests/%.c,%,$(wildcard tests/*_test.c))

# ctui-daw-vst3, the process a VST3 plugin lives in (src/vst3/: the only
# code that includes the VST3 header or loads a plugin), over ctui's JSON
VST3_SRC = $(filter-out src/vst3/main.c,$(wildcard src/vst3/*.c))
VST3_OBJ = $(call obj,$(VST3_SRC))
VST3_CFLAGS = -isystem $(VST3_DIR) $(SCREEN_CFLAGS)
HELPER_OBJ = $(BUILD)/obj/src/vst3/main.o $(VST3_OBJ) \
  $(BUILD)/obj/src/io/vst3_bundle.o $(BUILD)/obj/src/engine/bridge.o

all: ctui-daw ctui-daw-vst3

ctui-daw: $(BUILD)/obj/src/main.o $(LIB_OBJ) $(SCREEN_OBJ) $(CTUI_OBJ) \
  $(UDSP_OBJ)
	$(CC) $(CFLAGS) -o $@ $^ $(LIBS)

ctui-daw-vst3: $(HELPER_OBJ) $(CTUI_LIB)
	$(CC) $(CFLAGS) -o $@ $^ -ldl -lxcb -pthread $(ARCH_LDFLAGS)
# the suites' own, built as theirs (SAN, TSAN)
$(BUILD)/bin/ctui-daw-vst3: $(HELPER_OBJ) $(CTUI_LIB)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -o $@ $^ -ldl -lxcb -pthread $(ARCH_LDFLAGS)

$(BUILD)/obj/src/vst3/%.o: src/vst3/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(VST3_CFLAGS) -MMD -MP -c -o $@ $<

$(BUILD)/obj/src/ui/screen/%.o: src/ui/screen/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(SCREEN_CFLAGS) -MMD -MP -c -o $@ $<

# the importers over ctui's JSON, XML and inflate: presets, the project
# file, .dawproject (a zip)
JSON_OBJ = $(call obj,src/import/preset.c src/import/devjson.c \
  src/import/project.c src/import/zip.c src/import/dawproject.c \
  src/import/dawproject_file.c)
$(JSON_OBJ): $(BUILD)/obj/src/import/%.o: src/import/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(SCREEN_CFLAGS) -MMD -MP -c -o $@ $<

# the VST3 scans and their cache, the live pool's hint, in ctui's JSON
# too
$(BUILD)/obj/src/io/vst3scan.o $(BUILD)/obj/src/io/livehint.o: \
  $(BUILD)/obj/src/io/%.o: src/io/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(SCREEN_CFLAGS) -MMD -MP -c -o $@ $<

$(BUILD)/obj/src/main.o: src/main.c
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
	  -fno-omit-frame-pointer -I$(CTUI_DIR)/src -MMD -MP -c -o $@ $<

$(BUILD)/obj/udsp/%.o: $(UDSP_DIR)/src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -MMD -MP -c -o $@ $<

# the suites link tests/rt_guard.c and wrap the allocator and the
# mutexes: under rt_guard, the realtime side calling any of them counts
# as a violation (tests/rt_guard.h)
RT_WRAP = -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free \
  -Wl,--wrap=pthread_mutex_lock,--wrap=aligned_alloc,--wrap=posix_memalign

$(BUILD)/test/%: tests/%.c tests/daw_test.h tests/rt_guard.c $(LIB_OBJ) \
  $(UDSP_OBJ) $(CTUI_LIB)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -Itests -o $@ $< tests/rt_guard.c $(LIB_OBJ) $(UDSP_OBJ) \
	  $(CTUI_LIB) $(RT_WRAP) $(LIBS)
# the suites' VST3 plugin (tests/vst3/plugin.c) as bundles: itself, and
# one crashing and one hanging as they're scanned
VST3_ARCH = $(shell uname -m)-linux
VST3_TEST = $(BUILD)/test/vst3
VST3_BUNDLES = $(foreach b,test crash hang,\
  $(VST3_TEST)/ctui-daw-$(b).vst3/Contents/$(VST3_ARCH)/ctui-daw-$(b).so)
$(VST3_TEST)/ctui-daw-test.vst3/%.so: VARIANT =
$(VST3_TEST)/ctui-daw-crash.vst3/%.so: VARIANT = -DDAW_TEST_PLUGIN_CRASH
$(VST3_TEST)/ctui-daw-hang.vst3/%.so: VARIANT = -DDAW_TEST_PLUGIN_HANG
$(VST3_BUNDLES): tests/vst3/plugin.c
	@mkdir -p $(dir $@)
	$(CC) -std=c11 -Wall -Wextra -O2 -g -fPIC -shared $(VARIANT) \
	  -isystem $(VST3_DIR) -o $@ $< -lm
# the suites over the plugin: its bundles and the helper built first
VST3_SUITES = $(BUILD)/test/vst3_test $(BUILD)/test/bridge_test \
  $(BUILD)/test/plugins_test
$(VST3_SUITES): $(BUILD)/test/%: tests/%.c tests/daw_test.h tests/rt_guard.c \
  $(LIB_OBJ) $(VST3_OBJ) $(UDSP_OBJ) $(CTUI_LIB) $(VST3_BUNDLES) \
  $(BUILD)/bin/ctui-daw-vst3
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(VST3_CFLAGS) -Itests -DVST3_TEST='"../$(VST3_TEST)"' \
	  -DVST3_HELPER='"../$(BUILD)/bin/ctui-daw-vst3"' -o $@ $< \
	  tests/rt_guard.c $(LIB_OBJ) $(VST3_OBJ) $(UDSP_OBJ) $(CTUI_LIB) \
	  $(RT_WRAP) $(LIBS) -ldl -lxcb

# its zips are made with ctui's deflate (tests/zip_write.h)
$(BUILD)/test/dawproject_test $(BUILD)/test/plugins_test: \
  CFLAGS += $(SCREEN_CFLAGS)
$(BUILD)/test/dawproject_test $(BUILD)/test/plugins_test: tests/zip_write.h

# ctui as an archive for the suites: the presets' JSON (src/import/
# preset.c) pulls in only what it needs
$(CTUI_LIB): $(CTUI_OBJ)
	rm -f $@
	ar rcs $@ $^

# T=NAME: only the suites whose name has NAME in it
test: $(addprefix $(BUILD)/test/,$(TESTS))
	@fail=0; for t in $(TESTS); do \
	  case $$t in *$(T)*) ;; *) continue ;; esac; \
	  if (cd tests && $(TEST_ENV) ../$(BUILD)/test/$$t) > $(BUILD)/test/$$t.out 2>&1; then \
	    printf '%-24s %s\n' $$t "$$(tail -1 $(BUILD)/test/$$t.out)"; \
	  else cat $(BUILD)/test/$$t.out; printf '%-24s FAILED\n' $$t; fail=1; fi; \
	done; exit $$fail

# the engine does no I/O and knows no screen (snprintf for its errors
# is all it takes from stdio)
boundary:
	@! grep -nE '#include *[<"](sndfile|ctui|pipewire|spa/)' src/engine/*.[ch] \
	  || { echo "src/engine/ includes I/O or ctui"; exit 1; }
	@! grep -nE '#include *[<"](ctui|core/|look/|widgets/)' src/ui/*.[ch] \
	  || { echo "src/ui/ (the screen's logic) includes ctui"; exit 1; }
	@! grep -lE '#include *[<"](vst3_c_api|vst3/)' src/*.c src/engine/*.[ch] \
	  src/import/*.[ch] src/io/*.[ch] src/ui/*.[ch] src/ui/screen/*.[ch] \
	  || { echo "only src/vst3/ (the helper) may include VST3"; exit 1; }

format:
	clang-format -i src/*.c src/engine/*.[ch] src/import/*.[ch] src/io/*.[ch] \
	  src/ui/*.[ch] src/ui/screen/*.[ch] src/vst3/*.[ch] tests/vst3/*.c \
	  src/import/utrk/fx_names.c tests/*.[ch] tools/screens.c

# libFuzzer on the SFZ parser (clang): run tools/fuzz/sfz-fuzz on a
# corpus copied from tools/fuzz/seeds/sfz/
fuzz-sfz: tools/fuzz/sfz-fuzz
tools/fuzz/sfz-fuzz: tools/fuzz/sfz.c src/import/sfz.c src/import/sfz.h
	clang -std=c11 -g -O1 -Isrc -I$(UDSP_DIR)/src \
	  -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all \
	  -DDAW_SFZ_NO_LOAD -o $@ tools/fuzz/sfz.c src/import/sfz.c

# libFuzzer on the .vstpreset reader (clang): seeds in
# tools/fuzz/seeds/vstpreset/
fuzz-vstpreset: tools/fuzz/vstpreset-fuzz
tools/fuzz/vstpreset-fuzz: tools/fuzz/vstpreset.c src/io/vstpreset.c \
  src/io/vstpreset.h
	clang -std=c11 -g -O1 -Isrc -fsanitize=fuzzer,address,undefined \
	  -fno-sanitize-recover=all -o $@ tools/fuzz/vstpreset.c src/io/vstpreset.c

# libFuzzer on the .dawproject import (clang): project.xml and the zip's
# directory, the rest of the tree linked as built
FUZZ_DP_SRC = tools/fuzz/dawproject.c src/import/dawproject.c \
  src/import/zip.c $(CTUI_DIR)/src/json/xml.c
FUZZ_DP_OBJ = $(filter-out %/dawproject.o %/zip.o,$(LIB_OBJ)) $(UDSP_OBJ)
fuzz-dawproject: tools/fuzz/dawproject-fuzz
tools/fuzz/dawproject-fuzz: $(FUZZ_DP_SRC) $(FUZZ_DP_OBJ) $(CTUI_LIB)
	clang -std=c11 -g -O1 -Isrc -I$(UDSP_DIR)/src -I$(CTUI_DIR)/src \
	  -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all \
	  -o $@ $(FUZZ_DP_SRC) $(FUZZ_DP_OBJ) $(CTUI_LIB) $(LIBS)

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
genproj: $(BUILD)/bin/genproj $(BUILD)/bin/dawbench
# the baseline: the three made-up projects made again (the same bytes)
# and rendered a quantum at a time (BLOCK, default 256)
BENCH_DIR = $(BUILD)/bench
bench: genproj
	$(BUILD)/bin/genproj $(BENCH_DIR) >/dev/null
	$(BUILD)/bin/dawbench $(BENCH_DIR)/dubstep $(BENCH_DIR)/house \
	  $(BENCH_DIR)/dnb --block $(or $(BLOCK),256)

# the plugins' editors, on an X server of the suites' own
test-x: $(addprefix $(BUILD)/test/,$(TESTS))
	tools/x-private.sh $(MAKE) test T=bridge

# the PipeWire cases, against a PipeWire of the test's own
test-pw: $(addprefix $(BUILD)/test/,$(TESTS))
	tools/pw-private.sh $(MAKE) test T=driver

clean:
	rm -rf build build-san build-tsan ctui-daw ctui-daw-vst3

-include $(shell find $(BUILD) -name '*.d' 2>/dev/null)

.PHONY: fuzz-dawproject all test test-pw boundary format clean fuzz-sfz screens \
	genproj bench
