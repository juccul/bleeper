#!/bin/sh
# release.sh VERSION (or `make release`): publishes the committed version.
# The Windows installer comes from GitHub Actions; signing and publishing
# happen here, with the keys in ~/.config/bleeper-release. Can be run again
# after it stopped half-way.
set -eu
version=$1 tag=v$1
repo=juccul/bleeper site=https://juccul.github.io/bleeper
keys=${BLEEPER_KEYS:-$HOME/.config/bleeper-release}
stop() { echo "release: $*" >&2; exit 1; }

[ -f "$keys/windows.pem" ] && [ -d "$keys/gnupg" ] || stop "the signing keys are not in $keys"
[ -z "$(git status --porcelain)" ] || stop "commit your changes first"
[ "$(gh repo view $repo --json visibility --jq .visibility)" = PUBLIC ] || stop "$repo is private, so nobody could download the updates"
[ "$(gh release view "$tag" -R $repo --json isDraft --jq .isDraft 2>/dev/null)" != false ] || stop "$tag is already out; make version V=…"
git rev-parse -q --verify "refs/tags/$tag" >/dev/null || git tag "$tag"
[ "$(git rev-parse "$tag^{commit}")" = "$(git rev-parse HEAD)" ] || stop "$tag names another commit"

make test
work=$(mktemp -d .build/release.XXXXXX)
# Copies that are up to date only fetch what changed since the last release.
if git ls-remote --exit-code origin refs/heads/gh-pages >/dev/null; then
	git clone -q --depth 1 --branch gh-pages "$(git remote get-url origin)" "$work/old"
	cp -r "$work/old/repo" "$work/repo"
	mkdir -p "$work/repo/refs/remotes" "$work/repo/tmp"
fi
fingerprint=$(gpg --homedir "$keys/gnupg" --list-keys --with-colons | awk -F: '/^fpr/{print $10; exit}')
make flatpak FLATPAK_REPO="$work/repo" FLATPAK_SIGN="--gpg-sign=$fingerprint --gpg-homedir=$keys/gnupg"

git push origin HEAD "$tag"
echo "Waiting for the Windows installer…"
run= tries=0
while [ -z "$run" ]; do
	run=$(gh run list -R $repo --workflow windows.yml --branch "$tag" --limit 1 --json databaseId --jq '.[].databaseId')
	tries=$((tries + 1)); [ $tries -lt 30 ] || stop "GitHub did not start the build"
	[ -n "$run" ] || sleep 5
done
gh run watch "$run" -R $repo --exit-status --interval 20 >/dev/null || stop "the Windows build failed: gh run view $run -R $repo --log-failed"
gh run download "$run" -R $repo --name installer --dir "$work"
python3 tools/win/manifest.py "$version" "$work/Bleeper-$version-Setup.exe" "$keys/windows.pem" "$work/windows.json"

gh release view "$tag" -R $repo >/dev/null 2>&1 || gh release create "$tag" -R $repo --draft --verify-tag --title "Bleeper $version" --generate-notes
gh release upload "$tag" -R $repo --clobber "$work/Bleeper-$version-Setup.exe" "$work/windows.json" tools/flatpak/bleeper.flatpakref

# The Flatpak repository is a branch with a single commit.
mkdir "$work/site"
cp -r "$work/repo" "$work/site/repo"
cp tools/flatpak/bleeper.flatpakref "$work/site/"
touch "$work/site/.nojekyll"
git -C "$work/site" init -q -b gh-pages
# Git leaves out empty folders, and a repository's own locks are of no use there.
git -C "$work/site" add -A
git -C "$work/site" -c user.name="$(git config user.name)" -c user.email="$(git config user.email)" commit -q -m "Bleeper $version"
git -C "$work/site" push -q --force "$(git remote get-url origin)" gh-pages
gh api "repos/$repo/pages" >/dev/null 2>&1 || gh api -X POST "repos/$repo/pages" -f 'source[branch]=gh-pages' -f 'source[path]=/' >/dev/null

echo "Waiting for the Flatpak repository…"
tries=0
until curl -fsS -H 'Cache-Control: no-cache' "$site/repo/summary.idx?$tag-$tries" 2>/dev/null | cmp -s - "$work/repo/summary.idx"; do
	tries=$((tries + 1)); [ $tries -lt 60 ] || stop "$site does not show the new version"
	sleep 10
done
gh release edit "$tag" -R $repo --draft=false --latest >/dev/null
curl -fsSL "https://github.com/$repo/releases/latest/download/windows.json" | cmp - "$work/windows.json" || stop "the release is out, but its windows.json is not the expected one"
echo "Bleeper $version is out: https://github.com/$repo/releases/tag/$tag"
