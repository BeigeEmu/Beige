#!/bin/bash
# The Haiku release build on the server: runs in its WSL, started by
# tools/haiku-release.sh from the main PC. Not for running by hand.
#
#   haiku-release-job.sh <job folder>
#
# The job folder holds src.tar.gz (the released commit) and job.env; the .hpkg
# files and SHA256SUMS go to its out/. It starts the beta6 VM unless it is
# running already, builds, tries each package in the VM, and shuts down a VM it
# started.
set -euo pipefail
job=$(cd "$1" && pwd)
# shellcheck disable=SC1091
. "$job/job.env"   # RELEASE LAST_BUILD COMMIT LAST_RELEASE WEEKLY PKGREV SHA256 JOBS VARIANTS SETUP
: "${RELEASE:?}" "${LAST_BUILD:?}" "${COMMIT:?}" "${SHA256:?}"
vmdir=${HAIKU_VM_DIR:-/root/haiku-beige-nightly}
export HAIKU_VM_PORT=${HAIKU_VM_PORT:-2223} HAIKU_JOBS=${JOBS:-3}
work=/root/haiku-release
mkdir -p "$work"
say() { echo "[$(date +%H:%M:%S)] $*"; }
die() { say "FAILED: $*" >&2; exit 1; }

exec 9>"$work/lock"
flock -n 9 || die "another Haiku release build is running"

ssh_opts=(-p "$HAIKU_VM_PORT" -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR
          -o ConnectTimeout=5 -o ServerAliveInterval=15 -o ServerAliveCountMax=8)
vm() { sshpass -p vagrant ssh "${ssh_opts[@]}" user@127.0.0.1 "$@" 9>&-; }

qemu=
start_vm() {
    say "starting the Haiku beta6 VM"
    setsid "$vmdir/start-beta6.sh" > "$work/vm.log" 2>&1 < /dev/null 9>&- &
    qemu=$!
    for _ in $(seq 60); do
        kill -0 "$qemu" 2>/dev/null || { cat "$work/vm.log"; die "the VM did not start"; }
        vm true 2>/dev/null && return 0
        sleep 4
    done
    die "the VM does not answer on ssh"
}
stop_vm() {
    [ -n "$qemu" ] || return 0
    say "shutting the VM down"
    vm 'sync; shutdown -q' >/dev/null 2>&1 || true
    for _ in $(seq 45); do kill -0 "$qemu" 2>/dev/null || { qemu=; return 0; }; sleep 2; done
    # beta6's kernel can stop in its debugger at shutdown; everything is synced by then.
    say "it hangs at shutdown: ending QEMU"
    kill "$qemu" 2>/dev/null || true
    sleep 3
    qemu=
}
trap stop_vm EXIT

say "Beige $RELEASE for Haiku, commit $COMMIT, build $((LAST_BUILD + 1)), -j $HAIKU_JOBS"
echo "$SHA256  $job/src.tar.gz" | sha256sum -c --quiet - || die "src.tar.gz is damaged"
rm -rf "$work/src" "$job/out"
mkdir -p "$work/src" "$job/out"
tar -C "$work/src" -xzf "$job/src.tar.gz"
echo "$LAST_BUILD" > "$work/src/.build-number"

if vm true 2>/dev/null; then say "the VM is running already: using it"; else start_vm; fi
case $(vm uname -r) in
    *beta*) ;;
    *) die "the running VM is a nightly; packages are built on beta6 (its build does not run there). Shut it down first" ;;
esac

export BEIGE_COMMIT=$COMMIT BEIGE_LAST_RELEASE=${LAST_RELEASE:-} PKGREV=${PKGREV:-1}
# A weekly is a release but for its title bar and its packages' version.
if [ -n "${WEEKLY:-}" ]; then unset NEXT_RELEASE; export BEIGE_WEEKLY=$RELEASE; else export NEXT_RELEASE=$RELEASE; fi
build=$work/src/tools/haiku-vm-build.sh
[ "${SETUP:-}" != 1 ] || bash "$build" setup 9>&-
for v in ${VARIANTS:-qt native}; do
    for try in 1 2; do
        say "building the $v package (try $try)"
        rc=0; timeout 60m bash "$build" build "$v" package 9>&- || rc=$?
        [ $rc != 0 ] || break
        # 124: the VM hangs; 255: it went away. (A hung compiler is dealt with in
        # the VM.) Anything else is an error in the build, the same the next time.
        case $rc in 124|255) ;; *) die "the $v build (exit $rc)" ;; esac
        [ $try = 1 ] && [ -n "$qemu" ] || die "the $v build hung (exit $rc); restart the VM"
        say "the VM hung: restarting it"
        stop_vm
        start_vm
    done
done

# Each package: unpacked in the VM, the program starts and lists its hardware.
for f in "$work"/src/dist-haiku/*.hpkg; do
    n=$(basename "$f")
    case $n in beige-"$RELEASE"-*|beige_native-"$RELEASE"-*) ;; *) die "$n is not version $RELEASE" ;; esac
    say "trying $n"
    sshpass -p vagrant scp -q -P "$HAIKU_VM_PORT" "${ssh_opts[@]:2}" "$f" user@127.0.0.1:/Work/smoke.hpkg 9>&-
    lines=$(vm "rm -rf /Work/smoke; mkdir -p /Work/smoke/roms && cd /Work/smoke && package extract /Work/smoke.hpkg >&2 &&
        { timeout 60 apps/Beige/Beige --vmpath /Work/smoke --rompath /Work/smoke/roms --list-hardware /Work/smoke/hw.txt --noconfirm >&2 || true; }
        wc -l < hw.txt; cd /; rm -rf /Work/smoke /Work/smoke.hpkg" | tr -dc 0-9)
    [ "${lines:-0}" -gt 1000 ] || die "$n does not run (${lines:-0} hardware lines)"
    say "$n runs ($lines hardware lines)"
    cp "$f" "$job/out/"
done
(cd "$job/out" && sha256sum -- *.hpkg > SHA256SUMS && cat SHA256SUMS)
say "done"
