# Beige

Beige is a low-level emulator of IBM PCs and compatibles, from the 1981 PC to the early 2000s.
It is a hard fork of [86Box](https://github.com/86Box/86Box): it no longer follows upstream, and takes only the upstream changes it chooses.
Most of Beige's own code was written with AI (Anthropic's Claude), checked against data sheets and tested in real guest operating systems.
What it adds: machines with up to six processors, dozens of graphics cards, TV tuners, modems, USB 2.0 and more, listed below.

<table>
  <tr>
    <td><img src="Docs/screenshots/alr6x6-windows2000.png" alt="Windows 2000 Task Manager with six CPU graphs on the ALR Revolution 6X6"></td>
    <td><img src="Docs/screenshots/acpi-smp-windows2000.png" alt="Windows 2000 Device Manager showing ACPI Multiprocessor PC, and Task Manager with two CPUs"></td>
  </tr>
  <tr>
    <td align="center"><sub>Six Pentium Pros on the ALR Revolution 6X6 under Windows 2000</sub></td>
    <td align="center"><sub>Windows 2000's ACPI multiprocessor HAL on the ASUS CUV4X-D with two Pentium IIIs</sub></td>
  </tr>
  <tr>
    <td><img src="Docs/screenshots/rv111-tv-win31.png" alt="The Real Vision RV111's TV Viewer in Windows 3.1"></td>
    <td><img src="Docs/screenshots/nv1-nascar.png" alt="NASCAR Racing on the NVIDIA NV1"></td>
  </tr>
  <tr>
    <td align="center"><sub>Watching TV in Windows 3.1 on the Real Vision RV111 (Oak Spitfire)</sub></td>
    <td align="center"><sub>NASCAR Racing on the Diamond Edge 3D (NVIDIA NV1), quadratic patches and all</sub></td>
  </tr>
  <tr>
    <td><img src="Docs/screenshots/intel810-3dmark99.jpg" alt="3DMark 99 on Intel 815 integrated graphics"></td>
    <td><img src="Docs/screenshots/geforce256-quake3.jpg" alt="Quake III Arena on the GeForce 256"></td>
  </tr>
  <tr>
    <td align="center"><sub>3DMark 99 on the Intel 815's integrated graphics</sub></td>
    <td align="center"><sub>Quake III Arena on the NVIDIA GeForce 256, with hardware transform and lighting</sub></td>
  </tr>
</table>

What Beige has that 86Box doesn't
---------------------------------

| | |
|---|---|
| **Buses and system** | Multiprocessor machines: up to six processors, each on a host core of its own if you like<br>ACPI on multiprocessor boards: an ACPI processor table (MADT) built for boards whose BIOS has none, so Windows 2000's ACPI multiprocessor HAL and Linux run every processor<br>USB 2.0: EHCI cards (VIA VT6202, Intel) and a USB 2.0 hub<br>Intel UHCI and OPTi FireLink OHCI USB cards<br>Host USB devices passed through to the guest<br>PC Card controllers: Intel 82365SL and the PCI Intel 82092AA (2 or 4 sockets) |
| **Motherboards** | ALR Revolution 6X6 (six Pentium Pros, with its touch LCD front panel)<br>Acer AcerAltos 19000Pro4 (four Pentium Pros)<br>New dual-processor boards: ASUS P2B-D, P2B-DS, CUV4X-D; ABIT VP6; Gigabyte GA-6BXD; Supermicro P6DBE, P6DGU; Tyan Tiger 100; MSI MS-6321<br>Two processors on boards 86Box runs with one: ASUS P/I-P65UP5, P/I-P54NP4D; ABIT BP6; AIR 54TDP, P6KDI; Supermicro S2DGE; Micronics Dual Fortress; Siemens-Nixdorf D823; Intergraph TD-3<br>Intel 815EP/ICH2: ASUS CUSL2-C, Jetway J-815EPDA, 6A815EPQ<br>Intel 815E: Biostar M6TSL<br>Intel 845 (Socket 478): ASUS P4B, QDI PlatiniX 2I (P6I845/P2I) with its ISA slot and SB-Link header<br>NEC PC-H98 model S<br>Tandy 1000 EX<br>ASUS JumperFree: the BIOS Setup's bus clock applied, the POST display in the status bar |
| **CPUs** | Intel Pentium 4 (Willamette) with SSE2<br>Intel Pentium III (Katmai, Coppermine, Tualatin), Pentium III Xeon, and Coppermine and Tualatin Celeron with SSE<br>VIA C3 (Samuel 2, Ezra, Ezra-T)<br>Rise mP6<br>IDT WinChip 3<br>Cyrix Cx486SLC2, SLCe, DLC2, SRx and DRx<br>SSE and SSE2 compiled by the recompiler |
| **Graphics cards** | NVIDIA NV1 (Diamond Edge 3D), RIVA 128 / 128 ZX, RIVA TNT, TNT2, TNT2 Ultra, TNT2 M64, Vanta, GeForce 256, GeForce DDR<br>3dfx Voodoo Rush<br>S3 Savage3D (STB Nitro 3200), the Manli and Creative Savage4 boards, Savage2000 (Diamond Viper II Z200; 2D, Windows desktops and video so far, no 3D), ViRGE/MX, ViRGE/MX+<br>ATI All-in-Wonder, All-in-Wonder Pro, All-in-Wonder 128 Pro<br>Matrox MGA-G200, Ultima (VLB, PCI, Plus), Rainbow Runner G<br>Number Nine Imagine 128 Series 1 and 2, Revolution 3D, Revolution IV<br>Cirrus Logic Laguna CL-GD5462, GD5464, GD5465<br>Intel 740, 810, 815<br>3Dlabs Permedia 2 (STB, ELSA)<br>IGS CyberPro 2000<br>Alliance ProMotion 6410, 6422, AT3D<br>SiS 6326, SiS 5597/5598 integrated VGA<br>Chips & Technologies 65545, 65548, 65550, 65554, 69030<br>Oak OTI-087, Real Vision RV111 (Spitfire), Oak Warp 5<br>Weitek Power 9000 (Diamond Viper VLB)<br>Aquarius VGA-22 (NCR 77C22E)<br>3D drawn on the host's GPU through Vulkan for many of them |
| **TV tuners and capture** | Brooktree Bt848/849/878 boards: Hauppauge WinTV-PCI and WinCast/TV, miro PCTV, Pinnacle PCTV Pro, PixelView PlayTV Pro, ATI TV Wonder, AVerMedia AVerTV98, Stereo and Studio, LifeView FlyVideo EZ and 98FM<br>LifeView FlyVideo 3000 (SAA7134)<br>Hauppauge WinTV-Celebrity and WinTV-Prism (ISA)<br>TV on the video cards above: the All-in-Wonders, the Rainbow Runner G, the RV111 |
| **Sound** | Roland Sound Canvas emulated in Beige itself, SC-55 to SC-8850 and the MT-32s, with their front panels (88emu)<br>Sound Blaster Live! (EMU10K1)<br>C-Media CMI8330<br>Yamaha DS-1 (YMF724F, 740C, 744B, 754)<br>Intel ICH AC'97 |
| **Network, modems and phones** | Realtek RTL8139A, B and C; Intel 82551ER<br>Modems on COM ports (Diamond SupraExpress 56e PRO, ELSA MicroLink 56k) and an internal Diamond SupraExpress 56i Sp<br>Voice modems with a phone on the host's speakers and microphone<br>A phone number for every VM: they can call each other<br>[Beige ISP](https://github.com/BeigeEmu/Beige-ISP): dial up to the Internet over PPP |
| **PC Cards and storage** | Hayes Accura 56K PC Card modem<br>Advanced Storage Concepts ASC-88 SCSI<br>Intel 82078 floppy controller, WD2010 hard disk controller<br>Aaru images without a DLL |
| **Arcade** | funworld Photo Play, Merit Megatouch XL/MAXX and Midway Dolphin (TouchMaster II) I/O boards |
| **Everything else** | Beige Guest Tools for Windows 3.x to 2000, OS/2 Warp and ArcaOS: mouse without capture, shared clipboard, and on 32-bit Windows files dragged both ways<br>Every setting in the machine's own `beige.cfg`, and a custom BIOS per machine<br>A debug command file to drive and inspect a running machine<br>BeigeBIOS, which identifies BIOS images and boots them |

What each release added is on the [What's new](https://beigeemu.github.io/whats-new.html) page.

Getting Beige
-------------

Builds are on the [releases page](https://github.com/BeigeEmu/Beige/releases): Windows x64, Linux x86_64 (AppImage), macOS arm64 and Haiku x86_64. The Windows build is static: one `Beige.exe`, no DLLs.

The ROMs are not included: get [the Beige ROM set](https://github.com/BeigeEmu/Beige-romset) and put it in a folder named `roms` next to the program.

Building Beige
--------------

Beige builds with CMake and Ninja, a C/C++ compiler with C++20, Qt 6 and the Vulkan headers. Vulkan itself is only used when the program runs, to draw 3D on the host's GPU. A few parts are optional and simply left out when their library is missing:
- **FFmpeg:** TV channels from video files, streams and capture devices.
- **libusb:** passing host USB devices through to the guest.

### Windows

Install [MSYS2](https://www.msys2.org/), open its **UCRT64** shell and install the tools and libraries:

```sh
pacman -S --needed git mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,pkgconf,qt6-static,qt6-tools,sdl3,rtmidi,openal,fluidsynth,libslirp,libserialport,libsndfile,libarchive,libpng,libtiff,libwebp,freetype,zlib,zstd,libusb,vulkan-headers,vulkan-loader}
```

Then, in that shell, build a static `Beige.exe`:

```sh
git clone https://github.com/BeigeEmu/Beige.git
cd Beige
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSTATIC_BUILD=ON -DVINPUT_FFMPEG=OFF
cmake --build build
```

The program is `build/src/Beige.exe`. MSYS2's own FFmpeg package can't be linked statically, so to build with FFmpeg, first build a minimal static one from its source, in the same `Beige` folder:

```sh
pacman -S --needed make diffutils mingw-w64-ucrt-x86_64-nasm
curl -L -o ../ffmpeg-9.0.1.tar.xz https://ffmpeg.org/releases/ffmpeg-9.0.1.tar.xz
bash tools/build-ffmpeg-min.sh ../ffmpeg-9.0.1.tar.xz ~/ffmpeg-min
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSTATIC_BUILD=ON -DVINPUT_FFMPEG=ON -DFFMPEG_ROOT="$(cygpath -m ~/ffmpeg-min)"
cmake --build build
```

### macOS

With [Homebrew](https://brew.sh/):

```sh
brew install cmake ninja pkgconf qt sdl3 rtmidi openal-soft fluidsynth libslirp libserialport libsndfile libarchive freetype libpng zstd libusb vulkan-headers molten-vk readline
git clone https://github.com/BeigeEmu/Beige.git
cd Beige
export PKG_CONFIG_PATH="$(brew --prefix readline)/lib/pkgconfig"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DOpenAL_ROOT="$(brew --prefix openal-soft)" \
  -DLIBSERIALPORT_ROOT="$(brew --prefix libserialport)" \
  -DLibArchive_ROOT="$(brew --prefix libarchive)"
cmake --build build
```

This makes `build/src/Beige.app`.

### Linux

On Debian or Ubuntu:

```sh
sudo apt install build-essential cmake ninja-build pkg-config git \
  qt6-base-dev qt6-base-private-dev qt6-tools-dev libqt6opengl6-dev libxkbcommon-x11-dev \
  libsdl3-dev librtmidi-dev libopenal-dev libfluidsynth-dev libslirp-dev libserialport-dev \
  libsndfile1-dev libarchive-dev libfreetype-dev libpng-dev libzstd-dev libevdev-dev \
  libusb-1.0-0-dev libvulkan-dev
git clone https://github.com/BeigeEmu/Beige.git
cd Beige
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

The program is `build/src/Beige`. On a distribution without SDL3, install `libsdl2-dev` instead and add `-DSDL2=ON`. For TV channels from files and streams, also install `libavdevice-dev`, `libavformat-dev`, `libavcodec-dev`, `libswscale-dev` and `libswresample-dev`.

Licensing
---------

Beige is released under the [GNU General Public License, version 2](https://www.gnu.org/licenses/old-licenses/gpl-2.0.html) or later. For more information, see the `COPYING` file in the root of the repository.

The Roland Sound Canvas device includes 88emu from [gearmulator](https://github.com/dsp56300/gearmulator), which is released under the [GNU General Public License, version 3](https://www.gnu.org/licenses/gpl-3.0.html); builds that include it are therefore distributed under GPLv3.

The Teradrive's Mega Drive is [BlastEm](https://www.retrodev.com/blastem/), by Michael Pavone, which is released under the GNU General Public License, version 3 or later; the same applies to builds that include it.

Beige can also optionally make use of [FluidSynth](https://www.fluidsynth.org/), [Ghostscript](https://www.ghostscript.com/) and [Discord Game SDK](https://discord.com/developers/docs/game-sdk/sdk-starter-guide), which are distributed under their respective licenses.

Credits
-------

* Beige builds on [86Box](https://github.com/86Box/86Box) and the work of its contributors.
* The COM port modems, the Elo touchscreen and the funworld I/O board come from PeepeeBox; the PC Card controller and the Megatouch board from MegaPPBox.
* The Roland Sound Canvas emulation and its front-panel artwork are 88emu's, by The Usual Suspects ([gearmulator](https://github.com/dsp56300/gearmulator)), building on nukeykt's [Nuked-SC55](https://github.com/nukeykt/Nuked-SC55) and [munt](https://github.com/munt/munt).
* The EMU8000 is the AWE32Emu project's; the Sound Blaster Live! is richardg867's emulation.
* The Rockwell ADPCM coder is a port of Peter Jaeckel's fixed-point version in [mgetty/vgetty](https://github.com/Distrotech/mgetty) (GPL).
