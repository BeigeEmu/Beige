/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Sega/IBM Teradrive: the PC side's board devices.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves.
 */
#ifndef EMU_TERADRIVE_H
#define EMU_TERADRIVE_H

#define TERADRIVE_ROM "roms/machines/teradrive/tru-27c800.bin"

#ifdef EMU_DEVICE_H
extern const device_t teradrive_bus_switch_device;
#endif

/* The front panel's switch: 1 = PC, 0 = Mega Drive.  Throwing it resets the
   machine, as on the real one, and is kept in the machine's settings. */
extern int  teradrive_get_panel_switch(void);
extern void teradrive_set_panel_switch(int pc);

/* The VIDEO/RGB switch on the back: 1 = RGB.  It resets nothing. */
extern int  teradrive_get_back_switch(void);
extern void teradrive_set_back_switch(int rgb);

/* A TV on the VIDEO output, in a window of its own: at any time, no reset.
   Its settings_name and its name, for the menus: */
#define TERADRIVE_TV_SETTINGS "Teradrive TV"
#define TERADRIVE_TV_NAME     "TV on the VIDEO output"
extern int  teradrive_get_tv(void);
extern void teradrive_set_tv(int there);

#endif /*EMU_TERADRIVE_H*/
