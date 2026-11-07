"""Overwrite, in a disk image, the sectors where files differ from clean copies of the same size.

usage: python sector-patch.py <image> <on-disk copy> <clean copy> [<on-disk> <clean>...] [--all] [--write]

For a one-processor Windows NT 4.0 / 2000 install moved to two processors (see nt-mp-cd.py):
Setup NOPed the lock prefixes in ntdll.dll, kernel32.dll and win32k.sys (winsrv.dll too, on
some installs), so the multiprocessor kernel refuses them (STOP c0000249). Take the on-disk
copies out of the image (7-Zip reads NTFS in raw and VHD images: 7z e new.vhd
WINNT/system32/ntdll.dll), and the clean ones from the install CD or the guest's
Driver Cache\\i386\\sp4.cab, the same version and size. Each differing 512-byte sector is
looked for in the image (raw or dynamic VHD: both keep sectors whole and 512-aligned) and
must be found exactly once (with --all, at least once, and every copy is patched: a second
copy of the patched file, in dllcache say); without --write it only reports. The file sizes do not change, so
the filesystem is untouched. The guest must be shut down.
"""
import sys


def main():
    args = [a for a in sys.argv[1:] if a not in ("--write", "--all")]
    write = "--write" in sys.argv
    every = "--all" in sys.argv
    image, pairs = args[0], list(zip(args[1::2], args[2::2]))
    want = {}
    for ondisk, clean in pairs:
        with open(ondisk, "rb") as f:
            a = f.read()
        with open(clean, "rb") as f:
            b = f.read()
        if len(a) != len(b):
            raise SystemExit("%s: %d bytes, clean copy %d: not the same version" % (ondisk, len(a), len(b)))
        for off in range(0, len(a), 512):
            if a[off:off + 512] != b[off:off + 512]:
                if len(a[off:off + 512]) != 512:
                    raise SystemExit("%s: differs in its partial last sector" % ondisk)
                want.setdefault(a[off:off + 512], []).append((ondisk, off, b[off:off + 512]))
    print(len(want), "sectors to find")
    found = {}
    with open(image, "rb") as f:
        pos = 0
        while True:
            buf = f.read(64 << 20)
            if not buf:
                break
            for o in range(0, len(buf), 512):
                s = buf[o:o + 512]
                if s in want:
                    found.setdefault(s, []).append(pos + o)
            pos += len(buf)
    bad = [s for s in want if (len(found.get(s, [])) < 1 if every else len(found.get(s, [])) != 1)]
    for s in bad:
        print("%s +%#x: found %d times" % (want[s][0][0], want[s][0][1], len(found.get(s, []))))
    if bad:
        raise SystemExit("not patched")
    for s, ps in found.items():
        print("  %s +%#x at image offset %s" % (want[s][0][0], want[s][0][1], ", ".join("%#x" % p for p in ps)))
    if write:
        with open(image, "r+b") as f:
            for s, ps in found.items():
                for p in ps:
                    f.seek(p)
                    f.write(want[s][0][2])
        print("written")


if __name__ == "__main__":
    main()
