<img src="assets/bleeper.svg" width="64" height="64" alt="">

# Bleeper

A standalone Linux and Windows desktop client for existing Beeper accounts, written in Blood. The interface uses the `pkg/ui` toolkit with the small patches in `tools`. A background process without a window, `bleeper-engine`, keeps the account, chats and media; it runs Beeper’s own client library in Node.js for sync, encryption and on-device networks. You sign in with an email code. `bleeper-signin` opens the websites of networks that need one in a private WebKitGTK or WebView2 window.

Bleeper is not affiliated with, endorsed by or sponsored by Beeper or Automattic Inc. Beeper is a trademark of Automattic Inc.

## Install

- **Linux:** `flatpak install --from https://github.com/juccul/bleeper/releases/latest/download/bleeper.flatpakref`
- **Windows 10 and 11:** run `Bleeper-…-Setup.exe` from the [latest release](https://github.com/juccul/bleeper/releases/latest).

Both fetch Beeper's client library from Beeper itself. When there is a new version, an **Update** button appears under the chats.

## Build

Run `make run`, `make test` or `make install` (defaults to `~/.local`). Building requires Blood 0.0.23, Clang 16+, Make, patch, curl, bsdtar and squashfs-tools, and only the runtime libraries below; no development packages.

Running needs a desktop keyring, Node.js, ffmpeg and poppler-utils, and these libraries. On Fedora: `cairo pango librsvg2 qrencode-libs enchant2 gstreamer1 gstreamer1-plugins-base gstreamer1-plugins-good gstreamer1-plugins-bad-free gstreamer1-plugin-libav gtk3 webkit2gtk4.1`. On Wayland, copying and pasting pictures needs `wl-clipboard`.

Use **Restore messages** to verify with a trusted Beeper device or enter your recovery key. Compare all seven emojis before confirming.

`make windows` builds the Windows programs on Linux (needs lld and zstd too), and `make flatpak` the Flatpak. To release: `make version V=1.2.3`, commit, `make release`.

## License

[BSD 3-Clause](LICENSE). The bundled icons, fonts and other third-party parts keep their own licenses, listed in [assets/NOTICES](assets/NOTICES). Beeper’s client library is not part of this project and is not covered.
