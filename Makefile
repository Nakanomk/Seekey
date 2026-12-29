CC ?= cc
PKG_CONFIG ?= pkg-config
GLIB_COMPILE_RESOURCES ?= glib-compile-resources
WAYLAND_SCANNER ?= wayland-scanner

CFLAGS ?= -O2 -g
WARNINGS := -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers
TOUCHPAD_PKG := 'libinput >= 1.19'
PKGS := gtk4 wayland-client libevdev libudev $(TOUCHPAD_PKG) gio-unix-2.0 ncursesw json-glib-1.0
LIBS := -ldl -lm

# gtk4-layer-shell must be linked before GTK4 (which pulls in
# libwayland-client), otherwise the static constructor runs too late and
# gtk_layer_init_for_window() will fail.  Detect it via pkg-config and
# add its flags before the main PKGS libs.
# The pc file may be named gtk4-layer-shell-0.pc on some distros.
LAYER_SHELL_PKG := $(shell \
    if $(PKG_CONFIG) --exists gtk4-layer-shell-0 2>/dev/null; then \
        echo gtk4-layer-shell-0; \
    elif $(PKG_CONFIG) --exists gtk4-layer-shell 2>/dev/null; then \
        echo gtk4-layer-shell; \
    fi)
ifdef LAYER_SHELL_PKG
LAYER_SHELL_CFLAGS := $(shell $(PKG_CONFIG) --cflags $(LAYER_SHELL_PKG))
LAYER_SHELL_LIBS  := $(shell $(PKG_CONFIG) --libs $(LAYER_SHELL_PKG))
CFLAGS += $(LAYER_SHELL_CFLAGS)
else
LAYER_SHELL_LIBS :=
endif

PREFIX ?= /usr/local
BINDIR := $(PREFIX)/bin
DATADIR := $(PREFIX)/share/seekey
APPLICATIONSDIR := $(PREFIX)/share/applications
LOCALEDIR := $(PREFIX)/share/locale

# gettext package metadata. The preprocessor defaults in src/seekey.h
# can be overridden at compile time via -DGETTEXT_PACKAGE / -DLOCALEDIR.
GETTEXT_PACKAGE := seekey
DOMAIN := $(GETTEXT_PACKAGE)
VERSION := $(shell sed -n 's/^#define SEEKEY_VERSION "\([^"]*\)"/\1/p' src/seekey.h)
CPPFLAGS += -DGETTEXT_PACKAGE=\"$(GETTEXT_PACKAGE)\" -DLOCALEDIR=\"$(LOCALEDIR)\"

TARGET := seekey
SRC := src/main.c src/config.c src/gui.c src/fuzzel_menu.c src/style.c src/glass.c src/preview_session.c src/runtime_lock.c src/tui.c \
      src/window_state.c src/privacy_settings.c src/session_guard.c src/input_seat.c src/input.c src/keynames.c src/layer_shell.c src/bongo.c src/bongo_layout.c
RESOURCE_SRC := build/seekey-resources.c
RESOURCE_FILES := data/bongocat/base.png data/bongocat/highlights.png \
                  data/bongocat/left-up.png data/bongocat/right-up.png \
                  data/bongocat/left-down.png data/bongocat/right-down.png \
                  data/bongocat/LICENSE-MIT
GLASS_XML := protocols/seekey-stacklife-v1.xml
GLASS_H := build/seekey-stacklife-v1-client.h
GLASS_C := build/seekey-stacklife-v1-protocol.c
OBJ := $(SRC:.c=.o) $(RESOURCE_SRC:.c=.o) $(GLASS_C:.c=.o)

CPPFLAGS += -D_GNU_SOURCE -Ibuild
CFLAGS += $(WARNINGS) $(shell $(PKG_CONFIG) --cflags $(PKGS))
LDLIBS += $(LAYER_SHELL_LIBS) $(shell $(PKG_CONFIG) --libs $(PKGS)) $(LIBS)

# Translations
LINGUAS_FILE := po/LINGUAS
POTFILE := po/$(DOMAIN).pot
MO_FILES := $(patsubst %,locale/%/LC_MESSAGES/$(DOMAIN).mo,\
             $(shell cat $(LINGUAS_FILE) 2>/dev/null))

# Unity v2.7.0 (ThrowTheSwitch/Unity b6763fbd9cedfacaa89e2ad9fd00d615a234e355).
# Keep assertions enabled, including for the private GLib/D-Bus fixtures.
TEST_BIN := build/test_runner
PRIVACY_TEST_BIN := build/test_privacy_settings
TEST_CFLAGS := $(CFLAGS) -Isrc -Itests/vendor/unity -DSEEKEY_TEST -UG_DISABLE_ASSERT
TEST_HEADERS := $(wildcard src/*.h tests/*.h tests/vendor/unity/*.h)
TEST_SRCS := tests/test_main.c tests/test_config.c tests/test_tui.c tests/test_gui.c \
             tests/test_keynames.c tests/test_bongo.c tests/test_input.c tests/test_style.c \
             tests/test_window_state.c tests/test_runtime_lock.c \
             tests/test_preview_session.c tests/test_helpers.c tests/test_input_seat.c tests/test_session_guard.c
# Only the TUI and login1 guard need a separate test build. The GUI, input
# and seat fixtures include the implementations directly.
TEST_SRCS += tests/vendor/unity/unity.c src/tui.c src/session_guard.c
TEST_OBJ := src/config.o src/style.o src/keynames.o src/window_state.o src/runtime_lock.o \
            src/preview_session.o src/privacy_settings.o src/bongo.o src/bongo_layout.o \
            src/fuzzel_menu.o src/layer_shell.o
PRIVACY_TEST_OBJ := src/privacy_settings.o src/config.o src/preview_session.o src/runtime_lock.o

OVERLAY_TEST_BIN := build/test_input_overlay
OVERLAY_TEST_OBJ := $(filter-out src/main.o src/input.o,$(OBJ))
OVERLAY_TEST_SRCS := tests/test_input_overlay.c tests/test_input.c tests/test_keynames.c \
                     tests/test_style.c tests/test_bongo.c tests/test_helpers.c tests/vendor/unity/unity.c
OVERLAY_TEST_WRAPS := libevdev_next_event libevdev_new_from_fd \
                      libinput_get_event libinput_next_event_type libinput_event_get_type \
                      libinput_event_destroy libinput_get_fd libinput_dispatch

.PHONY: all clean install uninstall format pot mo check check-unit check-overlay check-privacy \
        check-meta check-niri check-installer check-all check-optics check-frames

all: $(TARGET) $(MO_FILES)

$(TARGET): $(OBJ)
	$(CC) $(LDFLAGS) $(OBJ) -o $@ $(LDLIBS)

-include $(OBJ:.o=.d)

%.o: %.c Makefile
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

src/glass.o: $(GLASS_H)

$(GLASS_H): $(GLASS_XML)
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) client-header $< $@

$(GLASS_C): $(GLASS_XML)
	@mkdir -p $(@D)
	$(WAYLAND_SCANNER) private-code $< $@

$(RESOURCE_SRC): data/seekey.gresource.xml $(RESOURCE_FILES)
	@mkdir -p $(@D)
	$(GLIB_COMPILE_RESOURCES) --sourcedir=data --generate-source \
	    --c-name=seekey --target=$@ $<

# Translation rules
$(POTFILE): $(SRC) src/seekey.h Makefile
	@command -v xgettext >/dev/null 2>&1 || { echo "xgettext not installed"; exit 0; }
	xgettext --language=C --from-code=UTF-8 \
	  --package-name=$(GETTEXT_PACKAGE) --package-version=$(VERSION) \
	  --copyright-holder="Seekey contributors" \
	  --msgid-bugs-address="https://github.com/Nakanomk/seekey/issues" \
	  --keyword=_ --keyword=N_ \
	  --add-comments=TRANSLATORS: \
	  --default-domain=$(DOMAIN) \
	  -o $@ $(SRC)

po/%.po: $(POTFILE)
	@command -v msgmerge >/dev/null 2>&1 || { echo "msgmerge not installed"; exit 0; }
	msgmerge --update --backup=none --previous $@ $<

locale/%/LC_MESSAGES/$(DOMAIN).mo: po/%.po
	@mkdir -p $(@D)
	msgfmt -o $@ $<

pot: $(POTFILE)

mo: $(MO_FILES)

install: all
	install -Dm755 $(TARGET) $(DESTDIR)$(BINDIR)/$(TARGET)
	install -Dm644 seekey.ini.example $(DESTDIR)$(DATADIR)/seekey.ini.example
	install -Dm644 data/dev.seekey.desktop \
	  $(DESTDIR)$(APPLICATIONSDIR)/dev.seekey.desktop
	install -Dm644 data/bongocat/LICENSE-MIT \
	  $(DESTDIR)$(PREFIX)/share/licenses/seekey/bongocat-LICENSE-MIT
	@for mo in $(MO_FILES); do \
	    lang=$$(echo $$mo | sed 's|^locale/\([^/]*\)/.*|\1|'); \
	    install -Dm644 $$mo $(DESTDIR)$(LOCALEDIR)/$$lang/LC_MESSAGES/$(DOMAIN).mo; \
	done

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/$(TARGET)
	rm -f $(DESTDIR)$(DATADIR)/seekey.ini.example
	rm -f $(DESTDIR)$(APPLICATIONSDIR)/dev.seekey.desktop
	rm -f $(DESTDIR)$(PREFIX)/share/licenses/seekey/bongocat-LICENSE-MIT
	@for lang in $(shell cat $(LINGUAS_FILE) 2>/dev/null); do \
	    rm -f $(DESTDIR)$(LOCALEDIR)/$$lang/LC_MESSAGES/$(DOMAIN).mo; \
	done

format:
	@command -v clang-format >/dev/null 2>&1 || { \
	    echo "clang-format not installed" >&2; exit 1; \
	}
	clang-format --style=file -i src/*.c src/*.h tests/*.c tests/*.h

$(TEST_BIN): $(TEST_SRCS) $(TEST_OBJ) $(TEST_HEADERS) src/gui.c src/input.c src/input_seat.c | $(TARGET)
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $(TEST_SRCS) $(TEST_OBJ) $(LDFLAGS) -o $@ $(LDLIBS)

$(PRIVACY_TEST_BIN): tests/test_privacy_settings.c $(PRIVACY_TEST_OBJ) $(TEST_HEADERS) | $(TARGET)
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) $< $(PRIVACY_TEST_OBJ) \
	    $(LDFLAGS) -Wl,--wrap=stat -o $@ $(LDLIBS)

$(OVERLAY_TEST_BIN): $(OVERLAY_TEST_SRCS) $(TEST_HEADERS) tests/test_input_worker.inc \
                     tests/test_input_frames.inc src/main.c src/input.c $(OVERLAY_TEST_OBJ)
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(TEST_CFLAGS) -DSEEKEY_TEST_OVERLAY $(OVERLAY_TEST_SRCS) \
	    $(OVERLAY_TEST_OBJ) $(LDFLAGS) $(foreach fn,$(OVERLAY_TEST_WRAPS),-Wl,--wrap=$(fn)) \
	    -o $@ $(LDLIBS)

check: check-unit check-overlay check-privacy check-meta

check-unit: $(TEST_BIN)
check-overlay: $(OVERLAY_TEST_BIN)
check-unit check-overlay:
	bash tests/run-gtk.sh ./$<

check-privacy: $(PRIVACY_TEST_BIN)
	env -u SEEKEY_TEST_PRIVATE_BUS -u SEEKEY_TEST_DELEGATE ./$<

check-meta:
	@for script in install.sh tests/*.sh contrib/niri/*.sh; do bash -n "$$script" || exit 1; done
	msgfmt --check --check-accelerators=_ -o /dev/null po/zh_CN.po
	@if command -v desktop-file-validate >/dev/null 2>&1; then \
	    desktop-file-validate data/dev.seekey.desktop; \
	fi

check-niri:
	python3 -B -m unittest discover -s contrib/niri -p test_installer.py

check-installer:
	bash tests/test_installer_input.sh

check-all: check check-niri check-installer

# Opt-in: the compositor needs a local patched build; frame timing needs an idle host.
check-optics: $(TARGET)
	bash contrib/niri/test-nested.sh "$(NIRI)"

check-frames: $(OVERLAY_TEST_BIN)
	bash tests/run-gtk.sh ./$< --frame-sample

clean:
	rm -f $(TARGET) $(OBJ) $(OBJ:.o=.d) $(TEST_BIN) $(OVERLAY_TEST_BIN) $(PRIVACY_TEST_BIN) $(RESOURCE_SRC) $(GLASS_H) $(GLASS_C)
	rm -rf locale
