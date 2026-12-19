#!/bin/sh
# Stage the newest Beige build in the owner's rigs: every rig folder in
# Rigs\ and Work-Rigs\ beside the repository (F:\Claude\Beige\Rigs,
# F:\Claude\Beige\Work-Rigs; $BEIGE_RIGS, a ';'-separated list, overrides).
# A rig is a folder there with its own beige.cfg (or an old 86box.cfg), nvr/
# and disk images, or a Beige.exe; a folder with none is searched one level
# down for rigs (Work-Rigs\<work>\<rig>), and otherwise left alone.
#
# The rigs are where the machines being tested live, so this only ever
# replaces the exe.  The
# cfg files, nvr/, disk images and whatever else is there are left alone.
#
# ROMs: no rig keeps a copy.  Every rig's roms is a directory junction to the
# shared set, F:\Claude\Beige-roms\GitHub\Roms (the BeigeEmu/Beige-roms clone;
# $BEIGE_ROMS overrides).  A rig without roms gets the junction.  A rig whose
# roms is still a real folder gives the shared set every file it lacks
# (copied in, never committed: that repository's session does that), and,
# once every file in it is in the shared set byte for byte, the folder is
# replaced by the junction -- a file that differs from the shared set's
# keeps the folder as it is, and is reported.  New ROMs are listed at the end
# and in new-roms.log beside the clone (F:\Claude\Beige-roms\GitHub): tell the
# Beige-roms session about them.
#
# Beige ISP is a project of its own (BeigeEmu/Beige-ISP): not staged here.
#
# Every build staged from a clean checkout is also kept in Builds\<hash>\
# beside the repository (F:\Claude\Beige\Builds; $BEIGE_BUILDS overrides),
# where tools/bisect-build.sh finds it: a bisect over recent history then
# needs no build.
#
# A development build (its title reads "pos-v...") gives every rig a
# Beige-Debug.bat: it starts the rig with a log file (beige.log), the
# automation connection on a TCP port of its own (from the rig's name; the
# token is written to the rig's automation.token) and the debug-command file
# debug_cmd.txt, so a running machine can be looked into.  A release build
# removes the file.
#
# The default is the static build (build-static: one self-contained exe).  A
# dynamic build (one that loads Qt6*.dll or other UCRT64 DLLs) is refused:
# rigs only ever get static builds (owner's ground rule, 2026-11-13), since a
# dynamic exe breaks as soon as the build folder it was deployed from goes.
#
# Usage: tools/stage-rig.sh [build-dir]
#        (run from the repo root, Git Bash)
#        BEIGE_ONLY_RIG=<rig folder> stages that one rig alone.
set -e
BUILD=${1:-build-static}
# The workspace, F:\Claude\Beige: the main checkout's parent, also from a
# git worktree (.claude\worktrees\<name>), whose own parent is not it.
WS=$(cd "$(git rev-parse --git-common-dir)/../.." && pwd)
RIG_ROOTS=${BEIGE_RIGS:-$WS/Rigs;$WS/Work-Rigs}
ROMS=${BEIGE_ROMS:-/f/Claude/Beige-roms/GitHub/Roms}
NEW_LOG="$ROMS/../new-roms.log"  # beside the clone, not in it
UCRT=/c/msys64/ucrt64
EXE="$BUILD/src/Beige.exe"
# strip and ldd from UCRT64; everything else stays Git Bash's own
# (MSYS2's usr/bin has a cygpath with another idea of /tmp).
export PATH="$UCRT/bin:$PATH"

[ -f "$EXE" ] || { echo "no $EXE - build first" >&2; exit 1; }
if grep -q -a 'Qt6Widgets.dll' "$EXE" || ldd "$EXE" | grep -qi '/ucrt64/'; then
    echo "$EXE is a dynamic build (it loads DLLs from MSYS2 UCRT64): refused." >&2
    echo "Rigs only get static builds; build build-static and stage that." >&2
    exit 1
fi
[ -d "$ROMS/machines" ] || { echo "no ROM set in $ROMS" >&2; exit 1; }
ROMS=$(cd "$ROMS" && pwd)
ROMS_WIN=$(cygpath -w "$ROMS")
TMP="$BUILD/stage-rig.tmp"
mkdir -p "$TMP"
: >"$TMP/new"

# The rig roots that exist, one per line.
ROOTS=$(echo "$RIG_ROOTS" | tr ';' '\n' | while IFS= read -r r; do
    if [ -n "$r" ] && [ -d "$r" ]; then (cd "$r" && pwd); fi  # a missing root is no error
done)
[ -n "$ROOTS" ] || { echo "no rig folders: none of $RIG_ROOTS exists" >&2; exit 1; }

# Only a Beige running from a rig blocks the copy (with $BEIGE_ONLY_RIG, only
# one running from that rig).
BUSY_ROOTS=$ROOTS
[ -n "$BEIGE_ONLY_RIG" ] && BUSY_ROOTS=$(cd "$BEIGE_ONLY_RIG" && pwd)
ROOTS_WIN=$(echo "$BUSY_ROOTS" | while IFS= read -r r; do printf '%s\\;' "$(cygpath -w "$r")"; done)
if ! powershell.exe -NoProfile -Command "\$roots = '$ROOTS_WIN'.Split(';') | Where-Object { \$_ }; if (Get-CimInstance Win32_Process -Filter \"Name='Beige.exe'\" | Where-Object { \$p = \$_.ExecutablePath; \$p -and (\$roots | Where-Object { \$p.StartsWith(\$_, 'OrdinalIgnoreCase') }) }) { exit 1 }" >/dev/null 2>&1; then
    echo "Beige is running from a rig; close it and stage again" >&2
    exit 2
fi

# Every rig: a subfolder of a rig root with a machine or an exe in it, or one
# level further down in a folder that is not a rig itself (a work's own
# folder of rigs, Work-Rigs\<work>\<rig>).  A rig holding a .stage-branch
# file belongs to that git branch: it gets builds of that branch only, and a
# build of that branch goes to such rigs only.
is_rig() {
    [ -f "$1/beige.cfg" ] || [ -f "$1/86box.cfg" ] || [ -f "$1/Beige.exe" ]
}
CANDS=$(echo "$ROOTS" | while IFS= read -r root; do
    for d in "$root"/*/; do
        d=${d%/}
        if is_rig "$d"; then
            echo "$d"
        elif [ -d "$d" ]; then
            for e in "$d"/*/; do
                e=${e%/}
                if is_rig "$e"; then echo "$e"; fi
            done
        fi
    done
done)
BRANCH=$(git branch --show-current)
OWNED=0
echo "$CANDS" | while IFS= read -r d; do
    [ -n "$d" ] && [ "$(cat "$d/.stage-branch" 2>/dev/null | tr -d '\r\n')" = "$BRANCH" ] && echo yes
done | grep -q yes && OWNED=1
RIGS=$(echo "$CANDS" | while IFS= read -r d; do
    [ -n "$d" ] || continue
    OWNER=$(cat "$d/.stage-branch" 2>/dev/null | tr -d '\r\n')
    if [ -n "$OWNER" ] && [ "$OWNER" != "$BRANCH" ]; then
        echo "Skipping $d (branch $OWNER's rig)" >&2
        continue
    fi
    [ -z "$OWNER" ] && [ "$OWNED" = 1 ] && continue
    echo "$d"
done)
# $BEIGE_ONLY_RIG: stage that one rig folder and no other (tools/new-rig.sh).
if [ -n "$BEIGE_ONLY_RIG" ]; then
    is_rig "$BEIGE_ONLY_RIG" || { echo "$BEIGE_ONLY_RIG is not a rig" >&2; exit 1; }
    RIGS=$(cd "$BEIGE_ONLY_RIG" && pwd)
fi
[ -n "$RIGS" ] || { echo "no rigs in $(echo "$ROOTS" | tr '\n' ' ')" >&2; exit 1; }

# A development build has "pos-v" in its title; one built without the
# automation connection still gets the log and debug commands.
DEV_BUILD=0
grep -q -a 'pos-v' "$EXE" && DEV_BUILD=1
AUTOMATION=0
grep -q -a 'automation-hold' "$EXE" && AUTOMATION=1
[ "$DEV_BUILD" = 1 ] && [ "$AUTOMATION" = 0 ] &&
    echo "warning: $EXE has no automation connection (configure with -DAUTOMATION=ON)" >&2

# Beige-Debug.bat for a rig (CRLF, as cmd.exe wants): a port of its own, from
# its name, in 47000-47999.
write_debug_bat() {
    RIG=$1
    port=$((47000 + $(basename "$RIG" | cksum | cut -d' ' -f1) % 1000))
    auto=""
    [ "$AUTOMATION" = 1 ] && auto=" --automation tcp:$port"
    {
        echo '@echo off'
        echo 'rem Written by tools/stage-rig.sh for development builds: starts this rig so a'
        echo 'rem running machine can be looked into.  beige.log is the log; debug_cmd.txt'
        [ "$AUTOMATION" = 1 ] &&
        echo "rem takes debug commands; automation listens on 127.0.0.1:$port (token in automation.token)." ||
        echo 'rem takes debug commands.'
        echo 'cd /d "%~dp0"'
        echo 'set BEIGE_DEBUG_CMD=%~dp0debug_cmd.txt'
        echo "start \"\" \"%~dp0Beige.exe\" --logfile \"%~dp0beige.log\"$auto --vmpath \"%CD%\""
    } | sed 's/$/\r/' >"$RIG/Beige-Debug.bat"
}

# The target of a junction (or other link), nothing for a plain folder.
link_target() {
    powershell.exe -NoProfile -Command "\$i = Get-Item -LiteralPath '$(cygpath -w "$1")' -Force -ErrorAction SilentlyContinue; if (\$i -and \$i.LinkType) { @(\$i.Target)[0] }" | tr -d '\r'
}

# Windows' own cmd.exe (MSYS2's usr/bin, first on PATH, has a "cmd" of its
# own), with no MSYS path conversion of /c and /J.
make_junction() {
    MSYS_NO_PATHCONV=1 MSYS2_ARG_CONV_EXCL='*' "$(cygpath -u "$SYSTEMROOT")/System32/cmd.exe" /c mklink /J "$(cygpath -w "$1")" "$ROMS_WIN" >/dev/null
}

same_path() {
    [ "$(echo "${1%\\}" | tr 'A-Z' 'a-z')" = "$(echo "${2%\\}" | tr 'A-Z' 'a-z')" ]
}

# A rig's roms folder: its ROMs the shared set lacks go into the shared set;
# if every file is then there byte for byte, the folder becomes the junction.
adopt_roms() {
    RIG=$1
    R="$RIG/roms"
    if [ -e "$R/.git" ]; then
        echo "  $R is a git repository: left as it is, not linked" >&2
        return
    fi
    (cd "$R" && find . -type f -print) >"$TMP/files"
    differ=0
    while IFS= read -r f; do
        f=${f#./}
        if [ ! -e "$ROMS/$f" ]; then
            mkdir -p "$(dirname "$ROMS/$f")"
            cp -p "$R/$f" "$ROMS/$f"
            printf '%s\t%s\n' "$f" "$RIG" >>"$TMP/new"
        fi
        if ! cmp -s "$R/$f" "$ROMS/$f"; then
            echo "  $R/$f differs from the shared set's" >&2
            differ=1
        fi
    done <"$TMP/files"
    if [ "$differ" = 1 ]; then
        echo "  $R kept (files above differ); not linked" >&2
        return
    fi
    # Every file is in the shared set: remove exactly those, then the
    # folders they leave empty.  Anything else left means the folder stays.
    while IFS= read -r f; do
        rm -f "$R/${f#./}"
    done <"$TMP/files"
    find "$R" -depth -type d -empty -delete
    if [ -e "$R" ]; then
        echo "  $R still holds something other than files; not linked" >&2
        return
    fi
    make_junction "$R"
    echo "  $R: its ROMs are in the shared set; now a junction to it"
}

# No rig keeps CD/DVD or floppy images attached: every cdrom_NN_image_path,
# cdrom_NN_iso_path, fdd_NN_fn and their image_history_NN lines go from its
# beige.cfg (the drives themselves stay).  A rig anywhere under Work-Rigs\
# (Work-Rigs\<rig> or a work's own folder, Work-Rigs\<work>\<rig>) may keep
# the images its work needs: one path per line in its .stage-keep-images,
# absolute (also MSYS /f/...) or relative to the rig folder, with / or \ (both sides are
# compared resolved, case ignored, as Beige resolves a relative path against
# the VM folder).  Rigs\ rigs always lose them all.
strip_images() {
    RIG=$1
    CFG="$RIG/beige.cfg"
    [ -f "$CFG" ] || return 0
    KEEP=/dev/null
    case "$RIG" in
        */Work-Rigs/?*) [ -f "$RIG/.stage-keep-images" ] && KEEP="$RIG/.stage-keep-images" ;;
    esac
    awk -v BINMODE=3 -v keepfile="$KEEP" -v rigdir="$(cygpath -m "$RIG")" '
        function norm(p,    n, i, a, out, k) {
            gsub(/\\/, "/", p)
            # An MSYS path (/f/...) is the drive path f:/...
            if (p ~ /^\/[A-Za-z](\/|$)/) p = substr(p, 2, 1) ":" substr(p, 3)
            if (p !~ /^[A-Za-z]:\// && p !~ /^\//) p = rigdir "/" p
            n = split(p, a, "/"); k = 0
            for (i = 1; i <= n; i++) {
                if (a[i] == "." || (a[i] == "" && i > 1)) continue
                if (a[i] == ".." && k > 1) { k--; continue }
                out[++k] = a[i]
            }
            p = out[1]; for (i = 2; i <= k; i++) p = p "/" out[i]
            return tolower(p)
        }
        BEGIN { while ((getline k < keepfile) > 0) { sub(/\r$/, "", k); if (k != "") keep[norm(k)] = 1 } }
        {
            line = $0; sub(/\r$/, "", line)
            if (line ~ /^[ \t]*(cdrom_[0-9][0-9]_(image_path|iso_path|image_history_[0-9][0-9])|fdd_[0-9][0-9]_(fn|image_history_[0-9][0-9])|(cdrom|fdd)_[0-9][0-9]_playlist(_position)?)[ \t]*=/) {
                v = line; sub(/^[^=]*=[ \t]*/, "", v); sub(/[ \t]+$/, "", v)
                if (!(norm(v) in keep)) { dropped++; next }
            }
            print
        }
        END { if (dropped) printf "%d\n", dropped > "/dev/stderr" }
    ' "$CFG" >"$TMP/cfg" 2>"$TMP/dropped"
    if [ -s "$TMP/dropped" ]; then
        cp "$TMP/cfg" "$CFG"
        echo "  $CFG: $(cat "$TMP/dropped") CD/floppy image line(s) removed"
    fi
}

# A moved or copied rig keeps the uuid of the folder it came from.  Beige
# (qt_util.cpp's generateUuid()) makes the uuid from the rig's own folder:
# a v5 UUID in the null namespace over the folder's canonical path with a
# trailing '/'.  With a network card configured, a uuid that doesn't match
# makes Beige ask "moved or copied?" in a box before its window -- an
# automation start since b6bc7289f answers "moved" by itself, an older exe
# waits there for ever.  So a uuid line that doesn't match the rig's folder
# goes; Beige writes the right one at its next start (no question then).
# Matching is by the path as this shell sees it; a false mismatch (a case
# difference, say) only costs a uuid Beige writes back unchanged.  Needs
# Python; without it the uuid is left as it is.
strip_stale_uuid() {
    RIG=$1
    CFG="$RIG/beige.cfg"
    [ -f "$CFG" ] || return 0
    old=$(sed -n 's/^[ \t]*uuid[ \t]*=[ \t]*\([0-9A-Fa-f-]*\).*/\1/p' "$CFG" | head -n 1)
    [ -n "$old" ] || return 0
    PY=$(command -v python3 || command -v python || command -v py) || return 0
    dir=$(cd "$RIG" && pwd -P) || return 0
    dir=$(cygpath -m "$dir")
    want=$("$PY" -c 'import sys, uuid; print(uuid.uuid5(uuid.UUID(int=0), sys.argv[1].rstrip("/") + "/"))' "$dir" 2>/dev/null | tr -d '\r') || return 0
    [ -n "$want" ] || return 0
    if [ "$(echo "$old" | tr 'A-F' 'a-f')" != "$want" ]; then
        awk -v BINMODE=3 '{ line = $0; sub(/\r$/, "", line) } line !~ /^[ \t]*uuid[ \t]*=/ { print }' "$CFG" >"$TMP/cfg" &&
            cp "$TMP/cfg" "$CFG" &&
            echo "  $CFG: uuid of another folder removed (Beige writes this one's)"
    fi
}

stage_rig() {
    RIG=$1
    strip_images "$RIG"
    strip_stale_uuid "$RIG"
    R="$RIG/roms"
    target=$(link_target "$R")
    if [ -n "$target" ]; then
        same_path "$target" "$ROMS_WIN" || echo "  $R is a link to $target, not to $ROMS_WIN: left as it is" >&2
    elif [ -d "$R" ]; then
        adopt_roms "$RIG"
    else
        make_junction "$R"
        echo "  $R: a junction to $ROMS_WIN"
    fi

    strip -o "$RIG/Beige.exe" "$EXE"
    if [ "$DEV_BUILD" = 1 ]; then
        write_debug_bat "$RIG"
    else
        rm -f "$RIG/Beige-Debug.bat"
    fi
    echo "Staged $(git describe --always --dirty) in $RIG (static)"
}

echo "$RIGS" | while IFS= read -r rig; do
    [ -n "$rig" ] && stage_rig "$rig"
done

# The bisect cache: this commit's exe, if it was built from exactly this
# commit (the commit it names, without -dirty) and the checkout is clean.
H=$(git rev-parse --short=9 HEAD)
if [ -z "$(git status --porcelain --untracked-files=no)" ] &&
   grep -q -a "$H" "$EXE" && ! grep -q -a "$H-dirty" "$EXE"; then
    CACHE="${BEIGE_BUILDS:-$WS/Builds}/$H"
    if [ ! -f "$CACHE/Beige.exe" ]; then
        mkdir -p "$CACHE"
        strip -o "$CACHE/Beige.exe" "$EXE"
        { git log -1 --format='%H%n%ad%n%s' --date=iso HEAD; echo "staged by tools/stage-rig.sh"; } >"$CACHE/COMMIT.txt"
        echo "Kept in $(cygpath -w "$CACHE") for bisects"
    fi
fi

# The ROMs this run gave the shared set.
if [ -s "$TMP/new" ]; then
    n=$(wc -l <"$TMP/new" | tr -d ' ')
    stamp=$(date '+%Y-%m-%d %H:%M:%S')
    sed "s/^/$stamp\t/" "$TMP/new" >>"$NEW_LOG"
    echo
    echo "$n new ROM file(s) copied into $ROMS_WIN (not committed; listed in $(cygpath -w "$NEW_LOG")):"
    cut -f1 "$TMP/new" | sed 's/^/  /'
    echo "Tell the Beige-roms session so it can commit them."
fi
rm -rf "$TMP"
