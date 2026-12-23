/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: the storage controllers selected on the
 *          Storage controllers Settings page, for the other pages (like
 *          the Qt Settings::currentHdc() / currentScsiCard()).
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#ifndef HAIKU_SETTINGS_STORAGE_HPP
#define HAIKU_SETTINGS_STORAGE_HPP

#include <string>

/* The hard disk controller in slot i (0 .. HDC_MAX - 1) as selected on the
   page (not yet saved), or hdc_current[i] while the page does not exist. */
int settings_current_hdc(int i);

/* The SCSI card in slot i (0 .. SCSI_CARD_MAX - 1) as selected on the page,
   or scsi_card_current[i] while the page does not exist. */
int settings_current_scsi_card(int i);

/* The same for the cards of the Sound, Network and PCMCIA pages, and for
   whether a parallel port is enabled on the Ports page. */
int  settings_current_sound_card(int i);
int  settings_current_net_card(int i);
int  settings_current_pcmcia_card(int socket);
bool settings_current_lpt_enabled(int port);

/* The owner of each IDE board and SCSI bus, and of the one MFM/RLL, SASI,
   XTA or ESDI bus, for what the settings hold now (Qt's Harddrives::
   idePlan(), scsiPlan() and hdcPlan()). They return the number of boards or
   buses. */
struct bus_owner_t;
struct ide_conflict_t;
int         drives_ide_plan(bus_owner_t *owners, ide_conflict_t *conflicts = nullptr, int *conflict_count = nullptr);
int         drives_scsi_plan(bus_owner_t *owners);
int         drives_hdc_plan(bus_owner_t *owner, int bus);
std::string drives_owner_name(int bus, const bus_owner_t *owners, int count, const ide_conflict_t *conflicts = nullptr,
                              int conflict_count = 0);
std::string drives_conflict_text(int index, const bus_owner_t *owners, int count, const ide_conflict_t *conflicts,
                                 int conflict_count);

#endif
