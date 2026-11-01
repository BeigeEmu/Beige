#!/usr/bin/env python3
"""Make Beige's application icons from one drawing.

The icon is a beige case with a slab-serif "B", a drive slot and a power LED;
the LED's colour tells the build kind (as the old icons' colours did):
green release, yellow beta, red alpha/dev, gray branch/git builds.

Writes (from the repository root):
  src/qt/assets/beige-icon.svg               the master drawing (green LED)
  src/qt/icons/Beige-{green,yellow,red,gray}.ico
  src/mac/icons/{release,beta,dev,branch}/Beige.icns
  src/unix/assets/<n>x<n>/net.beige.Beige.png
  src/qt/assets/addvm-logo.{svg,png}, addvm-watermark.{svg,png}, beige-wizard.png

Needs Pillow and resvg-py (pip install pillow resvg-py). Sizes up to 24 px use
a simplified drawing (no slot or rule, a bigger B) so they stay legible.
"""

import io
import os
import sys

import resvg_py
from PIL import Image

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))

LEDS = {
    'green':  ('#43C463', '#2E8A45'),
    'yellow': ('#F2C230', '#A8851A'),
    'red':    ('#E5483E', '#9C2A23'),
    'gray':   ('#A3A3A3', '#6E6E6E'),
}

# A slab-serif B, 84 x 100 units, top-left at 0,0 (drawn for Beige, no font).
B_PATH = ('M0 0H50C70 0 80 10 80 25C80 36 73 43 64 46C76 49 84 57 84 71C84 89 71 100 50 100H0V92H10V8H0Z'
          'M32 9H46C55 9 59 15 59 24C59 34 54 41 45 41H32Z'
          'M32 51H48C58 51 63 58 63 70C63 83 57 91 47 91H32Z')

DEFS = '''<defs>
    <linearGradient id="case" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#F5EDD8"/><stop offset="1" stop-color="#D6C6A0"/></linearGradient>
  </defs>'''


def icon_body(led, small=False):
    """The icon's elements in a 256 x 256 frame."""
    fill, rim = LEDS[led]
    if small:
        return f'''<rect x="12" y="12" width="232" height="232" rx="44" fill="url(#case)" stroke="#6B5C40" stroke-width="16"/>
  <path transform="translate(67 30) scale(1.45)" fill-rule="evenodd" fill="#3F3527" d="{B_PATH}"/>
  <circle cx="128" cy="210" r="18" fill="{fill}" stroke="{rim}" stroke-width="5"/>'''
    return f'''<rect x="14" y="14" width="228" height="228" rx="44" fill="url(#case)" stroke="#7D6E50" stroke-width="6"/>
  <path transform="translate(81 54) scale(1.12)" fill-rule="evenodd" fill="#4A3F2E" d="{B_PATH}"/>
  <line x1="40" y1="186" x2="216" y2="186" stroke="#B5A47F" stroke-width="3"/>
  <rect x="96" y="200" width="100" height="12" rx="5" fill="#4A3F2E"/>
  <circle cx="64" cy="206" r="12" fill="{fill}" stroke="{rim}" stroke-width="3"/>'''


def icon_svg(led, small=False):
    return f'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 256 256">
  {DEFS}
  {icon_body(led, small)}
</svg>
'''


def backdrop_svg(w, h, icon_size, icon_y):
    """The VM wizard's side images: a beige to brown fade with the icon at the top."""
    s = icon_size / 256
    x = (w - icon_size) / 2
    return f'''<svg xmlns="http://www.w3.org/2000/svg" width="{w}" height="{h}" viewBox="0 0 {w} {h}">
  <defs>
    <linearGradient id="bg" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#E9DFC6"/><stop offset="0.45" stop-color="#B9A67E"/><stop offset="1" stop-color="#4A3F2E"/></linearGradient>
    <linearGradient id="case" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#F5EDD8"/><stop offset="1" stop-color="#D6C6A0"/></linearGradient>
  </defs>
  <rect width="{w}" height="{h}" fill="url(#bg)"/>
  <g transform="translate({x:g} {icon_y}) scale({s:g})">
  {icon_body('green')}
  </g>
</svg>
'''


def render(svg, w, h=None):
    data = resvg_py.svg_to_bytes(svg_string=svg, width=w, height=h or w, skip_system_fonts=True)
    return Image.open(io.BytesIO(bytes(data))).convert('RGBA')


def icon_png(led, size):
    return render(icon_svg(led, small=size <= 24), size)


def write(path, data, mode='w'):
    path = os.path.join(ROOT, path)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, mode, **({'encoding': 'utf-8', 'newline': '\n'} if mode == 'w' else {})) as f:
        f.write(data)
    print(os.path.relpath(path, ROOT))


def save_image(path, img, **kw):
    buf = io.BytesIO()
    img.save(buf, **kw)
    write(path, buf.getvalue(), 'wb')


def main():
    write('src/qt/assets/beige-icon.svg', icon_svg('green'))

    ico_sizes = [16, 20, 24, 32, 40, 48, 64, 72, 128, 256]
    for led in LEDS:
        imgs = [icon_png(led, n) for n in ico_sizes]
        save_image(f'src/qt/icons/Beige-{led}.ico', imgs[-1], format='ICO',
                   sizes=[(n, n) for n in ico_sizes], append_images=imgs[:-1])

    for kind, led in (('release', 'green'), ('beta', 'yellow'), ('dev', 'red'), ('branch', 'gray')):
        save_image(f'src/mac/icons/{kind}/Beige.icns', icon_png(led, 1024), format='ICNS')

    for n in ico_sizes:
        save_image(f'src/unix/assets/{n}x{n}/net.beige.Beige.png', icon_png('green', n), format='PNG', optimize=True)

    logo = icon_svg('green')
    write('src/qt/assets/addvm-logo.svg', logo)
    save_image('src/qt/assets/addvm-logo.png', render(logo, 48), format='PNG', optimize=True)

    mark = backdrop_svg(256, 512, 160, 40)
    write('src/qt/assets/addvm-watermark.svg', mark)
    save_image('src/qt/assets/addvm-watermark.png', render(mark, 160, 320), format='PNG', optimize=True)
    save_image('src/qt/assets/beige-wizard.png', render(backdrop_svg(170, 400, 112, 32), 170, 400),
               format='PNG', optimize=True)
    return 0


if __name__ == '__main__':
    sys.exit(main())
