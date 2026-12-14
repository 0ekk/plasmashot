#!/usr/bin/env bash
# Package the checkout, including unreleased source files, with reproducible
# archive headers. Only paths consumed by the application build are included.
set -euo pipefail
export LC_ALL=C
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
root=$(cd "$here/../.." && pwd -P)
pkgver=$(bash -c 'source "$1"; printf %s "$pkgver"' bash "$here/PKGBUILD")
archive=$(realpath -m -- "${1:-$here/plasmashot-$pkgver.tar.gz}")
tmp=$(mktemp -- "${archive}.XXXXXXXX")
trap 'rm -f -- "$tmp"' EXIT
cd "$root"
git ls-files -z --cached --others --exclude-standard -- CMakeLists.txt LICENSE cmake src/ocr src/plasma src/shared src/ui resources/licenses \
    src/plugin/timestamped_rgba.{cpp,hpp} src/plugin/recording_codec.hpp src/plugin/recording_state.{cpp,hpp} src/audio/{helper,echo_source,aec_policy}.{cpp,hpp} |
    sort -zu |
    tar --no-recursion --null --files-from=- --format=gnu --mtime=@0 --owner=0 --group=0 \
        --numeric-owner --mode='u+rwX,go+rX,go-w' --transform="s,^,plasmashot-$pkgver/," -cf - |
    gzip -n > "$tmp"
mv -- "$tmp" "$archive"
sha256sum -- "$archive"
