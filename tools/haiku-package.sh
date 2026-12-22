#!/bin/bash
#
# Packages a Haiku build of Beige as a .zip and an .hpkg.
#
#   tools/haiku-package.sh <qt|native> <build dir> [output dir]
#
# PKGREV sets the package revision (default 1). BEIGE_RELEASE=1 packages a
# release: the version is CMakeLists.txt's alone and the zip is named
# Beige-Haiku-<Qt|Native>-<arch>-Release-<version>.zip, as the other releases.
#
# Runs on Haiku. The .hpkg's dependencies are worked out from the libraries
# the binary links to: each one is looked up in /boot/system/lib and its
# owning package (the SYS:PACKAGE attribute that packagefs sets) becomes a
# requirement.
#
# The Qt build is packaged as "beige", the native Be API build as
# "beige_native". Both install /bin/Beige, so they conflict with each other.

set -euo pipefail

die() { echo "haiku-package: $*" >&2; exit 1; }

[ $# -ge 2 ] || die "usage: $0 <qt|native> <build dir> [output dir]"
variant=$1
build=$(cd "$2" && pwd)
out=${3:-$PWD/dist}
src=$(cd "$(dirname "$0")/.." && pwd)

case $variant in
    qt)     pkg=beige;        other=beige_native; ui="Qt 6 user interface" ;;
    native) pkg=beige_native; other=beige;        ui="native Haiku (Be API) user interface" ;;
    *)      die "variant must be qt or native" ;;
esac

[ "$(uname -s)" = Haiku ] || die "run this on Haiku"
bin=$build/src/Beige
[ -x "$bin" ] || die "no binary at $bin"
arch=$(getarch 2>/dev/null || uname -m)

# The version from CMakeLists.txt (0.3.3), then ~git<date> because these are development
# builds of that version (in Haiku's version order "~" sorts first); a release
# (BEIGE_RELEASE=1) is the version alone.
base=$(sed -n '/^project(Beige/,/)/s/^ *VERSION \([0-9.]*\).*/\1/p' "$src/CMakeLists.txt")
[ -n "$base" ] || die "could not read the version from CMakeLists.txt"
# BEIGE_DATE / BEIGE_COMMIT: for a copy of the tree without .git (tools/haiku-vm-build.sh).
date=${BEIGE_DATE:-$(git -C "$src" log -1 --format=%cd --date=format:%Y%m%d 2>/dev/null || date +%Y%m%d)}
commit=${BEIGE_COMMIT:-$(git -C "$src" rev-parse --short=9 HEAD 2>/dev/null || echo unknown)}
version="${base}~git${date}"
[ "${BEIGE_RELEASE:-}" = 1 ] && version=$base
# The package revision: raise it (PKGREV=2 ...) for another release of the
# same version.
pkgrev=${PKGREV:-1}

work=$(mktemp -d /tmp/beige-package.XXXXXX)
trap 'rm -rf "$work"' EXIT

# --- dependencies ---------------------------------------------------------
requires=()
declare -A seen=()
for lib in $(objdump -p "$bin" | awk '$1 == "NEEDED" { print $2 }'); do
    file=
    for dir in /boot/system/lib /boot/system/develop/lib; do
        if [ -e "$dir/$lib" ]; then file=$(readlink -f "$dir/$lib"); break; fi
    done
    [ -n "$file" ] || die "$lib: not found in /boot/system/lib"
    owner=$(catattr -d SYS:PACKAGE "$file" 2>/dev/null || true)
    [ -n "$owner" ] || die "$lib: $file isn't in a package"
    name=${owner%%-*}
    case $name in
        haiku|haiku_*) continue ;;   # the base system
    esac
    if [ -z "${seen[$name]:-}" ]; then
        seen[$name]=1
        requires+=("$name")
    fi
done
# The Haiku it was built on is the oldest it is sure to run on: a build made on
# a nightly can use symbols that the last beta doesn't have.
haiku=$(catattr -d SYS:PACKAGE "$(readlink -f /boot/system/lib/libbe.so)" | sed 's/^haiku-//; s/-[0-9]*$//')
[ -n "$haiku" ] || die "could not read Haiku's version"
echo "==> $pkg $version-$pkgrev for Haiku $haiku or newer, requires: ${requires[*]:-(base system only)}"

# --- package contents -----------------------------------------------------
root=$work/root
mkdir -p "$root/apps/Beige" "$root/bin" "$root/data/deskbar/menu/Applications" \
         "$root/documentation/packages/$pkg"
cp "$bin" "$root/apps/Beige/Beige"
# The icon and signature attributes, from the resources the build added.
mimeset -f "$root/apps/Beige/Beige"
strip "$root/apps/Beige/Beige"
ln -s ../apps/Beige/Beige "$root/bin/Beige"
ln -s ../../../../apps/Beige/Beige "$root/data/deskbar/menu/Applications/Beige"
cp "$src/COPYING" "$root/documentation/packages/$pkg/"

readme=$work/README-Haiku.txt
cat > "$readme" << EOF
Beige $version for Haiku $arch, $ui
Built from commit $commit (https://github.com/BeigeEmu/Beige).

Beige needs its ROM set, which isn't included. Get it from
https://github.com/Xeon3D/roms and put the files in

    ~/config/non-packaged/data/Beige/roms

or in a "roms" folder next to the Beige binary.

The .hpkg installs Beige in /boot/system/apps/Beige, adds it to the Deskbar
menu and pulls in the libraries it needs. Install it with

    pkgman install ./$pkg-$version-$pkgrev-$arch.hpkg

To use the .zip instead, install the libraries first:

    pkgman install ${requires[*]:-}

Keyboard capture: while the mouse is captured, the system shortcuts
(Command+F-keys, Ctrl+Tab and so on) go to the emulated machine when the
system has BWindow::SetKeyboardGrab(), which needs a patched Haiku; see
https://github.com/Xeon3D/Haiku-grab-patcher. On an unpatched system Beige
runs normally and those shortcuts stay with Haiku.
EOF
cp "$readme" "$root/documentation/packages/$pkg/"

{
    echo "name $pkg"
    echo "version $version-$pkgrev"
    echo "architecture $arch"
    echo "summary \"Emulator of x86-based machines ($ui)\""
    echo "description \"Beige is a low-level emulator of x86-based PCs from 1981 to the"
    echo "early 2000s. This build uses the $ui. Built from commit $commit.\""
    echo "packager \"Xeon3D\""
    echo "vendor \"BeigeEmu\""
    # 88emu (the Sound Canvas, SOUNDCANVAS=ON by default) is GPLv3, so the build is.
    echo "licenses { \"GNU GPL v3\" }"
    echo "copyrights { \"2007-2026 the 86Box contributors, 2026 Beige\" }"
    echo "urls { \"https://github.com/BeigeEmu/Beige\" }"
    echo "provides {"
    echo "    $pkg = $version"
    echo "    cmd:Beige = $version"
    echo "    app:Beige = $version"
    echo "}"
    echo "requires {"
    echo "    haiku >= $haiku"
    for r in "${requires[@]}"; do echo "    $r"; done
    echo "}"
    echo "conflicts {"
    echo "    $other"
    echo "}"
} > "$work/.PackageInfo"

mkdir -p "$out"
out=$(cd "$out" && pwd)   # package create and zip run in other directories
hpkg=$out/$pkg-$version-$pkgrev-$arch.hpkg
rm -f "$hpkg"
(cd "$root" && package create -q -i "$work/.PackageInfo" "$hpkg")

zipdir=$work/zip/Beige
mkdir -p "$zipdir"
cp "$root/apps/Beige/Beige" "$src/COPYING" "$readme" "$zipdir/"
zip=$out/Beige-Haiku-$variant-$version-$arch.zip
if [ "${BEIGE_RELEASE:-}" = 1 ]; then
    case $variant in qt) name=Qt ;; native) name=Native ;; esac
    zip=$out/Beige-Haiku-$name-$arch-Release-$version.zip
fi
rm -f "$zip"
(cd "$work/zip" && zip -qry "$zip" Beige)

echo "==> $hpkg"
echo "==> $zip"
