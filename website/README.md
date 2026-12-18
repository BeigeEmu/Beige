# Beige website

Static pages, no build step: open `index.html`, or serve this folder (`python -m http.server -d website`).

- `assets/hardware.js` is generated from the device tables in `src/`. After adding machines or cards, run
  `python tools/website-hardware.py`. The home page's card counts follow it.
- Release number: "0.3.8" is written in `index.html` (two buttons and one sentence). The links go to the latest release.
- Screenshots are WebP files in `assets/shots/`, listed in `screenshots.html`.
- Publishing: `tools/publish-website.sh` shows what would change, `tools/publish-website.sh --push` publishes it to
  <https://beigeemu.github.io/>. The site is served from a public repository of its own, BeigeEmu/BeigeEmu.github.io
  (owner, 2026-12-18), because GitHub's free plan has no Pages for private ones. It holds only the files of this folder:
  edit them here, never there. Commit first: only committed files are published.
