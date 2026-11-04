"""Build a CD that turns a one-processor Windows NT 4.0 / 2000 install into a two-processor one.

usage: python nt-mp-cd.py <nt4|w2k> <dir with halmps.dll and ntkrnlmp.exe> <out.iso>

The CD holds the MPS multiprocessor HAL and kernel (take them from the CD the guest was
installed from, the same version: NT4 RTM I386\\HALMPS.DLL / NTKRNLMP.EXE, or W2K SP4
I386\\HALMPS.DL_ / NTKRNLMP.EX_ expanded) and MP.BAT, which copies both into
C:\\WINNT\\system32 and installs a boot.ini whose first (default) entry boots them with
/KERNEL=ntkrnlmp.exe /HAL=halmps.dll; the original entries stay below it. Run D:\\MP.BAT in
the guest (any CD letter works; it logs to C:\\mplog.txt).

That alone stops at boot with STOP c0000249 (UP/MP Image Mismatch): Setup patched the lock
prefixes out of ntdll.dll, kernel32.dll and win32k.sys for one processor. Those are in use
while the guest runs, so they are fixed in the disk image instead, guest shut down:
sector-patch.py. Needs pycdlib.
"""
import os
import sys

import pycdlib

ARC = r"multi(0)disk(0)rdisk(0)partition(1)\WINNT"
ENTRIES = {
    "w2k": [f'{ARC}="Windows 2000 MP" /fastdetect /KERNEL=ntkrnlmp.exe /HAL=halmps.dll /sos',
            f'{ARC}="Microsoft Windows 2000 Professional" /fastdetect'],
    "nt4": [f'{ARC}="Windows NT MP" /KERNEL=ntkrnlmp.exe /HAL=halmps.dll /sos',
            f'{ARC}="Windows NT Workstation Version 4.00"',
            f'{ARC}="Windows NT Workstation Version 4.00 [VGA mode]" /basevideo /sos'],
}
# NT4's original cmd has no copy /y: boot.ini is deleted before it is copied.
BAT = [
    "@echo off", "set S=",
    r"for %%d in (d e f g h i j k l m n o p q r s t u v w x y z) do if exist %%d:\halmps.dll set S=%%d:",
    r"echo CD=%S% > c:\mplog.txt",
    r"copy %S%\halmps.dll C:\WINNT\system32\halmps.dll >> c:\mplog.txt 2>&1",
    r"copy %S%\ntkrnlmp.exe C:\WINNT\system32\ntkrnlmp.exe >> c:\mplog.txt 2>&1",
    r"attrib -s -h -r c:\boot.ini", r"del c:\boot.ini",
    r"copy %S%\boot.ini c:\boot.ini >> c:\mplog.txt 2>&1",
    r"attrib +s +h +r c:\boot.ini", r"echo MPDONE >> c:\mplog.txt", "",
]


def main():
    os_name, src, out = sys.argv[1], sys.argv[2], sys.argv[3]
    boot_ini = "\r\n".join(["[boot loader]", "timeout=5", f"default={ARC}", "[operating systems]"]
                           + ENTRIES[os_name] + [""]).encode("ascii")
    files = {"MP.BAT": "\r\n".join(BAT).encode("ascii"), "BOOT.INI": boot_ini}
    for name in ("halmps.dll", "ntkrnlmp.exe"):
        with open(os.path.join(src, name), "rb") as f:
            files[name.upper()] = f.read()
    iso = pycdlib.PyCdlib()
    iso.new(interchange_level=1, vol_ident="MPHAL")
    for name, data in files.items():
        tmp = out + "." + name
        with open(tmp, "wb") as f:
            f.write(data)
        iso.add_file(tmp, "/" + name + ";1")
    iso.write(out)
    iso.close()
    for name in files:
        os.remove(out + "." + name)
    print("wrote", out)


if __name__ == "__main__":
    main()
