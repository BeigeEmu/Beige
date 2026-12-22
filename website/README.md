# Beige website

Static pages, no build step: open `index.html`, or serve this folder (`python -m http.server -d website`).

- `assets/hardware.js` is generated from the device tables in `src/`. After adding machines or cards, run
  `python tools/website-hardware.py`. The home page's card counts follow it.
- Release number: `tools/release.sh prepare N` writes it in `index.html` (two buttons and the "What's new" link). The
  links go to the latest release.
- What's new: `whats-new.html` has one `<article class="rel" id="v<release>">` per release, newest first. Copy the
  newest one and rewrite it: one or two `feat` blocks with a screenshot for what is worth seeing, then a `spec` grid of
  short items. Write for people who use Beige, from the release notes; no register names or commit lists.
- "Coming in the next release" on the home page (`<div class="next">`): at a release, what it announces moves to What's
  new; put in what comes next, or remove the block.
- Screenshots are WebP files in `assets/shots/`, listed in `screenshots.html`. From a PNG:
  `python -c "from PIL import Image; Image.open('a.png').convert('RGB').save('website/assets/shots/a.webp', quality=88, method=6)"`
- Publishing: `tools/publish-website.sh` shows what would change, `tools/publish-website.sh --push` publishes it to
  <https://beigeemu.github.io/>. The site is served from a public repository of its own, BeigeEmu/BeigeEmu.github.io
  (owner, 2026-12-18), because GitHub's free plan has no Pages for private ones. It holds only the files of this folder:
  edit them here, never there. Commit first: only committed files are published.
