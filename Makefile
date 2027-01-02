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
ifneq ($(X11),xcb)
$(error The X11 backend uses XCB. Remove the X11 override)
endif
BACKEND_FLAGS := -DFDK_HAVE_XCB=1 -DFDK_HAVE_WAYLAND=1
BACKEND_LIBS  := -lxcb -ldl
# libxcb-shape (the xcb family's SHAPE bindings, window input
# regions): used when present — FDK_XCB_SHAPE_DIR overrides the
# prefix (/usr by default). Without it input regions are a Wayland
# feature and X11 reports an honest failure.
FDK_XCB_SHAPE_DIR ?= /usr
XCB_SHAPE_LIBS :=
ifneq ($(shell test -e $(FDK_XCB_SHAPE_DIR)/include/xcb/shape.h && echo 1),)
BACKEND_FLAGS += -DFDK_HAVE_XCB_SHAPE=1 -I$(FDK_XCB_SHAPE_DIR)/include
BACKEND_LIBS  += -L$(FDK_XCB_SHAPE_DIR)/lib/x86_64-linux-gnu -lxcb-shape
XCB_SHAPE_LIBS := -L$(FDK_XCB_SHAPE_DIR)/lib/x86_64-linux-gnu -lxcb-shape
ifeq ($(MAKECMDGOALS),print-archive-libs)
else
$(info FDK xcb-shape: yes (input regions))
endif
else
ifeq ($(MAKECMDGOALS),print-archive-libs)
else
$(info FDK xcb-shape: no (X11 input regions fail honestly))
endif
endif

# Optional XCB protocol bindings, with a header-only prefix override for CI.
XCB_EXTRA :=
ifneq ($(wildcard $(FDK_XCB_SHAPE_DIR)/include/xcb/randr.h),)
BACKEND_FLAGS += -DFDK_HAVE_RANDR=1
XCB_EXTRA += -lxcb-randr
endif
ifneq ($(wildcard $(FDK_XCB_SHAPE_DIR)/include/xcb/xinput.h),)
BACKEND_FLAGS += -DFDK_HAVE_XI2=1
XCB_EXTRA += -lxcb-xinput
endif
ifneq ($(strip $(XCB_EXTRA)),)
BACKEND_FLAGS += -I$(FDK_XCB_SHAPE_DIR)/include
BACKEND_LIBS += -L$(FDK_XCB_SHAPE_DIR)/lib/x86_64-linux-gnu $(XCB_EXTRA)
endif

# what linking an archive consumer must add (the suite reads this, so
# there is exactly one list of libfdk.a's link needs)
# a bare `make` builds the library and the examples (the first rule
# below is a query, not the build)
.DEFAULT_GOAL := all
print-archive-libs:
	@echo $(BACKEND_LIBS)
# The async jobs (src/async.c) use C11 threads: in libc since glibc 2.34,
# a separate library before; -pthread is harmless on either. Without
# <threads.h> the jobs run inline on the main thread.
HAVE_THREADS  := $(shell printf '#include <threads.h>\n' | $(CC) -E -x c - >/dev/null 2>&1 && echo 1)
THREAD_FLAGS  := $(if $(HAVE_THREADS),-pthread -DFDK_HAVE_THREADS=1)

ifneq ($(MAKECMDGOALS),print-archive-libs)
$(info FDK backends: xcb wayland)
endif

# Every src/*.c that is not a platform backend is core; a new source
# file needs no registration (the same rule as examples/).
CORE_SRCS := $(filter-out src/platform_%,$(wildcard src/*.c))
PLAT_SRCS := src/platform_xcb.c src/platform_wayland.c
SRCS      := $(CORE_SRCS) $(PLAT_SRCS)
OBJS      := $(SRCS:src/%.c=$(BUILD)/%.o)

# the text engine's gamma tables need pow(); it comes with the C library
# everywhere but must still be listed after the objects using it
LIBM := -lm

BACKEND_STAMP := $(BUILD)/.flags-xcb-wayland

# Every object and example also depends on both headers, not just on
# the generated .d files: a build directory from before -MMD arrived
# has no .d files at all, and when a struct or vtable changed there,
# make kept five stale objects linking old layouts against new ones —
# every example segfaulted in the event loop (the 583093d incident).
LIB_HEADERS := include/fdk/fdk.h src/fdk_internal.h src/fdk_font.h src/dbus.h \
           src/object_internal.h

# async_inline_probe compiles the asynchronous loader's branch for builds
# without threads: its rule drops the threads define for that one file
CLIENTS := $(patsubst tests/clients/%.c,$(BUILD)/clients/%,\
            $(filter-out tests/clients/async_inline_probe.c,$(wildcard tests/clients/*.c))) \
           $(BUILD)/clients/async_inline_probe
EXAMPLES := $(patsubst examples/%.c,$(BUILD)/examples/%,$(wildcard examples/*.c))
# data files an example loads at runtime: shipped next to the binaries
# so a launch from the build directory (or Explorer) still finds them
EXAMPLES_DATA := $(BUILD)/examples/messages-ru.fdkmo

.PHONY: all examples clients check clean install

all: $(LIB_A) $(LIB_SO) examples

examples: $(EXAMPLES) $(EXAMPLES_DATA) $(BUILD)/ebdt.ttf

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
$(BUILD)/clients/xim_bridge $(BUILD)/clients/cap_probe $(BUILD)/clients/scene_gpu_probe $(BUILD)/clients/gl_area_probe: CFLAGS += $(BACKEND_FLAGS)
$(addprefix $(BUILD)/clients/,x11_resize_probe dialog_probe dnd_probe dnd_widgets_probe xds_probe xds_peer stdlib_dialog_probe xim_test clip_manager_probe grab_probe button_map_probe scene_gpu_probe gl_area_probe buttons_test): BACKEND_LIBS += -lX11
$(BUILD)/clients/async_inline_probe: tests/clients/async_inline_probe.c src/image_async.c $(LIB_A) \
        $(LIB_HEADERS) | $(BUILD)/clients
	$(CC) $(filter-out -DFDK_HAVE_THREADS=1,$(CFLAGS) $(THREAD_FLAGS)) -Isrc \
	    tests/clients/async_inline_probe.c src/image_async.c $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@

$(BUILD)/clients/%: tests/clients/%.c $(LIB_A) $(LIB_HEADERS) examples/args.h | $(BUILD)/clients
	$(CC) $(CFLAGS) $(THREAD_FLAGS) -Iexamples $< $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@

$(BUILD)/examples/%: examples/%.c $(LIB_A) $(LIB_HEADERS) examples/args.h | $(BUILD)/examples
	$(CC) $(CFLAGS) $(THREAD_FLAGS) $< $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@

$(BUILD)/examples/messages-ru.fdkmo: examples/messages-ru.fdkmo | $(BUILD)/examples
	cp $< $@
# the resource tool of the host, and the table it writes for the
# embedded example (examples/data/logo.png and a generated font)
$(BUILD)/fdkres: tools/fdkres.c | $(BUILD)
	$(CC) $(CSTD) $(WARN) -O2 tools/fdkres.c -o $@
# a copy of the tool with a switch that makes the second output rename
# fail, so the self-test can verify rollback of an existing output pair
$(BUILD)/fdkres_test: tools/fdkres.c | $(BUILD)
	$(CC) $(CSTD) $(WARN) -O2 -DFDKRES_TEST_FAIL_SECOND_RENAME tools/fdkres.c -o $@
$(BUILD)/examples/fixture.ttf: tests/gen_test_font.py | $(BUILD)/examples
	python3 tests/gen_test_font.py $@ >/dev/null
$(BUILD)/examples/embedded_res.c $(BUILD)/examples/embedded_res.h: examples/data/logo.png \
        $(BUILD)/examples/fixture.ttf tools/fdkres.c | $(BUILD)/examples $(BUILD)/fdkres
	$(BUILD)/fdkres $(BUILD)/examples/embedded_res.c $(BUILD)/examples/embedded_res.h \
	    logo.png=examples/data/logo.png font.ttf=$(BUILD)/examples/fixture.ttf
$(BUILD)/examples/embedded: examples/embedded.c $(BUILD)/examples/embedded_res.c $(LIB_A) \
        $(LIB_HEADERS) examples/args.h | $(BUILD)/examples
	$(CC) $(CFLAGS) $(THREAD_FLAGS) -I$(BUILD)/examples examples/embedded.c $(BUILD)/examples/embedded_res.c \
	    $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@

# header dependencies (a vtable or struct change once shipped a stale
# mixed-ABI build: new objects wrote one layout, old ones read another)
-include $(OBJS:.o=.d) $(EXAMPLES:%=%.d) $(CLIENTS:%=%.d)

# the suite tests what is in build/: never run it on stale objects
check: all clients regressions $(BUILD)/editor_regression \
	$(BUILD)/menu_regression $(BUILD)/x11_helper $(BUILD)/x11_cursor_helper \
	$(BUILD)/fdkres_test
	@readelf -d $(LIB_SO) | grep NEEDED
	@if readelf -d $(LIB_SO) | grep -q libX11; then exit 1; fi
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
	@python3 tests/gen_cursor_theme.py $(BUILD)/fuzz-cursor-icons >/dev/null
	@cp $(BUILD)/fuzz-cursor-icons/FDKCursor/cursors/left_ptr $(BUILD)/fuzz-seeds/left_ptr.xcur
	@cp $(BUILD)/fuzz-cursor-icons/FDKCursor/cursors/text $(BUILD)/fuzz-seeds/text.xcur
	@printf '[Icon Theme]\nDirectories=48x48/apps,scalable/apps,16x16/apps\nInherits=hicolor\n\n[48x48/apps]\nSize=48\nType=Fixed\n\n[scalable/apps]\nSize=48\nType=Scalable\nMinSize=8\nMaxSize=256\n\n[16x16/apps]\nSize=16\nType=Threshold\nThreshold=2\n' > $(BUILD)/fuzz-seeds/index.theme
	@mkdir -p /tmp/fdk-fuzz-icons/icons/FDKFuzz/48x48/apps /tmp/fdk-fuzz-icons/icons/FDKFuzz/scalable/apps
	@cp $(BUILD)/fuzz-seeds/big.png /tmp/fdk-fuzz-icons/icons/FDKFuzz/48x48/apps/fuzz.png
	@printf "<svg viewBox='0 0 8 8'><rect width='8' height='8' fill='currentColor'/></svg>" > /tmp/fdk-fuzz-icons/icons/FDKFuzz/scalable/apps/fuzz.svg
	@printf "<svg viewBox='0 0 24 24'><rect x='0' y='0' width='6' height='6' fill='currentColor'><animate attributeName='x' from='0' to='18' dur='1' repeatCount='2' fill='freeze'/><animateTransform attributeName='transform' type='rotate' from='0 3 3' to='90 3 3' dur='1' additive='sum'/><set attributeName='opacity' to='0.5' begin='0.5' dur='0.5'/></rect><circle cx='12' cy='12' r='2'><animate attributeName='r' values='2;8;2' dur='1' calcMode='discrete' repeatCount='indefinite'/></circle></svg>" > $(BUILD)/fuzz-seeds/anim.svg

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

# the embedded bitmap fixtures (every index subtable and image format,
# the depths, composites, a bitmap-only font) and the regression on them
$(BUILD)/ebdt.ttf $(BUILD)/ebdt_only.ttf &: tests/gen_bitmap_font.py | $(BUILD)
	python3 tests/gen_bitmap_font.py $(BUILD)/ebdt.ttf $(BUILD)/ebdt_only.ttf
$(BUILD)/vvar.ttf: tests/gen_vvar_font.py | $(BUILD)
	python3 tests/gen_vvar_font.py $@
$(BUILD)/vvar_regression: tests/vvar_regression.c tests/hbref.h src/fdk_font.h $(LIB_A) $(BUILD)/vvar.ttf
	$(CC) $(CFLAGS) $(THREAD_FLAGS) $(BACKEND_FLAGS) -Isrc -Itests \
	    -DFDK_VVAR_FIXTURE="\"$(CURDIR)/$(BUILD)/vvar.ttf\"" \
	    tests/vvar_regression.c $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@

$(BUILD)/vargpos.ttf: tests/gen_vargpos_font.py tests/gen_indic_font.py | $(BUILD)
	python3 tests/gen_vargpos_font.py $@
$(BUILD)/icc_expect.txt $(BUILD)/icc_text.txt &: tests/gen_icc_images.py | $(BUILD)
	python3 tests/gen_icc_images.py $(BUILD)
$(BUILD)/icc_regression: tests/icc_regression.c $(LIB_A) $(BUILD)/icc_expect.txt \
        $(BUILD)/icc_text.txt
	$(CC) $(CFLAGS) $(THREAD_FLAGS) $(BACKEND_FLAGS) -Isrc \
	    -DFDK_ICC_DIR="\"$(abspath $(BUILD))\"" \
	    tests/icc_regression.c $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@
$(BUILD)/win1256.ttf $(BUILD)/win1256_undetected.ttf &: tests/gen_arabic_win1256_font.py \
        tests/gen_vargpos_font.py tests/gen_indic_font.py | $(BUILD)
	python3 tests/gen_arabic_win1256_font.py $(BUILD)/win1256.ttf $(BUILD)/win1256_undetected.ttf
# the vector export's regression writes its documents into the build directory
$(BUILD)/export_regression: tests/export_regression.c $(LIB_A) | $(BUILD)
	$(CC) $(CFLAGS) $(THREAD_FLAGS) $(BACKEND_FLAGS) -Isrc -DFDK_EXPORT_DIR="\"$(abspath $(BUILD))\"" \
	    tests/export_regression.c $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@

# the image stream regression reads the generated images
$(BUILD)/stream_regression: tests/stream_regression.c $(LIB_A) $(BUILD)/regress-images | $(BUILD)
	$(CC) $(CFLAGS) $(THREAD_FLAGS) $(BACKEND_FLAGS) -Isrc -DFDK_STREAM_DIR="\"$(abspath $(BUILD)/regress)\"" \
	    tests/stream_regression.c $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@

# the 16-bit picture regression reads the generated fixtures
$(BUILD)/depth_expect.txt $(BUILD)/depth_pillow.txt $(BUILD)/depth_pillow16.txt $(BUILD)/depth_rgba16.png \
$(BUILD)/depth_rgb16.png $(BUILD)/depth_gray16.png $(BUILD)/depth_ga16.png $(BUILD)/depth_rgba16_adam7.png \
$(BUILD)/depth_orient16.png $(BUILD)/depth_gray8.png $(BUILD)/depth_rgb8.ppm \
$(BUILD)/depth_rgba16.tiff $(BUILD)/depth_gray16_pred.tiff $(BUILD)/depth_cmyk16.tiff &: tests/gen_depth_images.py | $(BUILD)
	@python3 tests/gen_depth_images.py $(BUILD) >/dev/null
$(BUILD)/depth_regression: tests/depth_regression.c $(LIB_A) $(BUILD)/depth_expect.txt $(BUILD)/depth_rgba16.png \
        $(BUILD)/depth_rgba16.tiff $(BUILD)/depth_rgb8.ppm | $(BUILD)
	$(CC) $(CFLAGS) $(THREAD_FLAGS) $(BACKEND_FLAGS) -Isrc -DFDK_DEPTH_DIR="\"$(abspath $(BUILD))\"" \
	    tests/depth_regression.c $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@

$(BUILD)/win1256_regression: tests/win1256_regression.c tests/hbref.h src/fdk_font.h $(LIB_A) \
        $(BUILD)/win1256.ttf $(BUILD)/win1256_undetected.ttf
	$(CC) $(CFLAGS) $(THREAD_FLAGS) $(BACKEND_FLAGS) -Isrc -Itests \
	    -DFDK_WIN1256_FIXTURE="\"$(CURDIR)/$(BUILD)/win1256.ttf\"" \
	    -DFDK_WIN1256_UNDETECTED="\"$(CURDIR)/$(BUILD)/win1256_undetected.ttf\"" \
	    tests/win1256_regression.c $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@
$(BUILD)/vargpos_regression: tests/vargpos_regression.c tests/hbref.h src/fdk_font.h $(LIB_A) \
        $(BUILD)/vargpos.ttf
	$(CC) $(CFLAGS) $(THREAD_FLAGS) $(BACKEND_FLAGS) -Isrc -Itests \
	    -DFDK_VARGPOS_FIXTURE="\"$(CURDIR)/$(BUILD)/vargpos.ttf\"" \
	    tests/vargpos_regression.c $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@

$(BUILD)/ebdt_regression: tests/ebdt_regression.c $(LIB_A) $(BUILD)/ebdt.ttf $(BUILD)/ebdt_only.ttf
	$(CC) $(CFLAGS) $(THREAD_FLAGS) $(BACKEND_FLAGS) -Isrc \
	    -DFDK_EBDT_FIXTURE="\"$(CURDIR)/$(BUILD)/ebdt.ttf\"" \
	    -DFDK_EBDT_ONLY_FIXTURE="\"$(CURDIR)/$(BUILD)/ebdt_only.ttf\"" \
	    tests/ebdt_regression.c $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@

REGRESSIONS := desktop_regression keyboard_regression input_regression model_regression contact_regression animation_regression art_regression custom_layout_regression object_regression property_regression table_oom_regression menu_oom_regression oom_regression parser_oom_regression shortcut_regression path_regression transform_regression composite_regression jpeg_regression gif_regression webp_regression tiff_regression ico_regression icon_theme_regression svg_anim_regression image_async_regression scene_regression color_regression otlayout_regression fallback_regression varfont_regression textseg_regression paragraph_regression pathops_regression emoji_layouts_regression varfix_regression mvar_regression cff2_regression hyphen_regression avar2_regression exif_regression indic_regression use_regression cff_regression ebdt_regression vvar_regression vargpos_regression win1256_regression icc_regression export_regression stream_regression depth_regression canvas16_regression thai_regression
.PHONY: regressions
# resource_regression needs the generated images and font (its rule below)
regressions: $(REGRESSIONS:%=$(BUILD)/%) $(BUILD)/resource_regression
	@set -e; for test in $^; do echo "Running $$test"; "$$test"; done
	@python3 -I tests/export_reference.py $(BUILD)

# (the paragraph regression has its own rule below: the test font path)
$(filter-out $(BUILD)/icc_regression $(BUILD)/export_regression $(BUILD)/stream_regression $(BUILD)/depth_regression $(BUILD)/win1256_regression $(BUILD)/vargpos_regression $(BUILD)/vvar_regression $(BUILD)/ebdt_regression $(BUILD)/paragraph_regression $(BUILD)/emoji_layouts_regression $(BUILD)/varfix_regression $(BUILD)/mvar_regression $(BUILD)/cff2_regression $(BUILD)/hyphen_regression $(BUILD)/avar2_regression $(BUILD)/exif_regression $(BUILD)/indic_regression $(BUILD)/use_regression $(BUILD)/cff_regression $(BUILD)/thai_regression,$(REGRESSIONS:%=$(BUILD)/%)): $(BUILD)/%: tests/%.c $(LIB_A)
	$(CC) $(CFLAGS) $(THREAD_FLAGS) $(BACKEND_FLAGS) -Isrc $< $(TEST_EXTRA) $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@

# the resource regression compares every loader's memory and file paths
# on the generated images and the generated font
$(BUILD)/regress-images: tests/gen_test_images.py | $(BUILD)
	@mkdir -p $(BUILD)/regress
	@python3 tests/gen_test_images.py $(BUILD)/regress >/dev/null
	@touch $@
$(BUILD)/resource_regression: tests/resource_regression.c $(LIB_A) $(BUILD)/regress-images \
        $(BUILD)/examples/fixture.ttf | $(BUILD)
	$(CC) $(CFLAGS) $(THREAD_FLAGS) -Isrc -DFDK_REGRESS_DIR="\"$(abspath $(BUILD)/regress)\"" \
	    -DFDK_REGRESS_FONT="\"$(abspath $(BUILD)/examples/fixture.ttf)\"" $< $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@

$(BUILD)/editor_regression: tests/editor_regression.c examples/text_editor.c $(LIB_A)
	$(CC) $(CFLAGS) $(THREAD_FLAGS) $(BACKEND_FLAGS) -Isrc $< $(TEST_EXTRA) $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@

$(BUILD)/menu_regression: tests/menu_regression.c $(LIB_A)
	$(CC) $(CFLAGS) $(THREAD_FLAGS) $(BACKEND_FLAGS) -Isrc $< $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@

# the paragraph regression lays the generated test font (a line gap) out
$(BUILD)/emoji_layouts.ttf: tests/gen_emoji_font.py | $(BUILD)
	python3 tests/gen_emoji_font.py $@ >/dev/null
$(BUILD)/emoji_layouts_regression: tests/emoji_layouts_regression.c $(LIB_A) $(BUILD)/emoji_layouts.ttf
	$(CC) $(CFLAGS) $(THREAD_FLAGS) $(BACKEND_FLAGS) -Isrc \
	    -DFDK_EMOJI_FIXTURE="\"$(abspath $(BUILD)/emoji_layouts.ttf)\"" \
	    $< $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@
$(BUILD)/hyphen_regression: tests/hyphen_regression.c $(LIB_A) $(BUILD)/examples/fixture.ttf
	$(CC) $(CFLAGS) $(THREAD_FLAGS) $(BACKEND_FLAGS) -Isrc \
	    -DFDK_PARA_FONT="\"$(abspath $(BUILD)/examples/fixture.ttf)\"" \
	    $< $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@
$(BUILD)/exif-fixtures/exif_src.png: tests/gen_test_images.py | $(BUILD)
	@mkdir -p $(BUILD)/exif-fixtures
	python3 tests/gen_test_images.py $(BUILD)/exif-fixtures >/dev/null
$(BUILD)/exif_regression: tests/exif_regression.c $(LIB_A) $(BUILD)/exif-fixtures/exif_src.png
	$(CC) $(CFLAGS) $(THREAD_FLAGS) $(BACKEND_FLAGS) -Isrc \
	    -DFDK_EXIF_DIR="\"$(abspath $(BUILD)/exif-fixtures)\"" \
	    $< $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@
$(BUILD)/avar2_fixture.ttf: tests/gen_varfont_fixture.py | $(BUILD)
	python3 tests/gen_varfont_fixture.py $@ --avar2 >/dev/null
$(BUILD)/avar2_regression: tests/avar2_regression.c $(LIB_A) $(BUILD)/avar2_fixture.ttf \
                            $(BUILD)/varfix_fixture.ttf
	$(CC) $(CFLAGS) $(THREAD_FLAGS) $(BACKEND_FLAGS) -Isrc -Itests \
	    -DFDK_AVAR2_FIXTURE="\"$(abspath $(BUILD)/avar2_fixture.ttf)\"" \
	    -DFDK_PLAIN_FIXTURE="\"$(abspath $(BUILD)/varfix_fixture.ttf)\"" \
	    $< $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@
$(BUILD)/cff2_fixture.otf: tests/gen_cff2_fixture.py | $(BUILD)
	python3 tests/gen_cff2_fixture.py $@ >/dev/null
$(BUILD)/cff2_regression: tests/cff2_regression.c $(LIB_A) $(BUILD)/cff2_fixture.otf
	$(CC) $(CFLAGS) $(THREAD_FLAGS) $(BACKEND_FLAGS) -Isrc -Itests \
	    -DFDK_CFF2_FIXTURE="\"$(abspath $(BUILD)/cff2_fixture.otf)\"" \
	    $< $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@
$(BUILD)/varfix_fixture.ttf: tests/gen_varfont_fixture.py | $(BUILD)
	python3 tests/gen_varfont_fixture.py $@ >/dev/null
$(BUILD)/varfix_regression: tests/varfix_regression.c $(LIB_A) $(BUILD)/varfix_fixture.ttf
	$(CC) $(CFLAGS) $(THREAD_FLAGS) $(BACKEND_FLAGS) -Isrc \
	    -DFDK_VARFIX_FIXTURE="\"$(abspath $(BUILD)/varfix_fixture.ttf)\"" \
	    $< $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@
$(BUILD)/mvar_regression: tests/mvar_regression.c $(LIB_A) $(BUILD)/varfix_fixture.ttf
	$(CC) $(CFLAGS) $(THREAD_FLAGS) $(BACKEND_FLAGS) -Isrc \
	    -DFDK_VARFIX_FIXTURE="\"$(abspath $(BUILD)/varfix_fixture.ttf)\"" \
	    $< $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@
# the Thai regression shapes the generated Thai fixture (no GSUB for the
# script, no PUA glyphs: the legacy-Thai fallback path)
$(BUILD)/thai.ttf: tests/gen_test_font.py | $(BUILD)
	python3 tests/gen_test_font.py $@ --thai >/dev/null
$(BUILD)/thai_regression: tests/thai_regression.c tests/hbref.h $(LIB_A) $(BUILD)/thai.ttf
	$(CC) $(CFLAGS) $(THREAD_FLAGS) $(BACKEND_FLAGS) -Isrc -Itests \
	    -DFDK_THAI_FIXTURE="\"$(abspath $(BUILD)/thai.ttf)\"" \
	    $< $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@
# the CFF regression reads the outlines of the generated Type 2 fixture
$(BUILD)/cff_fixture.otf: tests/gen_cff_fixture.py | $(BUILD)
	python3 tests/gen_cff_fixture.py $@ >/dev/null
$(BUILD)/cff_cid_fixture.otf: tests/gen_cff_fixture.py | $(BUILD)
	python3 tests/gen_cff_fixture.py --cid $@ >/dev/null
$(BUILD)/cff_regression: tests/cff_regression.c $(LIB_A) $(BUILD)/cff_fixture.otf \
                           $(BUILD)/cff_cid_fixture.otf
	$(CC) $(CFLAGS) $(THREAD_FLAGS) $(BACKEND_FLAGS) -Isrc -Itests \
	    -DFDK_CFF_FIXTURE="\"$(abspath $(BUILD)/cff_fixture.otf)\"" \
	    -DFDK_CFF_CID_FIXTURE="\"$(abspath $(BUILD)/cff_cid_fixture.otf)\"" \
	    $< $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@
# the Indic regression shapes the generated Devanagari font (GSUB, GPOS
# and GDEF tables built by hand: tests/gen_indic_font.py)
$(BUILD)/indic.ttf: tests/gen_indic_font.py | $(BUILD)
	python3 tests/gen_indic_font.py $@ >/dev/null
$(BUILD)/indic_regression: tests/indic_regression.c $(LIB_A) $(BUILD)/indic.ttf
	$(CC) $(CFLAGS) $(THREAD_FLAGS) $(BACKEND_FLAGS) -Isrc -Itests \
	    -DFDK_INDIC_FIXTURE="\"$(abspath $(BUILD)/indic.ttf)\"" \
	    $< $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@
# the complex-script regression shapes the generated USE font (the
# Hangul, Sogdian, Mongolian, Khudawadi, Sundanese, Hebrew, Arabic and
# Syriac glyphs and layout tables: tests/gen_use_font.py)
$(BUILD)/use.ttf: tests/gen_use_font.py tests/gen_indic_font.py | $(BUILD)
	python3 tests/gen_use_font.py $@ >/dev/null
# ... and the Arabic fallback font (tests/gen_arabic_fallback_font.py,
# its letter forms from src/arabic_fallback.inc)
$(BUILD)/fallback.ttf: tests/gen_arabic_fallback_font.py tests/gen_indic_font.py \
                        tests/gen_use_font.py src/arabic_fallback.inc | $(BUILD)
	python3 tests/gen_arabic_fallback_font.py $@ >/dev/null
$(BUILD)/use_regression: tests/use_regression.c $(LIB_A) $(BUILD)/use.ttf $(BUILD)/fallback.ttf
	$(CC) $(CFLAGS) $(THREAD_FLAGS) $(BACKEND_FLAGS) -Isrc -Itests \
	    -DFDK_USE_FIXTURE="\"$(abspath $(BUILD)/use.ttf)\"" \
	    -DFDK_FALLBACK_FIXTURE="\"$(abspath $(BUILD)/fallback.ttf)\"" \
	    $< $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@
$(BUILD)/paragraph_regression: tests/paragraph_regression.c tests/hbref.h $(LIB_A) \
        $(BUILD)/examples/fixture.ttf $(BUILD)/vvar.ttf
	$(CC) $(CFLAGS) $(THREAD_FLAGS) $(BACKEND_FLAGS) -Isrc -Itests \
	    -DFDK_FIXTURE_FONT="\"$(abspath $(BUILD)/examples/fixture.ttf)\"" \
	    -DFDK_VVAR_FIXTURE="\"$(abspath $(BUILD)/vvar.ttf)\"" \
	    $< $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@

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
ifneq ($(filter -lxcb-randr,$(XCB_EXTRA)),)
	sh tests/randr.sh
endif
	sh tests/weston.sh
	sh tests/weston_scale.sh

$(BUILD)/emoji_test: tests/emoji_test.c $(LIB_A)
	$(CC) $(CFLAGS) $(THREAD_FLAGS) $(BACKEND_FLAGS) $< $(LIB_A) $(BACKEND_LIBS) $(LIBM) -o $@

.PHONY: check-examples
check-examples: examples $(BUILD)/x11_helper $(BUILD)/x11_cursor_helper
	python3 tests/examples.py $(BUILD)

$(BUILD)/x11_helper $(BUILD)/x11_cursor_helper: $(BUILD)/%: tests/%.c | $(BUILD)
	$(CC) -std=c17 -D_DEFAULT_SOURCE $< -lX11 -o $@
