PREFIX ?= $(HOME)/.local
VERSION := 0.1.0
SDK_NAME := beeper_client_sdk_napi_binding.node
SDK_VERSION := 4.3.462
SDK_IMAGE := Beeper-$(SDK_VERSION)-x86_64.AppImage
SDK := .build/$(SDK_VERSION)/$(SDK_NAME)

# The interface stands on pkg/ui, the engine on the other packages. Blood's
# repository keeps them. Apply the local fixes to the pinned UI.
BLOOD_COMMIT := dc46fc4ff365e3d4cb233c3d78c94fb02cd45843
PACKAGES := abi ansi bsqlite html image md ui verify
WGPU := https://github.com/gfx-rs/wgpu-native/releases/download/v29.0.1.1/wgpu-linux-x86_64-release.zip
export BLOOD_CC := $(CURDIR)/tools/cc
export LD_LIBRARY_PATH := $(CURDIR)/.build/wgpu/lib$(if $(LD_LIBRARY_PATH),:$(LD_LIBRARY_PATH))
# System libraries, linked without needing their development packages.
LIBRARIES := cairo.so.2 pango-1.0.so.0 pangocairo-1.0.so.0 gio-2.0.so.0 gobject-2.0.so.0 glib-2.0.so.0 rsvg-2.so.2 qrencode.so.4 enchant-2.so.2 \
	gstreamer-1.0.so.0 gstapp-1.0.so.0 webkit2gtk-4.1.so.0 gtk-3.so.0 gdk-3.so.0 soup-3.0.so.0
ASSETS := $(wildcard engine/*.cjs) assets/NOTICES assets/words.txt $(wildcard assets/*.json assets/*.svg) assets/BleeperIcons.ttf $(wildcard assets/Inter-*.ttf)
DEPS := pkg/.commit .build/wgpu/lib/libwgpu_native.so .build/syslib/.done

.PHONY: all run check test install place version print-version release
# Blood builds of one workspace share their store, so one at a time.
.NOTPARALLEL:
all: bleeper bleeper-engine bleeper-signin .build/lean.node .build/ws/index.js $(SDK)
run: all
	./bleeper
# The interface starts the engine, which keeps the account, chats and media,
# and talks to it over a private socket. The engine opens the sign-in window.
bleeper: pkg/.resize $(wildcard app/*.blood lean/*.blood) workspace.blood $(DEPS)
	blood build bleeper.main -o .build/$@.new
	mv .build/$@.new $@
bleeper-engine: $(wildcard engine/*.blood lean/*.blood) workspace.blood $(DEPS)
	blood build engine.main --release -o .build/$@.new
	mv .build/$@.new $@
bleeper-signin: $(wildcard signin/*.blood) workspace.blood $(DEPS)
	blood build signin.main --release -o .build/$@.new
	mv .build/$@.new $@
.build/lean.node: $(wildcard lean/*.blood) workspace.blood $(DEPS)
	blood build lean --release --emit cdylib -o .build/lean.new
	mv .build/lean.new $@
check: $(DEPS)
	blood check lean
	blood check app
	blood check engine
	blood check signin
test: export BLOOD_CC := $(CURDIR)/tools/cc-test
test: $(DEPS)
	# Blood discovers the bundled UI guide even though only app can open windows.
	@set -e; for targets in "app lean" "engine signin"; do \
		status=0; blood test $$targets --engine native >.build/test.log 2>&1 || status=$$?; \
		cat .build/test.log; \
		grep -Eq 'executed=[1-9][0-9]* passed=[1-9][0-9]* failed=0 skipped=0 refused=[01]$$' .build/test.log; \
		if grep -q ' refused=1$$' .build/test.log; then \
			test "$$status" -eq 2; \
			grep -q '^refused ui.app.guide.main: .*service_wiring.*ui.WindowHost' .build/test.log; \
		else test "$$status" -eq 0; fi; \
	done

pkg/.resize: pkg/.commit tools/wayland-resize.patch tools/wayland-app-id.patch tools/windows-socket.patch tools/file-drop.patch
	@for p in $(filter %.patch,$^); do \
		patch -s -R -p1 -d pkg/ui --dry-run -f < $$p >/dev/null 2>&1 || patch -p1 -d pkg/ui -f < $$p || exit 1; \
	done
	touch $@
pkg/.commit:
	rm -rf pkg && mkdir -p pkg
	curl -fsSL --retry 3 --proto '=https' https://codeload.github.com/anomalyco/blood/tar.gz/$(BLOOD_COMMIT) | tar -xz --strip-components=2 -C pkg $(addprefix blood-$(BLOOD_COMMIT)/pkg/,$(PACKAGES))
	echo $(BLOOD_COMMIT) >$@
.build/syslib/.done: Makefile | .build
	mkdir -p $(@D)
	@set -e; for l in $(LIBRARIES); do \
		at=$$(PATH="$$PATH:/usr/sbin:/sbin" ldconfig -p | grep -F "lib$$l (" | grep x86-64 | sed 's/.*=> //' | head -1); \
		test -n "$$at" || { echo "Install the package with lib$$l"; exit 1; }; \
		ln -sf "$$at" "$(@D)/lib$${l%%.so*}.so"; \
	done
	touch $@
.build/wgpu/lib/libwgpu_native.so: | .build
	curl -fsSL --retry 3 --proto '=https' --proto-redir '=https' $(WGPU) -o .build/wgpu.zip
	echo '95a4d90c071005a98d03eab348beaa6b07e16eb00d1dcdb9f8348f75eb97ec5a  .build/wgpu.zip' | sha256sum --check
	rm -rf .build/wgpu && mkdir -p .build/wgpu
	bsdtar -xf .build/wgpu.zip -C .build/wgpu
	rm .build/wgpu.zip && touch $@
.build:
	mkdir -p $@
# Retrieve the standalone SDK from the pinned upstream Linux package.
# No Electron executable is installed or run.
$(SDK): | .build
	@command -v unsquashfs >/dev/null || { echo "Install squashfs-tools"; exit 1; }
	mkdir -p $(@D)
	set -eu; trap 'rm -f "$@.tmp" "$(@D)/$(SDK_IMAGE)"' EXIT; \
	curl -fsSL --retry 3 --proto '=https' --proto-redir '=https' https://beeper-desktop.download.beeper.com/builds/$(SDK_IMAGE) -o "$(@D)/$(SDK_IMAGE)"; \
	echo '74112295a9ab83a956efc5613cc52e9431a5dd11ac3ad229f7fc26732ae1e12e  $(@D)/$(SDK_IMAGE)' | sha256sum --check; \
	unsquashfs -processors 2 -o 944632 -cat "$(@D)/$(SDK_IMAGE)" resources/app.asar.unpacked/node_modules/@beeper/beeper-client-sdk/node/lib/napi-v8/$(SDK_NAME) >"$@.tmp"; \
	echo '7633adb66ce1b5e8c197f3275098daea6a799ccdc6583af1b588fff392670724  $@.tmp' | sha256sum --check; \
	mv "$@.tmp" "$@"
.build/ws/index.js: | .build
	curl -fsSL --proto '=https' https://registry.npmjs.org/ws/-/ws-8.23.4.tgz -o .build/ws.tgz
	echo '59990f8b4b3109a7ad3ce00796bf5bfc59a87e2897e9d104b799e0517339ac76  .build/ws.tgz' | sha256sum --check
	mkdir -p .build/ws
	tar -xzf .build/ws.tgz --strip-components=1 -C .build/ws
# make version V=1.2.3: every place that names the version
version:
	@echo '$(V)' | grep -Eq '^[0-9]+\.[0-9]+\.[0-9]+$$' || { echo "make version V=1.2.3"; exit 1; }
	sed -i -E 's/^(VERSION := ).*/\1$(V)/' Makefile
	sed -i -E 's/^(    version: ").*(")/\1$(V)\2/' app/package.blood engine/package.blood lean/package.blood signin/package.blood
	sed -i -E 's/^((pub|priv) const VERSION: str = ").*(")/\1$(V)\3/' engine/node.blood app/prefs.blood
print-version:
	@echo $(VERSION)
# Publishes the committed version for every platform.
release:
	tools/release.sh $(VERSION)
# Everything except Beeper's own library and the menu entry.
place:
	install -Dm755 bleeper $(PREFIX)/bin/bleeper
	install -Dm755 bleeper-engine $(PREFIX)/libexec/bleeper-engine
	install -Dm755 bleeper-signin $(PREFIX)/libexec/bleeper/bleeper-signin
	install -Dm755 .build/wgpu/lib/libwgpu_native.so $(PREFIX)/lib/bleeper/libwgpu_native.so
	install -Dm755 .build/lean.node $(PREFIX)/lib/bleeper/lean.node
	install -d $(PREFIX)/libexec/bleeper/ws/lib $(PREFIX)/share/bleeper
	install -m644 .build/ws/LICENSE .build/ws/index.js .build/ws/package.json $(PREFIX)/libexec/bleeper/ws/
	install -m644 .build/ws/lib/*.js $(PREFIX)/libexec/bleeper/ws/lib/
	install -m644 $(ASSETS) $(PREFIX)/share/bleeper/
install: all place
	install -Dm644 $(SDK) $(PREFIX)/lib/bleeper/$(SDK_NAME)
	install -d $(PREFIX)/share/applications
	install -Dm644 assets/bleeper.svg $(PREFIX)/share/icons/hicolor/scalable/apps/io.github.juccul.bleeper.svg
	sed 's|^Exec=.*|Exec="$(PREFIX)/bin/bleeper" %u|' bleeper.desktop > $(PREFIX)/share/applications/bleeper.desktop
	# Plasma keeps showing a replaced icon until it is told.
	-dbus-send --session --type=signal /KIconLoader org.kde.KIconLoader.iconChanged int32:0 2>/dev/null
include tools/win/win.mk
include tools/flatpak/flatpak.mk
