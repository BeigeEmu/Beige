#!/bin/bash
# The weekly build's own steps, run by .github/workflows/weekly.yml on GitHub.
#
#   tools/clau-weekly.sh plan                      is there anything new? writes go, sha, tag, slug and
#                                                  since to $GITHUB_OUTPUT (FORCE=true: build anyway)
#   tools/clau-weekly.sh notes <tag> <sha> <since> <folder>
#                                                  the notes, for the packages in the folder
#   tools/clau-weekly.sh publish <tag> <sha> <notes file> <folder>
#                                                  the pre-release with those packages
#   tools/clau-weekly.sh add <tag> <platform> <folder>
#                                                  a package that came later ("macOS arm64"); with
#                                                  none in the folder the notes say it is missing
#   tools/clau-weekly.sh prune [n]                 keep the newest n weeklies (8)
#
# A weekly is a pre-release on tag weekly-YYYY-MM-DD, so it is never GitHub's
# "Latest". Only `publish`, `add` and `prune` change anything on GitHub, and only
# weekly tags: releases are out of their reach.
set -euo pipefail
repo=${GH_REPO:-BeigeEmu/Beige}
weekly='^weekly-[0-9]{4}-[0-9]{2}-[0-9]{2}(-[0-9]+)?$'
platforms=("Windows x64|Beige-Windows-64-" "Linux x86_64|Beige-Linux-x86_64-" "macOS arm64|Beige-macOS-arm64-"
           "Haiku x86_64 (Qt)|beige-" "Haiku x86_64 (native)|beige_native-")
haiku_later="follows later: built separately"  # tools/clau-weekly-haiku.sh looks for it
die() { echo "weekly: $*" >&2; exit 1; }
is_weekly() { [[ $1 =~ $weekly ]] || die "'$1' is not a weekly's tag"; }
# Oldest first; the second one of a day (-2) comes after the first.
weekly_tags() { grep -E "$weekly" | sort -V || true; }

plan() {
    sha=$(git rev-parse HEAD)
    go=true
    for t in $(git tag --points-at "$sha"); do
        [[ $t =~ $weekly || $t == release-* ]] || continue
        echo "$t is this commit already"
        [ "${FORCE:-}" = true ] || go=false
    done
    since=$(git tag --merged "$sha" | weekly_tags | tail -n 1)
    [ -n "$since" ] || since=$(git describe --tags --abbrev=0 --match 'release-[0-9]*' "$sha" 2>/dev/null || true)
    day=$(date -u +%Y-%m-%d) tag=weekly-$day n=2
    while git rev-parse -q --verify "refs/tags/$tag" >/dev/null; do tag=weekly-$day-$n; n=$((n + 1)); done
    printf '%s\n' "go=$go" "sha=$sha" "tag=$tag" "slug=Weekly-${tag#weekly-}" "since=$since" | tee -a "${GITHUB_OUTPUT:-/dev/null}"
}

# The package in a folder; nothing when its build failed, and then there may be no folder either.
package() { [ ! -d "$1" ] || find "$1" -type f -name "$2*" | sort | sed -n 1p; }

row() {  # platform, name prefix, folder, text when there is none
    f=$(package "$3" "$2")
    if [ -n "$f" ]; then
        echo "| $1 | [$(basename "$f")](https://github.com/$repo/releases/download/$tag/$(basename "$f")) | \`$(sha256sum "$f" | cut -d' ' -f1)\` |"
    else
        echo "| $1 | $4 | |"
    fi
}

# Commit subjects as plain text: no Markdown, and no mention or issue link
# (upstream's numbers are not Beige's).
plain() { sed -e 's/[][\\`*_<>|~]/\\&/g' -e 's/[@#]/&\xe2\x80\x8b/g' -e 's/^/- /'; }

notes() {
    tag=$1 sha=$2 since=$3 dir=$4 max=100
    is_weekly "$tag"
    cat <<EOF
**A development build of Beige, made automatically and tested by nobody.** It can be broken, and can damage a machine's
configuration or disks: try it on a copy. For everyday use take the [latest release](https://github.com/$repo/releases/latest).

Built from [${sha:0:10}](https://github.com/$repo/commit/$sha). When you report a problem, give the text of the title bar.

| System | Package | SHA-256 |
|---|---|---|
EOF
    for p in "${platforms[@]}"; do
        none="not built this week: its build failed"
        [[ $p != macOS* ]] || none="still being built"
        [[ $p != Haiku* ]] || none="$haiku_later"
        row "${p%%|*}" "${p#*|}" "$dir" "$none"
    done
    echo
    range=$sha
    [ -z "$since" ] || range=$since..$sha
    # What went into master, not every commit of the branches merged there.
    count=$(git rev-list --count --first-parent "$range")
    echo "## Changes since ${since:-the beginning}"
    echo
    [ "$count" -gt 0 ] || echo "None."
    git log --first-parent -n $max --format=%s "$range" | plain
    [ "$count" -le $max ] || echo "- ... and $((count - max)) more"
    [ -z "$since" ] || { echo; echo "[Every commit](https://github.com/$repo/compare/$since...$sha)"; }
}

publish() {
    tag=$1 sha=$2 notes=$3 dir=$4
    is_weekly "$tag"
    mapfile -t files < <(find "$dir" -type f -name 'Beige-*' 2>/dev/null | sort)
    [ ${#files[@]} -gt 0 ] || die "no packages: nothing is published"
    gh release create "$tag" "${files[@]}" -R "$repo" --target "$sha" --title "Beige Weekly ${tag#weekly-}" \
        --notes-file "$notes" --prerelease --latest=false
}

add() {
    tag=$1 platform=$2 dir=$3 prefix=
    is_weekly "$tag"
    for p in "${platforms[@]}"; do [ "${p%%|*}" != "$platform" ] || prefix=${p#*|}; done
    [ -n "$prefix" ] || die "no platform '$platform'"
    f=$(package "$dir" "$prefix")
    [ -z "$f" ] || gh release upload "$tag" "$f" -R "$repo" --clobber
    new=$(row "$platform" "$prefix" "$dir" "not built this week: its build failed")
    tmp=$(mktemp)
    gh release view "$tag" -R "$repo" --json body -q .body | tr -d '\r' |
        awk -v start="| $platform |" -v new="$new" 'index($0, start) == 1 { $0 = new; n++ } { print } END { exit n != 1 }' > "$tmp" ||
        die "the notes of $tag have no line for $platform"
    gh release edit "$tag" -R "$repo" --notes-file "$tmp"
    rm -f "$tmp"
}

prune() {
    keep=${1:-8}
    [[ $keep =~ ^[1-9][0-9]*$ ]] || die "keep how many?"
    gh release list -R "$repo" -L 200 --json tagName,isPrerelease -q '.[]|select(.isPrerelease)|.tagName' |
        weekly_tags | head -n "-$keep" | while IFS= read -r t; do
            echo "removing $t"
            gh release delete "$t" -R "$repo" --cleanup-tag --yes < /dev/null
        done
}

cmd=${1:-}
case $cmd in
plan)    [ $# = 1 ] || die "usage: plan" ;;
notes)   [ $# = 5 ] || die "usage: notes <tag> <sha> <since> <folder>" ;;
publish) [ $# = 5 ] || die "usage: publish <tag> <sha> <notes file> <folder>" ;;
add)     [ $# = 4 ] || die "usage: add <tag> <platform> <folder>" ;;
prune)   [ $# -le 2 ] || die "usage: prune [n]" ;;
*)       sed -n '2,19p' "$0"; exit 1 ;;
esac
shift
"$cmd" "$@"
