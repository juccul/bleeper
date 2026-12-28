# Bleeper as a Flatpak: `make flatpak` adds it to the repository in FLATPAK_REPO.
# Needs Flatpak with org.gnome.Platform//51, and pdftoppm, wl-clipboard and
# unsquashfs, which go in along with what they need that the runtime lacks.
# FLATPAK_SIGN="--gpg-sign=KEY --gpg-homedir=FOLDER" signs it.
APP_ID := io.github.juccul.bleeper
FP := .build/flatpak
FP_NODE := https://nodejs.org/dist/v24.24.0/node-v24.24.0-linux-x64.tar.xz
FP_NODE_SUM := e18f625c59096773a08eabc889e41a9b44a265478ca3ad36441b66f8216dde17
FP_EXTRA := Beeper.AppImage:74112295a9ab83a956efc5613cc52e9431a5dd11ac3ad229f7fc26732ae1e12e:182020475::https://beeper-desktop.download.beeper.com/builds/$(SDK_IMAGE)
FLATPAK_SIGN ?=
FLATPAK_REPO ?= $(FP)/repo
# An update that asks for more than this is refused by the desktop, so an
# installed copy could not take it by itself.
FP_RIGHTS := --share=network --share=ipc --socket=wayland --socket=fallback-x11 --socket=pulseaudio --device=dri \
	--filesystem=home:ro --filesystem=xdg-download --filesystem=/run/media:ro --filesystem=/media:ro --filesystem=/mnt:ro \
	--talk-name=org.freedesktop.Notifications --talk-name=org.freedesktop.secrets --talk-name=org.kde.StatusNotifierWatcher \
	--talk-name=com.canonical.Unity

.PHONY: flatpak
flatpak: bleeper bleeper-engine bleeper-signin .build/lean.node .build/ws/index.js $(FP)/node/.done
	tools/flatpak/build.sh $(APP_ID) $(VERSION) $(FP) "$(FP_RIGHTS) --extra-data=$(FP_EXTRA)" "$(FLATPAK_SIGN)" $(FLATPAK_REPO)
$(FP)/node/.done:
	mkdir -p $(FP)/node
	$(call fetch,$(FP_NODE),$(FP)/node.tar.xz,$(FP_NODE_SUM))
	tar -xJf $(FP)/node.tar.xz --strip-components=1 -C $(FP)/node --wildcards '*/LICENSE' '*/bin/node'
	touch $@
