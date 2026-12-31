#!/bin/bash
# Adds the Haiku packages to the newest weekly: GitHub cannot build them, so the
# owner's server does (tools/haiku-release.sh). A scheduled task on the main PC runs
# this every day; it does nothing when the newest weekly has its packages.
#
#   tools/clau-weekly-haiku.sh           build and add what is missing
#   tools/clau-weekly-haiku.sh --check   only say what it would do
#
# Git Bash, with gh signed in. When the server is off or the build fails, the next
# day tries again; a weekly older than 3 days gets "not built this week" instead.
# The log is ../Versions/Weekly/haiku.log, beside the last weekly's packages.
set -euo pipefail
export GH_REPO=${GH_REPO:-BeigeEmu/Beige}
here=$(cd "$(dirname "$0")" && pwd)
root=$(git -C "$here" rev-parse --show-toplevel)
main=$(dirname "$(git -C "$root" rev-parse --path-format=absolute --git-common-dir)")
out=${WEEKLY_OUT:-$main/../Versions/Weekly}
later="follows later: built separately"
mkdir -p "$out"
if [ "${1:-}" != --check ]; then
    exec > >(tee -a "$out/haiku.log") 2>&1
    log=$!
    # The task's hidden console closes with this script: let the log be written first.
    trap 'exec >&- 2>&-; wait $log || true' EXIT
fi
say() { echo "[$(date '+%F %T')] $*"; }

tag=$(gh release list -R "$GH_REPO" -L 50 --json tagName,isPrerelease,isDraft \
        -q '.[]|select(.isPrerelease and (.isDraft|not))|.tagName' |
      { grep -E '^weekly-[0-9]{4}-[0-9]{2}-[0-9]{2}(-[0-9]+)?$' || true; } | sort -V | tail -n 1)
[ -n "$tag" ] || { say "no weekly yet"; exit 0; }
body=$(gh release view "$tag" -R "$GH_REPO" --json body -q .body)
variants=
[[ $body != *"| Haiku x86_64 (Qt) | $later"* ]] || variants="qt"
[[ $body != *"| Haiku x86_64 (native) | $later"* ]] || variants="$variants native"
[ -n "$variants" ] || { say "$tag has nothing to add"; exit 0; }
day=${tag#weekly-}; day=${day:0:10}
age=$((($(date -u +%s) - $(date -u -d "$day" +%s)) / 86400))
variants=${variants# }
say "$tag, $age days old, needs: $variants"
[ "${1:-}" != --check ] || exit 0

pkg=$out/$tag
add() { bash "$here/clau-weekly.sh" add "$tag" "Haiku x86_64 ($1)" "$2"; }
label() { [ "$1" = qt ] && echo Qt || echo native; }
if [ $age -gt 3 ]; then
    say "too old: marking it as not built"
    for v in $variants; do add "$(label $v)" "$pkg/none"; done
    exit 0
fi
git -C "$root" fetch -q "https://github.com/$GH_REPO.git" "refs/tags/$tag:refs/tags/$tag"
sha=$(git -C "$root" rev-parse "$tag^{commit}")
# The build number of its other packages (only in the log).
run=$(gh run list -R "$GH_REPO" -w weekly.yml -L 50 --json number,headSha -q "[.[]|select(.headSha==\"$sha\")][0].number // 0" || echo 0)
# Packages here already were built before, but not added (GitHub did not answer...).
build=
for v in $variants; do
    name=beige; [ $v = qt ] || name=beige_native
    compgen -G "$pkg/$name-*.hpkg" >/dev/null || build="$build $v"
done
[ -z "$build" ] || HAIKU_VARIANTS=${build# } bash "$here/haiku-release.sh" "$tag" "$run" "$sha" "$pkg"
for v in $variants; do
    add "$(label $v)" "$pkg"
    say "$tag: Haiku $v added"
done
# Only the newest weekly's packages are kept here.
find "$out" -mindepth 1 -maxdepth 1 -type d -name 'weekly-*' ! -name "$tag" -exec rm -rf {} +
