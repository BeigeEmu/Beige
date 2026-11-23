Beige
=====

A low-level emulator of IBM PCs and compatibles, from the 1981 PC to the early 2000s.

<table>
  <tr>
    <td><img src="Docs/screenshots/geforce256-quake3.jpg" alt="Quake III Arena on the emulated GeForce 256"></td>
    <td><img src="Docs/screenshots/geforce256-3dmark2000.jpg" alt="3DMark 2000 on the emulated GeForce 256"></td>
  </tr>
  <tr>
    <td align="center"><sub>Quake III Arena on the NVIDIA GeForce 256</sub></td>
    <td align="center"><sub>3DMark 2000 on the GeForce 256, with hardware transform and lighting</sub></td>
  </tr>
  <tr>
    <td><img src="Docs/screenshots/verite-v2200-turok.jpg" alt="Turok on the Rendition Verite V2200"></td>
    <td><img src="Docs/screenshots/intel810-3dmark99.jpg" alt="3DMark 99 on Intel 815 integrated graphics"></td>
  </tr>
  <tr>
    <td align="center"><sub>Turok on the Rendition Verite V2200</sub></td>
    <td align="center"><sub>3DMark 99 on the Intel 815's integrated graphics</sub></td>
  </tr>
</table>

Windows x64 builds are on the [releases page](https://github.com/BeigeEmu/Beige/releases). They are static: one `Beige.exe`, no DLLs. The ROMs are not included: use [Xeon3D/roms](https://github.com/Xeon3D/roms), which also has the NVIDIA BIOSes (`roms/video/nvidia/nv3` and `nv4`).

What follows is what Beige adds. **[NEXT-ADDITIONS.md](Docs/Markdown/NEXT-ADDITIONS.md)** lists each addition with its status (working, partly working, experimental) and its known bugs.

Graphics cards
--------------

### NVIDIA
* **RIVA 128 and RIVA 128 ZX** (NV3), PCI and AGP: 2D acceleration, DirectDraw and Direct3D with NVIDIA's own drivers; the video overlay; NVIDIA's extended modes up to 1600x1200.
* **RIVA TNT, TNT2, TNT2 Ultra, TNT2 M64 and Vanta** (NV4/NV5), PCI and AGP, with 21 boards' own BIOSes (ELSA, Diamond, Creative, STB, ASUS, Leadtek, Inno3D, Gainward, Sparkle):
  * 2D acceleration up to 1600x1200 in 32-bit colour;
  * Direct3D (DirectX 5 and 6, multitexturing) and the OpenGL ICD: 3DMark 99 and 2000, Unreal Tournament and Quake III Arena run;
  * the 3D is drawn on worker threads, or on the host's GPU through Vulkan, with the same pixels either way.
* **GeForce 256 and GeForce DDR** (NV10), AGP, with the Leadtek, ABIT and ELSA boards' BIOSes: NVIDIA's Windows 98 driver runs the desktop up to 2048x1536 in 32-bit colour, the video overlay, and Direct3D with hardware transform and lighting and the register combiners (DxDiag's Direct3D 7, 8 and 9 tests pass; 3DMark 99 runs). Its 3D runs on render threads or on the host's GPU through Vulkan.

### Rendition
* **Verite V1000** (PCI): Windows 98's own driver, with DirectDraw and Direct3D (Turok, VQuake, Tomb Raider).
* **Verite V2100** (Diamond Stealth II S220) and **V2200** (QDI Vision-1, PCI or AGP): Direct3D and the driver's OpenGL (Turok, Tomb Raider II, Forsaken, Incoming, GLQuake), and an optional VPX 3225D video decoder on the V2200, as on the Hercules Thriller 3D.

### Others
* **IGS CyberPro 2000** (PCI): VBE modes up to 1280x1024, the 2D engine and hardware cursor with IGS's drivers for Windows 3.1, 95, NT 3.51 and NT 4.0, and Linux's `cyber2000fb`.

  <img src="Docs/screenshots/cyberpro-wfw311.png" alt="Windows for Workgroups 3.11 with IGS's accelerated driver" width="480">

* **S3 Savage3D** (STB Nitro 3200) and **Savage4** (Manli), AGP: 2D, command DMA and the 3D engine.
* **S3 ViRGE/MX** (STB Symmetry 3D, generic AGP) and **ViRGE/MX+**.
* **3Dlabs Permedia 2** (STB GLyder MAX-2+, ELSA WINNER 2000/Office, GLoria Synergy).
* **3dfx Voodoo Rush** (SST-96 on the Alliance AT25).
* **Alliance ProMotion 6410, 6422 and AT3D**, with the AT3D's 3D engine.
* **Matrox MGA-G200** (AGP) and the **Matrox Ultima** VLB, PCI and Ultima Plus.
* **Intel 810/815** integrated graphics, with 2D, DirectDraw and the 3D engine.
* **ATI Rage XL** (PCI) and **Rage LT Pro** (AGP).
* **SiS 6326** (PCI, AGP) and the **SiS 5597/5598** integrated VGA.
* **Chips & Technologies 65545, 65548, 65550, 65554** (STB Monocle) and **69030**.
* **Weitek Power 9000** (Diamond Viper VLB) and **Oak OTI-087**.
* The **SpeedStar 24X** BIOS for the WD90C31A.

Processors
----------
* **Pentium 4** (Willamette, Socket 478) with SSE2; **Pentium III** (Katmai, Coppermine) and Coppermine **Celeron** with SSE; **VIA C3** (Samuel 2, Ezra, Ezra-T); the **Weitek WTL 3167** coprocessor for 386DX machines.
* The recompiler compiles all of SSE and SSE2 on x86-64 hosts.
* **Multiprocessor machines:** two processors on the dual-socket boards (ASUS P/I-P65UP5 and P/I-P54NP4D, AIR 54TDP and P6KDI, Micronics Dual Fortress, Supermicro S2DGE, Siemens-Nixdorf D823, Intergraph TD-3), four on the **Acer AcerAltos 19000Pro4** and six on the **ALR Revolution 6X6**, with its touch LCD front panel running ALR's own firmware. Linux runs on every processor of all of them; Windows NT 4.0 and 2000 and BeOS on several.
* Each emulated processor can run on a **host core of its own**.

<table>
  <tr>
    <td><img src="Docs/screenshots/smp-windows2000.png" alt="Windows 2000 Task Manager with two processors busy" width="560"></td>
    <td><img src="Docs/screenshots/alr6x6-front-panel.png" alt="The ALR 6X6 front panel showing six processors" width="200"></td>
  </tr>
  <tr>
    <td align="center"><sub>Windows 2000 keeping two Pentium Pros busy on the ASUS P/I-P65UP5</sub></td>
    <td align="center"><sub>The ALR 6X6's front panel with its six processors</sub></td>
  </tr>
</table>

Machines and chipsets
---------------------
* **Intel 815EP / ICH2** (ASUS CUSL2-C, Jetway J-815EPDA, 6A815EPQ), **Intel 815E** (Biostar M6TSL) and **Intel 845** (ASUS P4B).
* **SiS 5597/5598** (ASUS SP97-XV) and the **Tandy 1000 EX**.
* **ASUS JumperFree**: the bus clock chosen in the BIOS Setup is applied, and the boards' POST display shows in the status bar.
* **ACPI** power button, sleep states (S1, S3) and processor C2/C3 states and throttling.
* Fixes across chipsets, processors, sound, video, I/O and network chips, checked against their data sheets.

Sound
-----
* **Roland Sound Canvas** MIDI output: the boards of [88emu](https://github.com/dsp56300/gearmulator) (SC-55 to SC-8850, the MT-32s, CM-32L/CM-32P/CM-64), running their own firmware, with each synthesizer's front panel in a window of its own. Its Configure window lists the ROM images each board needs and which are found.

  <img src="Docs/screenshots/sound-canvas-sc8850.png" alt="The SC-8850's front panel in its own window" width="720">
* **Sound Blaster AWE32/AWE64:** the EMU8000 from the AWE32Emu project, corrected against recordings of a real card (filter, envelopes, interpolation, reverb, chorus, equaliser, output level).
* Audio input on every card whose real hardware could record.
* **C-Media CMI8330** (ISA PnP), **Yamaha DS-1** YMF724F/740C/744B/754 (PCI) and the **Intel ICH AC'97** controller.

Network, dial-up and telephone lines
------------------------------------
* **AMD PCnet** family per the data sheets, with the PCnet-PCI, PCnet-FAST, FAST+, FAST III, PCnet-SCSI and PCnet-ISA II added; **VIA Rhine** PCI Ethernet (VT86C100A, VT6102, VT6105, VT6105M).
* **Modems on COM ports** (Diamond SupraExpress 56e PRO, ELSA MicroLink 56k, Standard Hayes 56k) and an **internal modem** (Diamond SupraExpress 56i Sp). A status bar icon changes the line while the machine runs: not connected, a TCP host, or Beige ISP's telephone network.
* **[Beige ISP](https://github.com/BeigeEmu/Beige-ISP)**, a virtual ISP that runs as a program of its own: dial any number for PPP and NAT to the host's Internet, with real authentication, encryption and compression, port forwarding, and a status page in the browser.
* **Telephone numbers:** every VM's modem gets a number, and VMs can call each other (ringing, caller ID, BUSY and NO ANSWER).
* **Voice calls:** Rockwell's voice commands (Windows 9x's Unimodem/V, vgetty) and V.253, with playback, recording, DTMF and full duplex. Every modem has a phone beside it (the host's microphone and speakers), and Beige ISP's page has one too.

PC Cards, USB and capture
-------------------------
* **PC Card controllers:** Cirrus CL-PD6722, Intel 82365SL and the PCI Intel 82092AA, with cards inserted and removed from the status bar while the machine runs: 3Com 3C589D, TRENDnet TE100-PC16, 3Com 3C562D LAN + modem, Hayes Accura 56K, Adaptec APA-1460 SlimSCSI.
* **USB:** UHCI, OHCI and EHCI controllers, the chipsets' on-board USB (with legacy keyboard support), USB 1.1 and 2.0 hubs, a USB keyboard and mouse, and host device passthrough (libusb, or UsbDk on Windows) including isochronous transfers. USB ports are assigned in Settings > Ports > USB.
* **Video capture:** Brooktree Bt848/848A/849A and Conexant Fusion 878A, fed by the video input.

<table>
  <tr>
    <td><img src="Docs/screenshots/settings-modems.png" alt="Settings: Modems"></td>
    <td><img src="Docs/screenshots/settings-usb.png" alt="Settings: Ports, USB"></td>
    <td><img src="Docs/screenshots/settings-pc-cards.png" alt="Settings: Other peripherals, PCMCIA"></td>
  </tr>
  <tr>
    <td align="center"><sub>Modems on COM ports and the internal modem</sub></td>
    <td align="center"><sub>USB ports, with a USB 2.0 hub on a VIA card</sub></td>
    <td align="center"><sub>Two PC Card sockets: a 3Com LAN + modem card and an Adaptec SCSI card</sub></td>
  </tr>
</table>

Guest integration
-----------------
* **Beige Guest Tools**, installed from a built-in CD or floppy (Tools > Install Beige Guest Tools), for Windows 3.x, 95, 98, NT 4.0 and 2000: mouse integration without capture, a shared clipboard, and files copied or dragged between host and guests both ways.

Input and arcade
----------------
* Elo TouchSystems SmartSet serial touchscreen.
* Arcade I/O boards: funworld Photo Play and Merit Megatouch XL/MAXX.

Other
-----
* Every setting lives in the machine's own `beige.cfg`; there is no global configuration. The VM Manager is optional and off by default.
* A new icon set, and the release (or the commit, for a development build) in the title bar.
* Haiku builds, with a Qt and a native user interface.
* Many settings take effect without a machine reset (PC Cards, COM/LPT devices, MIDI).
* A debug command file (`BEIGE_DEBUG_CMD`) and a TCP automation interface to drive a running machine from scripts: keys, mouse, screenshots, breakpoints, memory and device state.
* A sampling profiler (`BEIGE_PROFILE`).

Licensing
---------

Beige is released under the [GNU General Public License, version 2](https://www.gnu.org/licenses/old-licenses/gpl-2.0.html) or later. For more information, see the `COPYING` file in the root of the repository.

The Roland Sound Canvas device includes 88emu from [gearmulator](https://github.com/dsp56300/gearmulator), which is released under the [GNU General Public License, version 3](https://www.gnu.org/licenses/gpl-3.0.html); builds that include it are therefore distributed under GPLv3.

Beige can also optionally make use of [FluidSynth](https://www.fluidsynth.org/), [Ghostscript](https://www.ghostscript.com/) and [Discord Game SDK](https://discord.com/developers/docs/game-sdk/sdk-starter-guide), which are distributed under their respective licenses.

Credits
-------

* The COM port modems, the Elo touchscreen and the funworld I/O board come from PeepeeBox.
* The PC Card controller and the Megatouch board come from MegaPPBox.
* The Roland Sound Canvas emulation and its front-panel artwork are 88emu's, by The Usual Suspects ([gearmulator](https://github.com/dsp56300/gearmulator)), building on nukeykt's [Nuked-SC55](https://github.com/nukeykt/Nuked-SC55) and [munt](https://github.com/munt/munt).
* The Rockwell ADPCM coder is a port of Peter Jaeckel's fixed-point version in [mgetty/vgetty](https://github.com/Distrotech/mgetty) (GPL).

---

<sub>Beige is a hard fork of [86Box](https://github.com/86Box/86Box).</sub>
