#!/bin/sh
# Publish website/ to https://beigeemu.github.io/ (public repository
# BeigeEmu/BeigeEmu.github.io; GitHub Pages serves its main branch).
#
# Usage: tools/publish-website.sh           show what would change
#        tools/publish-website.sh --push    publish it
#
# Only committed files of website/ (but its README.md) go out, never anything
# else of this repository. Commits carry GitHub's no-reply address.
set -e
repo=https://github.com/BeigeEmu/BeigeEmu.github.io.git
root=$(git -C "$(dirname "$0")" rev-parse --show-toplevel)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

git clone -q "$repo" "$tmp/site"
cd "$tmp/site"
git symbolic-ref HEAD refs/heads/main
git rm -rqf --ignore-unmatch .
git -C "$root" archive HEAD:website | tar -x -C "$tmp/site"
rm -f README.md
touch .nojekyll
git -c core.autocrlf=false add -A
if git diff --cached --quiet; then
    echo "The site is up to date."
    exit 0
fi
git diff --cached --stat
if [ "$1" != "--push" ]; then
    echo "Nothing published. Run again with --push to publish."
    exit 0
fi
login=$(gh api user -q .login)
mail=$(gh api user -q .id)+$login@users.noreply.github.com
git -c user.name="$login" -c user.email="$mail" commit -q -m "${2:-Update the website}" \
    -m "Co-Authored-By: Claude Opus 5.6 <noreply@anthropic.com>"
git push -q origin main
echo "Published: https://beigeemu.github.io/"
