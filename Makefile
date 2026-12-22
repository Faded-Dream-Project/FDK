# FDK — Faded Dream Toolkit
#
# Plain make. No cmake, no meson, no configuration step.
#   make            build libfdk.a + libfdk.so and all examples
#   make check      run the self-tests (Xvfb + mock Wayland compositor)
#   make install    PREFIX=/usr/local by default

CC       ?= cc
AR       ?= ar
PREFIX   ?= /usr/local
# the ONE version source is fdk.h (FDK_VERSION_*); the Makefile reads
# it from there — README, the pkg-config file and the SONAME all
# derive from these three numbers
FDK_VERSION := $(shell sed -n 's/^#define FDK_VERSION_\(MAJOR\|MINOR\|PATCH\) \([0-9]*\)$$/\2./p' include/fdk/fdk.h | tr -d '\n' | sed 's/\.$$//')

WARN     := -Wall -Wextra -Werror
CSTD     := -std=c17
OPT      ?= -O2
# -fvisibility=hidden + the FDK_API attribute on the public fdk_*
# declarations (include/fdk/fdk.h) keep libfdk.so's dynamic symbol
# table to the public ABI only: the toolkit's internals (and its
# dlsym'd wayland pointers) must never leak — exported wl_* symbols
# once interposed libwayland-client and crashed wl_display_connect.
CFLAGS   += $(CSTD) $(WARN) $(OPT) -fvisibility=hidden -fno-strict-aliasing -fPIC -Iinclude -Ivendor -D_GNU_SOURCE -MMD -MP

X11 ?= xcb
BUILD ?= build
LIB_A    := $(BUILD)/libfdk.a
LIB_SO   := $(BUILD)/libfdk.so

# --- backend selection ---------------------------------------------------
# Use X11=xlib for the compatibility backend with XIM.
ifeq ($(X11),xcb)
HAVE_X11 := 1
X11_FLAGS := -DFDK_HAVE_XCB=1
X11_LIB := -lxcb
X11_SRC := src/platform_xcb.c
else ifeq ($(X11),xlib)
HAVE_X11 := $(shell test -e /usr/include/X11/Xlib.h && echo 1)
X11_FLAGS := -DFDK_HAVE_X11=1
X11_LIB := -lX11
X11_SRC := src/platform_x11.c
else
$(error X11 must be xlib or xcb)
endif
HAVE_WAYLAND  := $(shell test -f src/platform_wayland.c && echo 1)
BACKEND_FLAGS := $(if $(HAVE_X11),$(X11_FLAGS)) $(if $(HAVE_WAYLAND),-DFDK_HAVE_WAYLAND=1)
BACKEND_LIBS  := $(if $(HAVE_X11),$(X11_LIB)) $(if $(HAVE_WAYLAND),-ldl)
# The async jobs (src/async.c) use C11 threads: in libc since glibc 2.34,
# a separate library before; -pthread is harmless on either. Without
# <threads.h> the jobs run inline on the main thread.
HAVE_THREADS  := $(shell printf '#include <threads.h>\n' | $(CC) -E -x c - >/dev/null 2>&1 && echo 1)
THREAD_FLAGS  := $(if $(HAVE_THREADS),-pthread -DFDK_HAVE_THREADS=1)

ifneq ($(HAVE_X11)$(HAVE_WAYLAND),)
$(info FDK backends:$(if $(HAVE_X11), x11)$(if $(HAVE_WAYLAND), wayland))
else
$(info FDK backends: none — the library builds but fdk_init() will fail)
endif

# Every src/*.c that is not a platform backend is core; a new source
# file needs no registration (the same rule as examples/).
CORE_SRCS := $(filter-out src/platform_%,$(wildcard src/*.c))
PLAT_SRCS := $(if $(HAVE_X11),$(X11_SRC)) $(if $(HAVE_WAYLAND),src/platform_wayland.c)
SRCS      := $(CORE_SRCS) $(PLAT_SRCS)
OBJS      := $(SRCS:src/%.c=$(BUILD)/%.o)

# the text engine's gamma tables need pow(); it comes with the C library
# everywhere but must still be listed after the objects using it
LIBM := -lm

# Object files are compiled with the backend set; when that set changes
# (a backend source appears or disappears) every object must rebuild, so
# each object depends on a stamp named after the active backend set.
BACKEND_STAMP := $(BUILD)/.flags$(if $(HAVE_X11),-$(X11))$(if $(HAVE_WAYLAND),-wayland)

# Every object and example also depends on both headers, not just on
# the generated .d files: a build directory from before -MMD arrived
# has no .d files at all, and when a struct or vtable changed there,
# make kept five stale objects linking old layouts against new ones —
# every example segfaulted in the event loop (the 583093d incident).
LIB_HEADERS := include/fdk/fdk.h src/fdk_internal.h src/fdk_font.h src/dbus.h \
           src/object_internal.h

CLIENTS := $(patsubst tests/clients/%.c,$(BUILD)/clients/%,$(wildcard tests/clients/*.c))
EXAMPLES := $(patsubst examples/%.c,$(BUILD)/examples/%,$(wildcard examples/*.c))
# data files an example loads at runtime: shipped next to the binaries
# so a launch from the build directory (or Explorer) still finds them
EXAMPLES_DATA := $(BUILD)/examples/messages-ru.fdkmo

.PHONY: all examples clients check clean install

all: $(LIB_A) $(LIB_SO) examples

examples: $(EXAMPLES) $(EXAMPLES_DATA)

clients: $(CLIENTS)

$(BUILD) $(BUILD)/examples $(BUILD)/clients:
	mkdir -p $@

$(BACKEND_STAMP): | $(BUILD)
	rm -f $(BUILD)/.flags-*
	touch $@

$(BUILD)/%.o: src/%.c $(BACKEND_STAMP) $(LIB_HEADERS) | $(BUILD)
	$(CC) $(CFLAGS) $(THREAD_FLAGS) $(BACKEND_FLAGS) -c $< -o $@

$(LIB_A): $(OBJS)
	rm -f $@.tmp
	$(AR) rcs $@.tmp $^
	mv $@.tmp $@

$(LIB_SO): $(OBJS)
	$(CC) -shared -o $@ $^ $(THREAD_FLAGS) $(BACKEND_LIBS) $(LIBM)

# Independent X11 peers in the conformance probes still use Xlib.
$(addprefix $(BUILD)/clients/,dialog_probe dnd_probe dnd_widgets_probe stdlib_dialog_probe): BACKEND_LIBS += -lX11
$(BUILD)/clients/%: tests/clients/%.c $(LIB_A) $(LIB_HEADERS) examples/args.h | $(BUILD)/clients
	$(CC) $(CFLAGS) $(THREAD_FLAGS) -Iexamples $< $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@

$(BUILD)/examples/%: examples/%.c $(LIB_A) $(LIB_HEADERS) examples/args.h | $(BUILD)/examples
	$(CC) $(CFLAGS) $(THREAD_FLAGS) $< $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@

$(BUILD)/examples/messages-ru.fdkmo: examples/messages-ru.fdkmo | $(BUILD)/examples
	cp $< $@

# header dependencies (a vtable or struct change once shipped a stale
# mixed-ABI build: new objects wrote one layout, old ones read another)
-include $(OBJS:.o=.d) $(EXAMPLES:%=%.d) $(CLIENTS:%=%.d)

# the suite tests what is in build/: never run it on stale objects
check: all clients regressions $(BUILD)/editor_regression $(BUILD)/menu_regression
ifeq ($(X11),xcb)
	@readelf -d $(LIB_SO) | grep NEEDED
	@if readelf -d $(LIB_SO) | grep -q libX11; then exit 1; fi
endif
	@tests/check_win32.sh
	@python3 tests/selftest.py
	@sh tests/desktop_apps.sh

# ------------------------------------------------------------- the fuzzer ---
# A sanitizer-built copy of the library + tools/fuzz.c, run against the
# generated fixtures (every PNG colour type/depth, the 1/4-bpp BMP
# stride cases, the hostile headers, the generated font) and a system
# TTF. Iters are overridable: `make fuzz ITERS=10000`.
FUZZ_DIR  := $(BUILD)/fuzz
FUZZ_OBJS := $(SRCS:src/%.c=$(FUZZ_DIR)/%.o)
FUZZ_FLAGS := $(CSTD) $(WARN) $(OPT) -fsanitize=address,undefined \
               -fno-omit-frame-pointer -g -fno-strict-aliasing \
               -fPIC -Iinclude -Ivendor -D_GNU_SOURCE
FUZZ_ITERS ?= 3000

.PHONY: fuzz fuzz-seeds
fuzz-seeds:
	@mkdir -p $(BUILD)/fuzz-seeds
	@python3 tests/gen_test_images.py $(BUILD)/fuzz-seeds >/dev/null
	@python3 tests/gen_test_font.py $(BUILD)/fuzz-seeds/fixture.ttf >/dev/null
	@python3 tests/gen_design_seeds.py $(BUILD)/fuzz-seeds

fuzz: $(BUILD)/fdk_fuzz fuzz-seeds
	@seeds="$(BUILD)/fuzz-seeds/*"; 	ttf=$$(ls /usr/share/fonts/truetype/*/*.ttf 2>/dev/null | head -1); 	[ -n "$$ttf" ] && seeds="$$seeds $$ttf"; 	ASAN_OPTIONS=halt_on_error=1:detect_leaks=0 \
	UBSAN_OPTIONS=halt_on_error=1 \
	$(BUILD)/fdk_fuzz --iters $(FUZZ_ITERS) $$seeds

$(BUILD)/fdk_fuzz: tools/fuzz.c $(FUZZ_OBJS) $(LIB_HEADERS) | $(BUILD)
	$(CC) $(FUZZ_FLAGS) tools/fuzz.c $(FUZZ_OBJS) $(THREAD_FLAGS) \
	    $(BACKEND_LIBS) $(LIBM) -o $@

$(FUZZ_DIR):
	@mkdir -p $@

$(FUZZ_DIR)/%.o: src/%.c $(LIB_HEADERS) $(BACKEND_STAMP) | $(FUZZ_DIR)
	$(CC) $(FUZZ_FLAGS) $(THREAD_FLAGS) $(BACKEND_FLAGS) -c $< -o $@

clean:
	rm -rf $(BUILD)

# install the full public header set (fdk.h, fdk_unicode.h,
# fdk_compose.h, fdk_i18n.h — everything include/fdk/ ships), the
# static lib, and a VERSIONED shared lib with a SONAME:
#   libfdk.so.0.0.3  the real file
#   libfdk.so.0      the SONAME link (what apps record)
#   libfdk.so         the linker-time link
# plus libfdk.pc so pkg-config consumers get the flags right.
FDK_MAJOR := $(shell sed -n 's/^#define FDK_VERSION_MAJOR \([0-9]*\)$$/\1/p' include/fdk/fdk.h)
install: $(LIB_A) $(LIB_SO)
	mkdir -p $(DESTDIR)$(PREFIX)/include/fdk $(DESTDIR)$(PREFIX)/lib/pkgconfig
	cp include/fdk/fdk.h include/fdk/fdk_unicode.h \
	   include/fdk/fdk_compose.h include/fdk/fdk_i18n.h \
	   $(DESTDIR)$(PREFIX)/include/fdk/
	cp $(LIB_A) $(DESTDIR)$(PREFIX)/lib/
	$(CC) -shared -Wl,-soname,libfdk.so.$(FDK_MAJOR) -o \
	    $(DESTDIR)$(PREFIX)/lib/libfdk.so.$(FDK_VERSION) $(OBJS) \
	    $(THREAD_FLAGS) $(BACKEND_LIBS) $(LIBM)
	ln -sf libfdk.so.$(FDK_VERSION) $(DESTDIR)$(PREFIX)/lib/libfdk.so.$(FDK_MAJOR)
	ln -sf libfdk.so.$(FDK_VERSION) $(DESTDIR)$(PREFIX)/lib/libfdk.so
	sed -e 's|@PREFIX@|$(PREFIX)|' -e 's|@VERSION@|$(FDK_VERSION)|' \
	    -e 's|@PRIVATE_LIBS@|$(BACKEND_LIBS) $(if $(HAVE_THREADS),-pthread)|' fdk.pc.in > $(DESTDIR)$(PREFIX)/lib/pkgconfig/fdk.pc

REGRESSIONS := keyboard_regression input_regression model_regression contact_regression animation_regression art_regression custom_layout_regression object_regression property_regression
.PHONY: regressions
regressions: $(REGRESSIONS:%=$(BUILD)/%)
	@set -e; for test in $^; do echo "Running $$test"; "$$test"; done

$(REGRESSIONS:%=$(BUILD)/%): $(BUILD)/%: tests/%.c $(LIB_A)
	$(CC) $(CFLAGS) $(THREAD_FLAGS) $(BACKEND_FLAGS) -Isrc $< $(TEST_EXTRA) $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@

$(BUILD)/editor_regression: tests/editor_regression.c examples/text_editor.c $(LIB_A)
	$(CC) $(CFLAGS) $(THREAD_FLAGS) $(BACKEND_FLAGS) -Isrc $< $(TEST_EXTRA) $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@

ifeq ($(X11),xcb)
$(BUILD)/input_regression: private BACKEND_FLAGS += -DFDK_HAVE_X11
$(BUILD)/input_regression: private BACKEND_LIBS += -lX11
$(BUILD)/input_regression: private TEST_EXTRA = src/gl_backend.c
endif

$(BUILD)/menu_regression: tests/menu_regression.c $(LIB_A)
	$(CC) $(CFLAGS) $(THREAD_FLAGS) $(BACKEND_FLAGS) -Isrc $< $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@

# Additional tests require a compositor, XTEST driver, external keymap
# compiler and color font. These are never linked into libfdk.
XKB_COMPILE ?= xkbcli compile-keymap
EMOJI_FONT ?= /usr/share/fonts/truetype/noto/NotoColorEmoji.ttf
.PHONY: check-desktop
check-desktop: all clients $(BUILD)/keyboard_regression $(BUILD)/emoji_test
	$(XKB_COMPILE) --layout us,ru,de,ro >$(BUILD)/layouts.xkb
	$(BUILD)/keyboard_regression $(BUILD)/layouts.xkb
	$(BUILD)/emoji_test "$(EMOJI_FONT)"
	sh tests/x11_groups.sh
	sh tests/weston.sh
	sh tests/weston_scale.sh

$(BUILD)/emoji_test: tests/emoji_test.c $(LIB_A)
	$(CC) $(CFLAGS) $(THREAD_FLAGS) $(BACKEND_FLAGS) $< $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@

.PHONY: check-examples
check-examples: examples $(BUILD)/x11_helper $(BUILD)/x11_cursor_helper
	python3 tests/examples.py $(BUILD)

$(BUILD)/x11_helper $(BUILD)/x11_cursor_helper: $(BUILD)/%: tests/%.c | $(BUILD)
	$(CC) -std=c17 -D_DEFAULT_SOURCE $< -lX11 -o $@
