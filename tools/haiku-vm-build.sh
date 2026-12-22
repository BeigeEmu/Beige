#!/bin/bash
#
# Builds Beige for Haiku R1/beta6 x86_64 in a local Haiku VM: QEMU/KVM in
# WSL (or any Linux host with KVM), no GitHub runner needed.
#
#   tools/haiku-vm-build.sh start                 boot the VM (stays in the foreground;
#                                                 run it in a terminal of its own)
#   tools/haiku-vm-build.sh setup                 first time: format the work disk,
#                                                 install the build dependencies
#   tools/haiku-vm-build.sh build <qt|native> [package]
#                                                 copy this tree in, build, and with
#                                                 "package" make the .hpkg (and, but
#                                                 for a release, a .zip), fetched
#                                                 into dist-haiku/
#   tools/haiku-vm-build.sh ssh [command]         a shell (or a command) in the VM
#
# The VM is cross-platform-actions' Haiku image (the one GitHub's Haiku
# action boots: user "user", password "vagrant", sshd on), on IDE disks --
# Haiku's boot finds no partition on virtio -- with a second 40 GB disk
# mounted at /Work for the source and the build trees. It has a sound card
# (without one Haiku's media_addon_server crashes and its alert covers the
# screen) and a QEMU monitor at $HAIKU_VM_DIR/mon.sock: Haiku's screenshot
# tool captures black without a display, so take screens with the monitor's
# "screendump", and type or click with "sendkey" / "mouse_move" /
# "mouse_button". Everything lives in
# $HAIKU_VM_DIR (default ~/haiku-beige on the Linux side). Builds use -j 3
# (HAIKU_JOBS) per the ground rules.
#
# Build the packages for others on beta6, not on a nightly: the native UI
# built on a nightly doesn't start on beta6 ("Symbol not found", a virtual of
# BMenuItem was renamed), while a beta6 build runs on both.
#
# A release: NEXT_RELEASE=1 tools/haiku-vm-build.sh build <qt|native> package
# -- the title bar reads "Beige v<version>", the build number is this
# checkout's .build-number + 1 (as release.yml's) and the packages are named
# as a release's (tools/haiku-package.sh, BEIGE_RELEASE=1). A release gets a
# build tree of its own, made from nothing and removed afterwards.
# tools/haiku-release.sh does all of it on the owner's server.
#
# From Windows, run it through WSL: wsl -d Ubuntu -- bash tools/haiku-vm-build.sh ...
#
set -euo pipefail

dir=${HAIKU_VM_DIR:-$HOME/haiku-beige}
port=${HAIKU_VM_PORT:-2222}
jobs=${HAIKU_JOBS:-3}
src=$(cd "$(dirname "$0")/.." && pwd)
image_url=https://github.com/cross-platform-actions/haiku-builder/releases/download/v0.2.0/haiku-r1beta6-x86-64.qcow2

ssh_opts=(-p "$port" -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR -o ConnectTimeout=10)
vm() { sshpass -p vagrant ssh "${ssh_opts[@]}" user@127.0.0.1 "$@"; }

need() { command -v "$1" >/dev/null || { echo "haiku-vm-build: needs $1 (apt install $2)" >&2; exit 1; }; }

case ${1:-} in
start)
    need qemu-system-x86_64 qemu-system-x86
    mkdir -p "$dir" && cd "$dir"
    [ -f base.qcow2 ] || curl -fL -o base.qcow2 "$image_url"
    [ -f haiku.qcow2 ] || qemu-img create -q -f qcow2 -b base.qcow2 -F qcow2 haiku.qcow2
    [ -f work.qcow2 ] || qemu-img create -q -f qcow2 work.qcow2 40G
    echo "Haiku VM: ssh on 127.0.0.1:$port; Ctrl-C stops it."
    exec qemu-system-x86_64 -enable-kvm -cpu host -smp 6 -m 8G \
        -drive file=haiku.qcow2,if=ide,format=qcow2 \
        -drive file=work.qcow2,if=ide,format=qcow2 \
        -netdev user,id=n0,hostfwd=tcp:127.0.0.1:$port-:22 -device e1000,netdev=n0 \
        -audiodev none,id=snd0 -device intel-hda -device hda-duplex,audiodev=snd0 \
        -display none -monitor unix:mon.sock,server,nowait -serial file:serial.log
    ;;
setup)
    need sshpass sshpass
    vm 'set -e
        if ! df /Work 2>/dev/null | grep -q Work; then
            [ -d /Work ] || mkfs -q -t bfs /dev/disk/ata/0/slave/raw Work
            mkdir -p /Work; mount /dev/disk/ata/0/slave/raw /Work
        fi
        pkgman refresh
        pkgman install -y cmake ninja pkgconfig qt6_base_devel qt6_tools_devel \
            libsdl2_devel libsdl3_devel freetype_devel libpng16_devel zlib_devel zstd_devel \
            openal_devel libslirp_devel rtmidi_devel fluidsynth2_devel libsndfile_devel mesa_devel \
            libarchive_devel'
    ;;
build)
    need sshpass sshpass
    need rsync rsync
    variant=${2:?qt or native}
    case $variant in
        qt)     opts="-D QT=ON -D USE_QT6=ON" ;;
        native) opts="-D HAIKU_NATIVE=ON" ;;
        *)      echo "variant must be qt or native" >&2; exit 1 ;;
    esac
    # The work disk is not mounted again after a reboot of the VM.
    vm 'df /Work 2>/dev/null | grep -q Work || { mkdir -p /Work; mount /dev/disk/ata/0/slave/raw /Work; }'
    sshpass -p vagrant rsync -rlt --delete --exclude .git --exclude /.claude --exclude '/build*' --exclude /LatestVersions \
        --exclude .build-number --exclude dist-haiku -e "ssh ${ssh_opts[*]}" "$src/" user@127.0.0.1:/Work/beige/
    # The VM's copy has no .git: the title bar's commit ("pos-v0.3.3
    # rev.<commit>", cmake/NextBuildNumber.cmake) and the package's version
    # come from here. In WSL a Windows checkout's .git may only be readable
    # by Windows' git.exe.
    gitd() {
        git -C "$src" "$@" 2>/dev/null ||
            { command -v git.exe >/dev/null && git.exe -C "$(wslpath -w "$src")" "$@" 2>/dev/null | tr -d '\r'; }
    }
    # A build tree for each Haiku: objects made on a nightly don't belong in a
    # beta6 build (its libbe lacks symbols that the nightly's headers use).
    tree=/Work/build-$variant
    case $(vm uname -r) in *beta*) tree=$tree-beta ;; esac
    if [ -n "${NEXT_RELEASE:-}" ]; then
        tree=$tree-release
        vm "rm -rf $tree"
    fi
    commit=${BEIGE_COMMIT:-$(gitd describe --always --dirty --abbrev=9 --exclude='*')}
    last_release=${BEIGE_LAST_RELEASE:-$(gitd describe --tags --abbrev=0 --match 'v[0-9]*')}
    date=$(gitd log -1 --format=%cd --date=format:%Y%m%d || date +%Y%m%d)
    env="BEIGE_COMMIT='$commit' BEIGE_LAST_RELEASE='$last_release' NEXT_RELEASE='${NEXT_RELEASE:-}'"
    release= number=:
    if [ -n "${NEXT_RELEASE:-}" ]; then
        release=1
        # Before each try: a try that linked has counted one up.
        [ -f "$src/.build-number" ] && number="echo $(tr -dc 0-9 < "$src/.build-number") > .build-number"
    fi
    echo "==> Beige for Haiku, $variant UI, commit ${commit:-unknown}${release:+, release}"
    # Haiku beta6 sometimes loses pages of a file being written (seen in the
    # linked program, 2026-12-22: blank icons) and nothing reports an error but
    # the kernel, in the syslog: such a build is done again.
    # CMAKE_POLICY_VERSION_MINIMUM: Haiku's OpenALConfig.cmake declares a
    # minimum CMake version that CMake 4 rejects.
    vm "busy() { cat /var/log/syslog.old /var/log/syslog 2>/dev/null | grep -c 'returned error .Device/File/Resource busy'; }
        cd /Work/beige &&
        { [ -f $tree/build.ninja ] ||
          cmake -S . -B $tree --preset regular -G Ninja $opts -D CMAKE_POLICY_VERSION_MINIMUM=3.5; } || exit 1
        for try in 1 2 3 4; do
            touch $tree/.build-start; before=\$(busy); $number
            $env cmake --build $tree -j $jobs || exit 1
            [ \"\$(busy)\" = \"\$before\" ] && exit 0
            echo '==> Haiku lost part of what this build wrote (kernel: Resource busy): building it again'
            find $tree -type f \\( -name '*.o' -o -name '*.a' -o -name Beige \\) -newer $tree/.build-start -delete
        done
        echo 'haiku-vm-build: Haiku kept losing data; restart the VM' >&2; exit 1"
    if [ "${3:-}" = package ]; then
        # The stripped copy and the package can lose pages just as well.
        vm "busy() { cat /var/log/syslog.old /var/log/syslog 2>/dev/null | grep -c 'returned error .Device/File/Resource busy'; }
            cd /Work/beige || exit 1
            for try in 1 2 3 4; do
                before=\$(busy); rm -rf /Work/dist-$variant
                PKGREV='${PKGREV:-1}' BEIGE_RELEASE='$release' BEIGE_COMMIT='$commit' BEIGE_DATE='$date' bash tools/haiku-package.sh $variant $tree /Work/dist-$variant || exit 1
                sync
                [ \"\$(busy)\" = \"\$before\" ] && exit 0
                echo '==> Haiku lost part of the package: packaging again'
            done
            exit 1"
        mkdir -p "$src/dist-haiku"
        sshpass -p vagrant rsync -rt -e "ssh ${ssh_opts[*]}" user@127.0.0.1:/Work/dist-$variant/ "$src/dist-haiku/"
        ls -l "$src/dist-haiku"
        [ -z "$release" ] || vm "rm -rf $tree"
    fi
    ;;
ssh)
    need sshpass sshpass
    shift
    vm "$@"
    ;;
*)
    sed -n '3,22p' "$0"
    exit 1
    ;;
esac
