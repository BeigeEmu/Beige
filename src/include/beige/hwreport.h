/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The hardware report for the VM Manager (hwreport.c).
 *
 * Authors: Beige contributors
 *
 *          Copyright 2026 Beige contributors
 */
#ifndef BEIGE_HWREPORT_H
#define BEIGE_HWREPORT_H

#ifdef __cplusplus
extern "C" {
#endif

/* Writes hwreport.txt in the machine's folder, when the VM Manager started it. */
extern void hwreport_save(void);

#ifdef __cplusplus
}
#endif

#endif /* BEIGE_HWREPORT_H */
