# Bleeper for Windows, built on Linux: `make windows` leaves everything the
# installer needs in .build/win. Needs lld besides the usual tools.
# Fetching Microsoft's headers and libraries accepts the licence of its Build Tools.
WIN := .build/win
TREE := $(WIN)/app
XWIN := https://github.com/Jake-Shadle/xwin/releases/download/0.10.0/xwin-0.10.0-x86_64-unknown-linux-musl.tar.gz
WEBVIEW := https://www.nuget.org/api/v2/package/Microsoft.Web.WebView2/1.0.4443.33
WEBVIEW_SUM := a570cb0767db31c525040c4f889aa32cedbd71ff92d5fc2e0e98b85f9530d44b
XWIN_SUM := d870eb4b2f390878af6da1ccd3cf321d22fcb72720984853b4be732ae597fc88
NODE := https://nodejs.org/dist/v24.24.0/node-v24.24.0-win-x64.zip
NODE_SUM := 97cde0e6f2bfc44422cdb37ea507ca06f257b8bd70852ee532d44684e46561fc
WIN_LIBRARIES := cairo pango-1.0 pangocairo-1.0 gobject-2.0 glib-2.0 rsvg-2 qrencode gstreamer-1.0 gstapp-1.0
WIN_DEPS := pkg/.resize $(WIN)/sdk/.done $(WIN)/webview2/.done $(WIN)/lib/.done
WIN_BUILD = mkdir -p $(@D) && BLOOD_CC=$(CURDIR)/tools/win/cc blood build $(1) --release --target x86_64-pc-windows-msvc -o $@.new && mv $@.new $@
fetch = curl -fsSL --retry 3 --proto '=https' --proto-redir '=https' $(1) -o $(2) && echo '$(3)  $(2)' | sha256sum --check

.PHONY: windows
windows: $(WIN)/out/bleeper.exe $(WIN)/out/bleeper-engine.exe $(WIN)/out/bleeper-signin.exe $(WIN)/Bleeper.exe $(WIN)/node/.done .build/ws/index.js
	rm -rf $(TREE) && mkdir -p $(TREE)/bin $(TREE)/libexec/bleeper/ws/lib $(TREE)/share/bleeper $(TREE)/licenses
	cp $(WIN)/out/bleeper.exe $(WIN)/out/bleeper-engine.exe $(WIN)/out/bleeper-signin.exe $(WIN)/lib/*.dll $(WIN)/lib/*.exe $(WIN)/node/node.exe $(TREE)/bin/
	cp -r $(WIN)/lib/gstreamer $(TREE)/bin/
	cp -r $(WIN)/lib/licenses/. $(TREE)/licenses/
	cp $(WIN)/node/LICENSE $(TREE)/licenses/node.txt
	cp $(WIN)/webview2/LICENSE.txt $(TREE)/licenses/webview2.txt
	cp .build/ws/LICENSE .build/ws/index.js .build/ws/package.json $(TREE)/libexec/bleeper/ws/
	cp .build/ws/lib/*.js $(TREE)/libexec/bleeper/ws/lib/
	cp $(ASSETS) $(TREE)/share/bleeper/
	python3 tools/win/res.py --picture $(TREE)/bin/bleeper.png
	cp -r $(WIN)/msys/ucrt64/share/zoneinfo $(TREE)/share/
	rm -rf $(TREE)/share/zoneinfo/right $(TREE)/share/zoneinfo/posix
$(WIN)/out/bleeper.exe: $(wildcard app/*.blood lean/*.blood lean/win/*) workspace.blood $(WIN)/icon.res $(WIN_DEPS)
	$(call WIN_BUILD,bleeper.main)
$(WIN)/out/bleeper-engine.exe: $(wildcard engine/*.blood engine/win/* lean/*.blood lean/win/*) workspace.blood $(WIN)/icon.res $(WIN_DEPS)
	$(call WIN_BUILD,engine.main)
$(WIN)/out/bleeper-signin.exe: $(wildcard signin/*.blood signin/win/*) workspace.blood $(WIN)/icon.res $(WIN_DEPS)
	$(call WIN_BUILD,signin.windows.main)
$(WIN)/Bleeper.exe: tools/win/launcher.c $(WIN)/icon.res $(WIN)/version.res $(WIN_DEPS)
	tools/win/cc --target=x86_64-pc-windows-msvc -std=c23 -O2 -DUNICODE -DWIN32_LEAN_AND_MEAN -D_CRT_SECURE_NO_WARNINGS $< $(WIN)/version.res -o $@ -fuse-ld=lld -luser32
$(WIN)/icon.res: tools/win/res.py assets/bleeper.ico
	mkdir -p $(@D)
	python3 tools/win/res.py --icon $@
$(WIN)/version.res: tools/win/res.py Makefile
	mkdir -p $(@D)
	python3 tools/win/res.py $(VERSION) $@
$(WIN)/sdk/.done:
	mkdir -p $(WIN)/dl
	$(call fetch,$(XWIN),$(WIN)/dl/xwin.tar.gz,$(XWIN_SUM))
	tar -xzf $(WIN)/dl/xwin.tar.gz --strip-components=1 -C $(WIN)/dl --wildcards '*/xwin'
	$(WIN)/dl/xwin --accept-license --arch x86_64 --cache-dir $(WIN)/dl/xc splat --output $(WIN)/sdk
	touch $@
$(WIN)/webview2/.done:
	mkdir -p $(WIN)/dl $(WIN)/webview2/include $(WIN)/webview2/lib
	$(call fetch,$(WEBVIEW),$(WIN)/dl/webview2.zip,$(WEBVIEW_SUM))
	rm -rf $(WIN)/dl/wv && mkdir $(WIN)/dl/wv && bsdtar -xf $(WIN)/dl/webview2.zip -C $(WIN)/dl/wv
	cp $(WIN)/dl/wv/build/native/include/WebView2*.h $(WIN)/webview2/include/
	cp $(WIN)/dl/wv/build/native/x64/WebView2LoaderStatic.lib $(WIN)/webview2/lib/
	cp $(WIN)/dl/wv/LICENSE.txt $(WIN)/webview2/ && touch $@
$(WIN)/lib/.done: tools/win/deps.py tools/win/libraries.lock
	python3 tools/win/deps.py fetch $(WIN)/msys
	python3 tools/win/deps.py pick $(WIN)/msys $(WIN)/lib
	mkdir -p $(WIN)/implib
	for l in $(WIN_LIBRARIES); do cp $(WIN)/msys/ucrt64/lib/lib$$l.dll.a $(WIN)/implib/$$l.lib || exit 1; done
	touch $@
$(WIN)/node/.done:
	mkdir -p $(WIN)/dl $(WIN)/node
	$(call fetch,$(NODE),$(WIN)/dl/node.zip,$(NODE_SUM))
	bsdtar -xf $(WIN)/dl/node.zip --strip-components=1 -C $(WIN)/node '*/node.exe' '*/LICENSE'
	touch $@
