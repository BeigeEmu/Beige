# Beige website

Static pages, no build step: open `index.html`, or serve this folder (`python -m http.server -d website`).

- `assets/hardware.js` is generated from the device tables in `src/`. After adding machines or cards, run
  `python tools/website-hardware.py`. The home page's card counts follow it.
- Release number: "0.3.8" is written in `index.html` (two buttons and one sentence). The links go to the latest release.
- Screenshots are WebP files in `assets/shots/`, listed in `screenshots.html`.
- Publishing: the "Website" workflow (`.github/workflows/website.yml`), started by hand:
  `gh workflow run website.yml --ref master`. The repository's Pages source must be "GitHub Actions" (Settings > Pages),
  and Pages must be available to it: on GitHub's free plan that means a public repository.
