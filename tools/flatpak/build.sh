#!/bin/sh
# build.sh ID VERSION FOLDER RIGHTS SIGN REPOSITORY: adds Bleeper to the repository.
set -eu
id=$1 version=$2 out=$3 rights=$4 sign=$5 repo=$6
umask 022
app=$(mktemp -d "$out/app.XXXXXX") && chmod 755 "$app"
flatpak build-init "$app" "$id" org.gnome.Platform org.gnome.Platform 51
to=$app/files
make --no-print-directory place PREFIX="$to"

install -m755 "$out/node/bin/node" tools/flatpak/apply_extra "$to/bin/"
for p in pdftoppm pdfinfo wl-copy wl-paste unsquashfs; do install -m755 "$(command -v $p)" "$to/bin/$p"; done
for l in libqrencode.so.4 "$(ldd "$to/bin/pdftoppm" | grep -o 'libpoppler\.so\.[0-9]*' | head -1)"; do
	at=$(PATH="$PATH:/usr/sbin:/sbin" ldconfig -p | grep -F "$l (" | grep x86-64 | sed 's/.*=> //' | head -1)
	install -m755 "$(readlink -f "$at")" "$to/lib/$l"
done
install -Dm644 "$out/node/LICENSE" "$to/share/licenses/node/LICENSE"
for p in poppler wl-clipboard squashfs-tools qrencode-libs; do
	[ ! -d /usr/share/licenses/$p ] || cp -r /usr/share/licenses/$p "$to/share/licenses/"
done

install -d "$to/share/applications" "$to/share/metainfo"
install -Dm644 assets/bleeper.svg "$to/share/icons/hicolor/scalable/apps/$id.svg"
sed "s/^Icon=.*/Icon=$id/" bleeper.desktop > "$to/share/applications/$id.desktop"
sed "s/@VERSION@/$version/; s/@DATE@/$(date -u +%F)/" tools/flatpak/metainfo.xml > "$to/share/metainfo/$id.metainfo.xml"

# What the runtime lacks here would be missing for everyone.
flatpak build "$app" sh -c 'for f in /app/bin/* /app/lib/*.so.* /app/lib/bleeper/* /app/libexec/bleeper-engine /app/libexec/bleeper/bleeper-signin; do ldd "$f" 2>&1 | sed "s|^|$f: |"; done' > "$out/libraries.log"
if grep 'not found' "$out/libraries.log"; then exit 1; fi

# shellcheck disable=SC2086
flatpak build-finish "$app" --command=bleeper $rights
flatpak build-export $sign --subject="Bleeper $version" "$repo" "$app" stable
# The version before stays for whoever is downloading it.
flatpak build-update-repo $sign --title=Bleeper --prune --prune-depth=1 "$repo"
