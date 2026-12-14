# Beige

Beige is a low-level emulator of IBM PCs and compatibles, from the 1981 PC to the early 2000s.
It is a hard fork of [86Box](https://github.com/86Box/86Box): it no longer follows upstream, and takes only the upstream changes it chooses.
Most of Beige's own code was written with AI (Anthropic's Claude), checked against data sheets and tested in real guest operating systems.
What it adds: multiprocessor machines, ACPI, more graphics cards, TV tuners, modems, USB, PC Cards and more, listed below.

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
    <td><img src="Docs/screenshots/verite-v2200-turok.jpg" alt="Turok on the Rendition Verite V2200"></td>
    <td><img src="Docs/screenshots/geforce256-quake3.jpg" alt="Quake III Arena on the GeForce 256"></td>
  </tr>
  <tr>
    <td align="center"><sub>Turok on the Rendition Verite V2200</sub></td>
    <td align="center"><sub>Quake III Arena on the NVIDIA GeForce 256, with hardware transform and lighting</sub></td>
  </tr>
</table>

What Beige has that 86Box doesn't
---------------------------------

| | |
|---|---|
| **Buses and system** | ACPI: power button, S1/S3 sleep, C2/C3 states and throttling, general-purpose events<br>ACPI multiprocessor tables (MADT) built for boards whose BIOS has none<br>Up to six processors, each on a host core of its own if you like<br>PC Card (PCMCIA) controllers: Cirrus CL-PD6722, Intel 82365SL, Intel 82092AA (PCI), cards swapped while the machine runs<br>USB: UHCI, OHCI and EHCI, USB 1.1 and 2.0 hubs, USB keyboard and mouse, host device passthrough |
| **Motherboards** | ALR Revolution 6X6 (six Pentium Pros, with its touch LCD front panel)<br>Acer AcerAltos 19000Pro4 (four Pentium Pros)<br>Dual-processor: ASUS P/I-P65UP5, P/I-P54NP4D, P2B-D, P2B-DS, CUV4X-D; ABIT BP6, VP6; AIR 54TDP, P6KDI; Gigabyte GA-6BXD; Supermicro P6DBE, P6DGU, S2DGE; Tyan Tiger 100; MSI MS-6321; Micronics Dual Fortress; Siemens-Nixdorf D823; Intergraph TD-3<br>Intel 815EP/ICH2: ASUS CUSL2-C, Jetway J-815EPDA, 6A815EPQ<br>Intel 815E: Biostar M6TSL<br>Intel 845 (Socket 478): ASUS P4B<br>SiS 5598: ASUS SP97-XV<br>Tandy 1000 EX<br>ASUS JumperFree: the BIOS Setup's bus clock applied, the POST display in the status bar |
| **CPUs** | Intel Pentium 4 (Willamette) with SSE2<br>Intel Pentium III (Katmai, Coppermine) and Coppermine Celeron with SSE<br>VIA C3 (Samuel 2, Ezra, Ezra-T)<br>Weitek WTL 3167 coprocessor<br>SSE and SSE2 compiled by the recompiler |
| **Graphics cards** | NVIDIA NV1 (Diamond Edge 3D), RIVA 128 / 128 ZX, RIVA TNT, TNT2, TNT2 Ultra, TNT2 M64, Vanta, GeForce 256, GeForce DDR<br>Rendition Verite V1000, V2100, V2200, Creative 3D Blaster PCI<br>3dfx Voodoo Rush, Voodoo3 3500 TV<br>S3 Savage3D, Savage4 (Manli, Creative, Diamond Stealth III S540), ViRGE/MX, ViRGE/MX+<br>ATI Rage XL, Rage LT Pro, All-in-Wonder, All-in-Wonder Pro, All-in-Wonder 128 Pro<br>Matrox MGA-G200, Ultima (VLB, PCI, Plus), Rainbow Runner G<br>Number Nine Imagine 128 Series 1 and 2, Revolution 3D, Revolution IV<br>Cirrus Logic Laguna CL-GD5462, GD5464, GD5465<br>Intel 740, 810, 815<br>3Dlabs Permedia 2 (STB, ELSA)<br>IGS CyberPro 2000<br>Alliance ProMotion 6410, 6422, AT3D<br>SiS 6326, SiS 5597/5598 integrated VGA<br>Chips & Technologies 65545, 65548, 65550, 65554, 69030<br>Oak OTI-087, Real Vision RV111 (Spitfire), Oak Warp 5<br>Weitek Power 9000 (Diamond Viper VLB)<br>Aquarius VGA-22 (NCR 77C22E)<br>3D drawn on the host's GPU through Vulkan for many of them |
| **TV tuners and capture** | Brooktree Bt848/849/878 boards: Hauppauge WinTV-PCI, WinCast/TV, miro PCTV, Pinnacle PCTV Pro, PixelView PlayTV Pro, ATI TV Wonder, AVerMedia AVerTV98 / Stereo / Studio, LifeView FlyVideo EZ and 98FM<br>LifeView FlyVideo 3000 (SAA7134)<br>Hauppauge WinTV-Celebrity and WinTV-Prism (ISA)<br>miroMEDIA TV<br>Tuners, stereo/NICAM sound, FM radio, teletext and captions; channels from files, streams or the host's capture devices |
| **Sound** | Roland Sound Canvas, SC-55 to SC-8850 and the MT-32s, with their front panels (88emu)<br>Sound Blaster Live! (EMU10K1)<br>AWE32/AWE64 EMU8000 corrected against a real card (AWE32Emu)<br>C-Media CMI8330<br>Yamaha DS-1 (YMF724F, 740C, 744B, 754)<br>Intel ICH AC'97<br>Recording on every card whose real hardware could record, from the host or from the emulated TV and CD |
| **Network, modems and phones** | AMD PCnet-PCI, PCnet-FAST, FAST+, FAST III, PCnet-SCSI, PCnet-ISA II<br>VIA Rhine (VT86C100A, VT6102, VT6105, VT6105M)<br>Modems on COM ports (Diamond SupraExpress 56e PRO, ELSA MicroLink 56k, Hayes 56k) and an internal Diamond SupraExpress 56i Sp<br>Voice modems with a phone on the host's speakers and microphone<br>A phone number for every VM: they can call each other<br>[Beige ISP](https://github.com/BeigeEmu/Beige-ISP): dial up to the Internet over PPP |
| **PC Cards and storage** | 3Com 3C589D, 3C562D LAN + modem, TRENDnet TE100-PC16, Hayes Accura 56K, Adaptec APA-1460 SlimSCSI<br>Advanced Storage Concepts ASC-88 SCSI<br>Aaru images without a DLL |
| **Input and arcade** | Elo TouchSystems SmartSet touchscreen<br>funworld Photo Play and Merit Megatouch XL/MAXX I/O boards |
| **Everything else** | Beige Guest Tools for Windows 3.x to 2000: mouse without capture, shared clipboard, files dragged both ways<br>Every setting in the machine's own `beige.cfg`, a custom BIOS per machine, many settings changed without a reset<br>A TCP automation interface and a debug command file to drive a running machine from scripts<br>BeigeBIOS, which identifies BIOS images and boots them<br>Haiku builds |

Each addition, with its status and known bugs, is listed in **[NEXT-ADDITIONS.md](Docs/Markdown/NEXT-ADDITIONS.md)**.

Getting Beige
-------------

Windows x64 builds are on the [releases page](https://github.com/BeigeEmu/Beige/releases). They are static: one `Beige.exe`, no DLLs. The ROMs are not included: use [Xeon3D/roms](https://github.com/Xeon3D/roms).

Licensing
---------

Beige is released under the [GNU General Public License, version 2](https://www.gnu.org/licenses/old-licenses/gpl-2.0.html) or later. For more information, see the `COPYING` file in the root of the repository.

The Roland Sound Canvas device includes 88emu from [gearmulator](https://github.com/dsp56300/gearmulator), which is released under the [GNU General Public License, version 3](https://www.gnu.org/licenses/gpl-3.0.html); builds that include it are therefore distributed under GPLv3.

Beige can also optionally make use of [FluidSynth](https://www.fluidsynth.org/), [Ghostscript](https://www.ghostscript.com/) and [Discord Game SDK](https://discord.com/developers/docs/game-sdk/sdk-starter-guide), which are distributed under their respective licenses.

Credits
-------

* Beige builds on [86Box](https://github.com/86Box/86Box) and the work of its contributors.
* The COM port modems, the Elo touchscreen and the funworld I/O board come from PeepeeBox; the PC Card controller and the Megatouch board from MegaPPBox.
* The Roland Sound Canvas emulation and its front-panel artwork are 88emu's, by The Usual Suspects ([gearmulator](https://github.com/dsp56300/gearmulator)), building on nukeykt's [Nuked-SC55](https://github.com/nukeykt/Nuked-SC55) and [munt](https://github.com/munt/munt).
* The EMU8000 is the AWE32Emu project's; the Sound Blaster Live! is richardg867's emulation.
* The Rockwell ADPCM coder is a port of Peter Jaeckel's fixed-point version in [mgetty/vgetty](https://github.com/Distrotech/mgetty) (GPL).
