#!/usr/bin/env bash
set -euo pipefail

version=${1:?expected release version}
build=$(realpath -- "${2:?expected configured build}")
sdl=$(realpath -- "${3:?expected shared SDL SDK}")
output=$(realpath -- "${4:?expected output directory}")
# The Debian variant is for local qualification on an existing Debian host.
# Noble release jobs always use the default and retain their exact ABI guards.
distribution=${5:-ubuntu-24.04}
case $distribution in
    ubuntu-24.04) mozjs='mozjs-115'; mozjs_runtime='libmozjs-115-0t64' ;;
    debian-13) mozjs='mozjs-128'; mozjs_runtime='libmozjs-128-0' ;;
    *) echo "Unsupported package distribution: $distribution" >&2; exit 2 ;;
esac
[[ $# == 4 || $# == 5 ]]
arch=$(dpkg --print-architecture)
[[ $version =~ ^[0-9]+\.[0-9]+\.[0-9]+$ && $arch =~ ^(amd64|arm64)$ ]]

work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
cd "$work"
stage=$work/debian/freej
DESTDIR="$stage" cmake --install "$build" --prefix /usr
lib="$stage/usr/lib/freej"
pkgconfig="$lib/pkgconfig/freej.pc"
grep -Fxq "Version: $version" "$pkgconfig"
grep -Eq "^Requires: $mozjs >= " "$pkgconfig"
# The FreeJ .deb is a runtime package. SDL is linked into libfreej on Noble.
rm -r -- "$stage/usr/include" "$lib/pkgconfig"
rm -- "$lib/libfreej.so"
install -d "$stage/usr/share/doc/freej/sdl" "$stage/DEBIAN"
for library in SDL3 SDL3_image SDL3_ttf; do
    install -m 644 "$sdl/share/licenses/$library/LICENSE.txt" "$stage/usr/share/doc/freej/sdl/$library.txt"
done
test ! -e "$lib/lib$mozjs.so"
"$stage/usr/bin/freej" -v 2>&1 | grep -F "freej version $version "

cat > debian/control <<'EOF'
Source: freej
Maintainer: Dyne.org Foundation <info@dyne.org>

Package: freej
Architecture: any
Description: FreeJ video mixer and live visual performance tool
EOF
cat > debian/shlibs.local <<'EOF'
libfreej 2 freej
EOF
dependencies=$(dpkg-shlibdeps -O -xfreej -l"$lib" -S"$stage" \
    "$stage/usr/bin/freej" "$lib/libfreej.so.2")
[[ $dependencies == shlibs:Depends=*"${mozjs_runtime}"* ]]
cat > "$stage/DEBIAN/control" <<EOF
Package: freej
Version: $version
Architecture: $arch
Maintainer: Dyne.org Foundation <info@dyne.org>
Section: video
Priority: optional
Depends: ffmpeg, ${dependencies#shlibs:Depends=}
Recommends: frei0r-plugins, libgl1, libegl1, libgl1-mesa-dri, libvulkan1, mesa-vulkan-drivers
Description: FreeJ video mixer and live visual performance tool
 FreeJ combines video, images and effects and runs JavaScript shows.
EOF

dpkg-deb --root-owner-group --build "$stage" "$output/freej-$distribution-$arch-dynamic.deb"
