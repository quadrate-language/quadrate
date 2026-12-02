#!/usr/bin/env bash

set -euo pipefail

tag="${TAG:?TAG must be set}"

git config --global --add safe.directory "$PWD"
git config --global user.email "klahr@r8.rs"
git config --global user.name "Quadrate Release Bot"

# Pin the AUR source to the commit the tag points at right now, so re-pointing
# the tag on GitHub later cannot change what AUR users build.
commit=$(git rev-parse --verify "refs/tags/$tag^{commit}")

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

git clone ssh://aur@aur.archlinux.org/quadrate.git "$work/aur"

cp pkg/aur/quadrate/PKGBUILD "$work/aur/PKGBUILD"
cd "$work/aur"
sed -i "s/^pkgver=.*/pkgver=$tag/" PKGBUILD
sed -i "s/^_commit=.*/_commit=$commit/" PKGBUILD
grep -qx "_commit=$commit" PKGBUILD || { echo "failed to pin _commit in PKGBUILD" >&2; exit 1; }
sed -i "s/^pkgrel=.*/pkgrel=1/" PKGBUILD
makepkg --printsrcinfo >.SRCINFO

git add PKGBUILD .SRCINFO
if git diff --cached --quiet HEAD -- PKGBUILD .SRCINFO; then
	echo "AUR PKGBUILD already at $tag — nothing to push."
else
	git commit -m "Bump to $tag"
	git push origin HEAD:master
fi
