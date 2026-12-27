#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname -- "${BASH_SOURCE[0]}")/.."
projectDir="$PWD"
tag="${1:-}"
if [[ -n "$tag" && ! "$tag" =~ ^[Vv][0-9]+(\.[0-9]+){2}$ ]]; then
    echo "Expected a release tag such as V2.0.1" >&2
    exit 1
fi

mkdir -p build-archlinux
cd build-archlinux
version="${tag:1}"
version="${version:-1.0.0}"
archive="qsnote-$version.tar.gz"
if [[ -n "$tag" ]]; then
    curl --fail --location --retry 3 --output "$archive" \
        "https://github.com/qiushao/qsnote/archive/refs/tags/$tag.tar.gz"
    [[ "$(gzip -dc "$archive" | git get-tar-commit-id)" == "$(git rev-parse HEAD)" ]] || {
        echo "Release archive does not match the checked-out commit" >&2
        exit 1
    }
else
    git -C "$projectDir" archive --format=tar.gz --prefix="qsnote-$version/" -o "$PWD/$archive" HEAD
fi

checksum=$(sha256sum "$archive")
sed -e "s/^pkgver=.*/pkgver=$version/" \
    -e "s|/tags/V|/tags/${tag:0:1}|" \
    -e "s/^sha256sums=.*/sha256sums=('${checksum%% *}')/" \
    "$projectDir/packaging/aur/PKGBUILD" > PKGBUILD
if [[ -z "$tag" ]]; then
    sed -i "s|^source=.*|source=('$archive')|" PKGBUILD
fi
makepkg --force --cleanbuild
if [[ -n "$tag" ]]; then
    makepkg --force --source
fi
