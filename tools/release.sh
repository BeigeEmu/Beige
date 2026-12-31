#!/bin/bash
# A Beige release, step by step (the owner's RELEASING.md has the whole story).
#
#   tools/release.sh prepare N          write version N in CMakeLists.txt and the website
#   tools/release.sh check N            what is still missing; changes nothing
#   tools/release.sh build N            tag, push, then the GitHub builds and the server's
#                                       Haiku build side by side, then collect
#   tools/release.sh github N [what]    only the GitHub builds ("windows linux macos", or fewer)
#                                       (macOS goes to WarpBuild when GitHub has no Mac free)
#   tools/release.sh haiku N            only the Haiku packages
#   tools/release.sh collect N          everything into the draft release and Versions\, checked
#   tools/release.sh publish N          publish the draft with its notes, then the website
#
# Git Bash on the main PC, in the checkout that has `master`. `build` and
# `publish` push to GitHub: only when the owner says so.
# Every step can be repeated after a failure. Release N keeps its packages, notes
# and build number (BUILD) in ../Versions/Release-N.
set -euo pipefail
repo=BeigeEmu/Beige
cmd=${1:-} N=${2:-}
cd "$(git -C "$(dirname "$0")" rev-parse --show-toplevel)"
case "$cmd" in prepare|check|build|github|haiku|collect|publish) ;; *) sed -n '2,19p' "$0"; exit 1 ;; esac
[[ $N =~ ^[0-9]+(\.[0-9]+)+$ ]] || { echo "usage: tools/release.sh $cmd <version, e.g. 0.3.9>" >&2; exit 1; }
tag=release-$N
main=$(dirname "$(git rev-parse --path-format=absolute --git-common-dir)")
dir=$main/../Versions/Release-$N
notes=$dir/Release-notes-$N.md
additions=$main/../Docs/Markdown/NEXT-ADDITIONS.md  # the owner's notes, outside the repository
packages=(
    "Beige-Windows-64-Release-$N.zip"
    "Beige-Linux-x86_64-Release-$N.AppImage"
    "Beige-macOS-arm64-Release-$N.zip"
    "beige-$N-1-x86_64.hpkg"
    "beige_native-$N-1-x86_64.hpkg"
)
die() { echo "release: $*" >&2; exit 1; }
say() { echo "==> $*"; }
version() { tr -d '\r' < CMakeLists.txt | sed -n 's/^ *VERSION \([0-9][0-9.]*\)$/\1/p' | head -n 1; }
draft() { gh release view "$tag" -R $repo --json isDraft -q .isDraft 2>/dev/null || echo none; }

prepare() {
    old=$(version)
    [ -n "$old" ] || die "no VERSION in CMakeLists.txt"
    [ "$old" != "$N" ] || { say "already at $N"; return; }
    sed -i "0,/^\( *VERSION \)${old//./\\.}/s//\1$N/" CMakeLists.txt
    sed -i "s/\(Download \|What's new in \)${old//./\\.}</\1$N</g" website/index.html
    [ "$(version)" = "$N" ] || die "CMakeLists.txt was not changed"
    [ "$(grep -c "Download $N<" website/index.html)" -ge 2 ] || die "website/index.html was not changed"
    say "$old -> $N in CMakeLists.txt and website/index.html"
}

# The checks before the build ("build") or before publishing ("publish").
check() {
    bad=0
    miss() { echo "  MISSING  $*"; bad=1; }
    ok() { echo "  ok       $*"; }
    [ "$(version)" = "$N" ] && ok "CMakeLists.txt is at $N" || miss "CMakeLists.txt is at $(version): tools/release.sh prepare $N"
    [ -z "$(git status --porcelain --untracked-files=no)" ] && ok "nothing uncommitted" || miss "uncommitted changes"
    [ "$(git branch --show-current)" = master ] && ok "on master" || miss "not on master"
    grep -q "id=\"v$N\"" website/whats-new.html && ok "What's new has $N" || miss "website/whats-new.html has no article for $N"
    grep -q "What's new in $N<" website/index.html && ok "the home page says $N" || miss "website/index.html does not say $N"
    grep -q "Release $N" "$additions" && ok "NEXT-ADDITIONS.md has $N" || miss "$additions does not mention Release $N"
    [ -s "$notes" ] && ok "release notes" || miss "release notes: $notes"
    if [ "${1:-build}" = build ]; then
        [ "$(draft)" != false ] && ok "$tag is not published yet" || miss "$tag is published already"
        ssh -o BatchMode=yes -o ConnectTimeout=10 -o LogLevel=ERROR "${HAIKU_SERVER:-server}" hostname >/dev/null 2>&1 &&
            ok "the server answers" || miss "the server does not answer on ssh (Haiku packages)"
    else
        for p in "${packages[@]}"; do [ -s "$dir/$p" ] && ok "$p" || miss "$p"; done
        [ "$(draft)" = true ] && ok "the draft release is there" || miss "no draft release $tag"
    fi
    # Not in the way of a release, but the owner should know.
    if [ "$(gh repo view $repo --json visibility -q .visibility)" = PUBLIC ]; then
        [ "$(gh api repos/$repo/actions/runners -q .total_count)" = 0 ] ||
            echo "  WARNING  the repository is public and has self-hosted runners: anyone's pull request could run code on them. Remove them."
    else
        echo "  WARNING  the repository is private: the website's download links do not work for anyone else"
    fi
    return $bad
}

# The build number of the release, fixed at its first build.
last_build() {
    mkdir -p "$dir"
    [ -s "$dir/BUILD" ] || echo $(($(tr -dc 0-9 < "$main/.build-number") + 1)) > "$dir/BUILD"
    echo $(($(cat "$dir/BUILD") - 1))
}

tag_and_push() {
    for t in "$tag" "v$N"; do
        if git rev-parse -q --verify "refs/tags/$t" >/dev/null; then
            [ "$(git rev-parse "$t^{commit}")" = "$(git rev-parse HEAD)" ] || die "tag $t is on another commit"
        else
            git tag -a "$t" -m "Beige Release $N"
        fi
    done
    say "pushing master and the tags"
    git push origin master "$tag" "v$N"
}

# Start release.yml for some platforms; the run's number goes to $id.
start_run() {  # <platforms> <macOS runner>
    since=$(date -u +%Y-%m-%dT%H:%M:%SZ)
    gh workflow run release.yml -R $repo --ref "$ref" -f release="$N" -f build="$last" -f platforms="$1" \
        -f macos_runner="$2" -f publish="${RELEASE_PUBLISH:-true}" >/dev/null || die "GitHub did not take the run ($1)"
    id=
    for _ in $(seq 20); do
        sleep 3
        id=$(gh run list -R $repo -w release.yml -b "$ref" --created ">=$since" --json databaseId,displayTitle \
            -q "[.[]|select(.displayTitle==\"Release $N ($1)\")][0].databaseId // empty")
        [ -z "$id" ] || break
    done
    [ -n "$id" ] || die "the run did not start ($1)"
    say "$1$([ "$1" != macos ] || echo " on $2"): https://github.com/$repo/actions/runs/$id"
}

run_state() { gh run view "$1" -R $repo --json status,conclusion -q '.status+" "+.conclusion' 2>/dev/null || true; }

# The machine that took the run's macOS job; "none" while it waits for one, nothing when GitHub does not answer.
mac_runner() {
    gh api "repos/$repo/actions/runs/$1/jobs" -q '[.jobs[]|select(.name|startswith("macOS"))][0]|if . == null or (.runner_name // "") == "" then "none" else .runner_name end' 2>/dev/null || true
}

# macOS has a run of its own: when no Mac of GitHub's takes it within
# $MACOS_WAIT minutes (10), it is cancelled and started on WarpBuild.  A build
# that did start and failed is not repeated there: it would fail again.
github() {
    what=${1:-windows linux macos}
    ref=${RELEASE_REF:-$tag}
    last=$(last_build)
    others= mac= other=
    for p in $what; do [ "$p" = macos ] && mac=1 || others="${others:+$others }$p"; done
    say "GitHub: $what, build $((last + 1))"
    [ -z "$others" ] || { start_run "$others" macos-15; other=$id; }
    [ -z "$mac" ] || { start_run macos macos-15; mac=$id; began=$SECONDS; where=github; }
    # Not `gh run watch`: one failed request ends it while the run goes on.
    failed=
    while [ -n "$other$mac" ]; do
        sleep "${RELEASE_POLL:-60}"
        if [ -n "$other" ]; then
            state=$(run_state "$other")
            if [[ $state == completed* ]]; then
                [ "$state" = "completed success" ] && say "GitHub: $others done" || failed="$failed $other"
                other=
            fi
        fi
        [ -n "$mac" ] || continue
        state=$(run_state "$mac")
        if [ "$state" = "completed success" ]; then say "macOS done ($where)"; mac=; continue; fi
        if [ $where = github ] && [ "$(mac_runner "$mac")" = none ] &&
           { [[ $state == completed* ]] || [ $((SECONDS - began)) -ge $((${MACOS_WAIT:-10} * 60)) ]; }; then
            say "GitHub has no Mac for it: cancelling run $mac, on to WarpBuild"
            if [[ $state != completed* ]]; then
                gh run cancel "$mac" -R $repo >/dev/null 2>&1 || true
                for _ in $(seq 40); do
                    state=$(run_state "$mac")
                    [[ $state != completed* ]] || break
                    sleep 3
                done
                [[ $state == completed* ]] || die "run $mac does not end: cancel it, then tools/release.sh github $N macos"
            fi
            # A Mac may have come, and finished, at the last moment.
            if [ "$state" = "completed success" ]; then say "macOS done ($where)"; mac=; continue; fi
            where=warpbuild
            start_run macos warp-macos-15-arm64-6x
            mac=$id
        elif [[ $state == completed* ]]; then
            failed="$failed $mac"
            mac=
        fi
    done
    [ -z "$failed" ] || {
        for id in $failed; do gh run view "$id" -R $repo || true; done
        die "a build failed: gh run view <run> -R $repo --log-failed, for:$failed; repeat it with: tools/release.sh github $N <platform>"
    }
    say "GitHub: done"
}

haiku() { bash tools/haiku-release.sh "$N" "$(last_build)" "$tag" "$dir"; }

collect() {
    [ "$(draft)" = true ] || die "no draft release $tag (a published one is not touched)"
    mkdir -p "$dir"
    for p in "${packages[@]}"; do
        case $p in
            *.hpkg)
                [ -s "$dir/$p" ] || die "no $p: tools/release.sh haiku $N"
                gh release upload "$tag" "$dir/$p" --clobber -R $repo ;;
            *)  gh release download "$tag" -p "$p" -D "$dir" --clobber -R $repo || die "$p is not in the draft: tools/release.sh github $N" ;;
        esac
    done
    # What is in the draft is what is here, and nothing else.
    (cd "$dir" && sha256sum -- "${packages[@]}" > SHA256SUMS)
    want=$(sed 's/^\([0-9a-f]*\) [ *]\(.*\)$/\2 sha256:\1/' "$dir/SHA256SUMS" | sort)
    have=$(gh release view "$tag" -R $repo --json assets -q '.assets[]|.name+" "+.digest' | sort)
    [ "$want" = "$have" ] || { diff <(echo "$want") <(echo "$have") || true; die "the draft's files are not the ones in $dir"; }
    unzip -tq "$dir/${packages[0]}" && unzip -tq "$dir/${packages[2]}"
    [ "$(head -c 4 "$dir/${packages[3]}")$(head -c 4 "$dir/${packages[4]}")" = hpkghpkg ] || die "an .hpkg is damaged"
    # Later development builds count on from the release.
    [ "$(tr -dc 0-9 < "$main/.build-number")" -ge "$(cat "$dir/BUILD")" ] || cp "$dir/BUILD" "$main/.build-number"
    say "all ${#packages[@]} packages are in the draft and in $dir"
    cat "$dir/SHA256SUMS"
}

publish() {
    check publish || die "not ready"
    gh release edit "$tag" -R $repo --title "Beige Release $N" --notes-file "$notes" --draft=false --latest
    say "published: https://github.com/$repo/releases/tag/$tag"
    bash tools/publish-website.sh --push "Beige $N"
}

case $cmd in
prepare) prepare ;;
check) check build ;;
github) github "${3:-}" ;;
haiku) haiku ;;
collect) collect ;;
publish) publish ;;
build)
    check build || die "not ready"
    last_build >/dev/null
    tag_and_push
    say "Haiku: on the server, log in $dir/haiku-build.log"
    haiku > "$dir/haiku-build.log" 2>&1 & hpid=$!
    grc=0; (github) || grc=$?
    hrc=0; wait $hpid || hrc=$?
    [ $hrc = 0 ] && say "Haiku: done" || { tail -n 25 "$dir/haiku-build.log"; echo "release: the Haiku build failed; repeat it with: tools/release.sh haiku $N" >&2; }
    [ $grc = 0 ] && [ $hrc = 0 ] || die "then: tools/release.sh collect $N"
    collect
    say "next: tools/release.sh publish $N"
    ;;
esac
