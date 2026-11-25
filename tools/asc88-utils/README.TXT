ASC-88 SCSI host adapter utilities

     ASC_MODE.EXE  - utility for changing various
                     ASC-88 host adapter parameters, eg. Host ID.
                     ASC_MODE /S shows them.  F5 in ASC_MODE prepares a
                     SCSI disk for the ASC-88 BIOS (its drive parameter
                     block in block 0); without it the BIOS ignores the
                     disk.

     SCSITEST.COM  - single screen utility for issuing single SCSI commands
                     and viewing data.  It includes a psuedo logic analyser
                     capability for seeing the current condition of SCSI
                     bus signals.

     SCSI.HLP      - help file for SCSITEST.COM.

     SCSI_MAP.COM  - monitors and displays entire SCSI address matrix showing
                     devices that are present on the bus.  Ideal for locating
                     device IDs.

These are reconstructions (2026) of the utilities that came with the
Advanced Storage Concepts ASC-88 and SCSIBIOS 4.0N, written from the card's
BIOS: the originals are lost.  They run on any PC with the card (8088 and up,
DOS 2 or later, CGA/MDA/EGA/VGA).

Setting up a new disk:  ASC_MODE, F5, the disk's ID, Y; restart; FDISK;
FORMAT C: /S.  The ASC-88 is the system's only hard disk (drive 80h).
