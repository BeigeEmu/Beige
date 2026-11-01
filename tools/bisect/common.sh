# Shared by the tools/bisect-*.sh scripts (sourced, not run).
#
# The bisect lives beside the repository, in the workspace (F:\Claude\Beige):
#   Bisect\src      a git worktree of this repository: the commit under test
#   Bisect\build    its one build directory, so every step builds incrementally
#   Bisect\rig      the path of the bisect rig in use (written by bisect-rig.sh)
#   Bisect\results  per commit: the automatic test's output, log, screenshots
#   Builds\<hash>   every exe built or staged, by commit (9 hex digits), reused
#   Work-Rigs\<name>-bisect   bisect rigs (tools/bisect-rig.sh)
# $BEIGE_BISECT and $BEIGE_BUILDS override the first two folders.

TOOLS=$(cd "$(dirname "$0")" && pwd)       # this repository's tools/
case "$TOOLS" in */tools/bisect) TOOLS=${TOOLS%/bisect} ;; esac
REPO=$(cd "$TOOLS/.." && pwd)
WS=$(cd "$REPO/.." && pwd)                 # F:\Claude\Beige
BISECT=${BEIGE_BISECT:-$WS/Bisect}
SRC="$BISECT/src"
BUILD="$BISECT/build"
BUILDS=${BEIGE_BUILDS:-$WS/Builds}
ROMS=${BEIGE_ROMS:-/f/Claude/Beige-roms/GitHub/Roms}
UCRT=/c/msys64/ucrt64

die() { echo "$*" >&2; exit 1; }

# The cache key for a commit: its hash, 9 hex digits (as the title bar shows).
short_hash() {
    git -C "${2:-$REPO}" rev-parse --verify --quiet --short=9 "$1^{commit}"
}

# The bisect rig recorded by bisect-rig.sh.
bisect_rig() {
    [ -f "$BISECT/rig" ] || die "no bisect rig: run tools/bisect-rig.sh <rig-name> first"
    RIG=$(cat "$BISECT/rig")
    [ -d "$RIG" ] || die "bisect rig $RIG is gone: run tools/bisect-rig.sh again"
    echo "$RIG"
}

# A rig's automation port, as tools/stage-rig.sh picks it: 47000-47999 from
# its name.
rig_port() {
    echo $((47000 + $(basename "$1" | cksum | cut -d' ' -f1) % 1000))
}

# The Beige processes running from a folder, as "pid" lines.
pids_in() {
    powershell.exe -NoProfile -Command "\$d = '$(cygpath -w "$1")\\'; Get-CimInstance Win32_Process -Filter \"Name='Beige.exe'\" | Where-Object { \$_.ExecutablePath -and \$_.ExecutablePath.StartsWith(\$d, 'OrdinalIgnoreCase') } | ForEach-Object { \$_.ProcessId }" | tr -d '\r'
}

# Close every Beige running from the rig (the disk is restored before the
# next run, so nothing it was doing is kept).
stop_rig() {
    for pid in $(pids_in "$1"); do
        taskkill //F //PID "$pid" >/dev/null 2>&1 || true
    done
    # Windows lets go of the exe and the disk image a moment after the kill.
    i=0
    while [ -n "$(pids_in "$1")" ] && [ $i -lt 20 ]; do
        sleep 0.5; i=$((i + 1))
    done
}

# Put the rig back as it was when bisect-rig.sh made it: its disk images, nvr
# and beige.cfg from .bisect-pristine.  An image is copied only when it has
# changed since (a restored copy keeps the pristine one's time and size).
restore_rig() {
    P="$1/.bisect-pristine"
    [ -d "$P" ] || die "$1 has no .bisect-pristine: not a bisect rig"
    for f in "$P"/*; do
        n=$(basename "$f")
        [ "$n" = nvr ] && continue
        if [ -f "$1/$n" ] && [ ! "$1/$n" -nt "$f" ] && [ ! "$f" -nt "$1/$n" ] &&
           [ "$(stat -c %s "$1/$n")" = "$(stat -c %s "$f")" ]; then
            continue
        fi
        echo "Restoring $n"
        cp -p "$f" "$1/$n"
    done
    rm -rf "$1/nvr"
    cp -rp "$P/nvr" "$1/nvr"
    rm -f "$1/automation.token"
}

# Beige-Debug.bat for the rig, as tools/stage-rig.sh writes it (CRLF): a log,
# the debug-command file and, when the exe has it, the automation connection.
write_debug_bat() {
    port=$(rig_port "$1")
    auto=""
    grep -q -a 'automation-hold' "$1/Beige.exe" && auto=" --automation tcp:$port"
    {
        echo '@echo off'
        echo 'rem Written by tools/bisect-step.sh: starts the commit under test.  beige.log is'
        echo 'rem the log; debug_cmd.txt takes debug commands;'
        [ -n "$auto" ] &&
        echo "rem automation listens on 127.0.0.1:$port (token in automation.token)." ||
        echo 'rem this build has no automation connection.'
        echo 'cd /d "%~dp0"'
        echo 'set BEIGE_DEBUG_CMD=%~dp0debug_cmd.txt'
        echo "start \"\" \"%~dp0Beige.exe\" --logfile \"%~dp0beige.log\"$auto --vmpath \"%CD%\""
    } | sed 's/$/\r/' >"$1/Beige-Debug.bat"
}

# Windows' own cmd.exe (MSYS2's usr/bin may have a "cmd" of its own).
wincmd() {
    MSYS_NO_PATHCONV=1 MSYS2_ARG_CONV_EXCL='*' "$(cygpath -u "$SYSTEMROOT")/System32/cmd.exe" /c "$@"
}
