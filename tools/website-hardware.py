#!/usr/bin/env python3
"""Write website/assets/hardware.js from the emulator's own device tables.

Usage: python tools/website-hardware.py release-N   (from that release's sources)
       python tools/website-hardware.py             (from src/ as it is now)

The website shows what the latest release has, so give the release's tag. Without one, run it only while preparing a
release: src/ may have machines and cards that are not out yet. It stops if a card's name can't be found.
"""
import io
import json
import re
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "src"
OUT = ROOT / "website" / "assets" / "hardware.js"

# Build options that a Windows release build has on; entries under any other #if are left out.
ENABLED = {"USE_LIBSERIALPORT", "USE_FLUIDSYNTH", "USE_SOUNDCANVAS", "USE_RTMIDI", "USE_G100"}
SKIP = {"device_none", "device_internal", "device_external"}

BUSES = [  # a device's bus, most specific first
    ("DEVICE_CBUS", "C-BUS"), ("DEVICE_AGP", "AGP"), ("DEVICE_PCI", "PCI"), ("DEVICE_VLB", "VLB"),
    ("DEVICE_MCA", "MCA"), ("DEVICE_EISA", "EISA"), ("DEVICE_AC97", "AC'97"), ("DEVICE_LPT", "LPT"),
    ("DEVICE_COM", "COM"), ("DEVICE_USB", "USB"), ("DEVICE_ISA16", "ISA 16-bit"), ("DEVICE_ISA", "ISA"),
    ("DEVICE_SIDECAR", "Sidecar"),
]


def read(path):
    return path.read_text(encoding="utf-8", errors="replace")


def strip_conditionals(text):
    """Drop the lines a release build does not compile."""
    out, stack = [], []
    for line in text.splitlines():
        s = line.strip()
        m = re.match(r"#\s*(ifdef|ifndef|if|else|elif|endif)\b\s*(.*)", s)
        if not m:
            if all(stack):
                out.append(line)
            continue
        kind, arg = m.groups()
        name = arg.split()[0] if arg else ""
        if kind == "ifdef":
            stack.append(name in ENABLED)
        elif kind == "ifndef":
            stack.append(name not in ENABLED)
        elif kind == "if":
            stack.append(any(n in arg for n in ENABLED))
        elif kind == "else":
            stack[-1] = not stack[-1]
        elif kind == "elif":
            stack[-1] = False
        elif stack:
            stack.pop()
    return "\n".join(out)


def no_comments(text):
    return re.sub(r"/\*.*?\*/|//[^\n]*", "", text, flags=re.S)


def devices():
    """Every `device_t x = { .name = "...", .flags = ... }` in the sources."""
    found = {}
    pat = re.compile(r"device_t\s+(\w+)\s*=\s*\{(.*?)\n\s*\};", re.S)
    for path in [*SRC.rglob("*.c"), *SRC.rglob("*.cpp")]:
        text = read(path)
        # Devices defined through a macro: X_DEVICE(symbol, "name", ...) or X_DEVICE(symbol, BOARD, "name", ...)
        for macro, sym, name in re.findall(r'^(\w+_DEVICE\w*)\(\s*(\w+_device),\s*(?:\w+,\s*)?"([^"]+)"', text, re.M):
            flags = "DEVICE_AC97" if macro.startswith("AC97") else "DEVICE_PCI" if macro.startswith(("DS1", "YMF7XX")) else ""
            found[sym] = (name, flags)
        if "device_t" not in text:
            continue
        for sym, body in pat.findall(text):
            name = re.search(r'\.name\s*=\s*((?:"(?:[^"\\]|\\.)*"\s*)+)', body)
            flags = re.search(r"\.flags\s*=\s*([^,]+)", body)
            if name:
                parts = re.findall(r'"((?:[^"\\]|\\.)*)"', name.group(1))
                found[sym] = ("".join(parts).replace('\\"', '"'), flags.group(1) if flags else "")
    return found


def table(path, symbol):
    m = re.search(re.escape(symbol) + r"\[\]\s*=\s*\{(.*?)\n\};", read(SRC / path), re.S)
    if not m:
        sys.exit(f"{path}: no table {symbol}[]")
    return no_comments(strip_conditionals(m.group(1)))


def cards(path, symbol, known, default_bus=""):
    rows, seen = [], set()
    for sym in re.findall(r"&(\w+)", table(path, symbol)):
        if sym in SKIP or sym in seen:
            continue
        seen.add(sym)
        if sym not in known:
            sys.exit(f"{path}: {sym} has no device_t with a name")
        name, flags = known[sym]
        bus = next((label for flag, label in BUSES if re.search(flag + r"\b", flags)), default_bus)
        rows.append([re.sub(r"^\[[^\]]+\]\s*", "", name), bus])
    return sorted(rows, key=lambda r: r[0].lower())


def ram(kb):
    if kb >= 1048576 and kb % 1048576 == 0:
        return f"{kb // 1048576} GB"
    if kb >= 1024:
        return f"{kb / 1024:g} MB"
    return f"{kb} KB"


def machines():
    text = no_comments(strip_conditionals(read(SRC / "machine/machine_table.c")))
    types = {v: k for k, v in re.findall(r'\{\s*"([^"]+)",\s*(MACHINE_TYPE_\w+)', text)}
    chips = {v: k for k, v in re.findall(r'\{\s*"([^"]+)",\s*(MACHINE_CHIPSET_\w+)', text)}
    body = text[text.index("const machine_t machines[]"):]
    rows = []
    for block in re.split(r"\n    \{\n", body)[1:]:
        name = re.search(r'\.name\s*=\s*"((?:[^"\\]|\\.)*)"', block)
        if not name:
            continue
        kind = types[re.search(r"\.type\s*=\s*(\w+)", block).group(1)]
        chip = chips.get(re.search(r"\.chipset\s*=\s*(\w+)", block).group(1), "")
        flags = " ".join(re.findall(r"\.(?:bus_)?flags\s*=\s*([^,]+),", block))
        cpus = next((n for f, n in (("MACHINE_HEX", 6), ("MACHINE_QUAD", 4), ("MACHINE_DUAL", 2))
                     if re.search(f + r"\b", flags)), 1)
        top = re.search(r"\.ram\s*=\s*\{[^}]*?\.max\s*=\s*(\d+)", block, re.S)
        year = re.match(r"\[(\d+)\]\s*(.*)", kind)
        rows.append([re.sub(r"^\[[^\]]+\]\s*", "", name.group(1)), year.group(2) if year else kind,
                     chip, ram(int(top.group(1))) if top else "", cpus])
    order = [re.sub(r"^\[\d+\]\s*", "", k) for k in types.values()]
    return rows, [k for k in order if any(r[1] == k for r in rows)]


def cpus():
    text = no_comments(strip_conditionals(read(SRC / "cpu/cpu_table.c")))
    rows = {}
    for maker, name in re.findall(r'\.manufacturer\s*=\s*"([^"]+)",\s*\.name\s*=\s*"([^"]+)"', text):
        rows.setdefault((name, maker), None)
    return [list(k) for k in rows]


def use_release(tag, folder):
    """Read the sources of a release instead of src/."""
    global SRC
    tar = subprocess.run(["git", "-C", str(ROOT), "archive", tag, "src"], check=True, stdout=subprocess.PIPE).stdout
    with tarfile.open(fileobj=io.BytesIO(tar)) as t:
        t.extractall(folder, filter="data")
    SRC = Path(folder) / "src"


def main():
    known = devices()
    boards, sockets = machines()
    data = {
        "machines": boards,
        "sockets": sockets,
        "cpus": cpus(),
        "video": cards("video/vid_table.c", "video_cards", known),
        # The boards made by a macro are all PCI (Bt848 family)
        "capture": cards("video/vid_capture.c", "} cards", known, "PCI"),
        "sound": cards("sound/sound.c", "sound_cards", known),
        "network": cards("network/network.c", "net_cards", known),
        "storage": sorted(cards("disk/hdc.c", "controllers", known) + cards("scsi/scsi.c", "scsi_cards", known),
                          key=lambda r: r[0].lower()),
    }
    OUT.parent.mkdir(parents=True, exist_ok=True)
    body = ",\n".join(f"{json.dumps(k)}: " + "[\n" + ",\n".join(json.dumps(r, ensure_ascii=False) for r in v) + "\n]"
                      for k, v in data.items())
    OUT.write_text("/* Generated by tools/website-hardware.py from src/. Do not edit. */\n"
                   f"window.BEIGE_HW = {{\n{body}\n}};\n", encoding="utf-8", newline="\n")
    for key, rows in data.items():
        print(f"{key:9} {len(rows)}")


if __name__ == "__main__":
    if len(sys.argv) > 1:
        with tempfile.TemporaryDirectory() as tmp:
            use_release(sys.argv[1], tmp)
            main()
    else:
        main()
