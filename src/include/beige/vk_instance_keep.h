/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The host GPU lanes' Vulkan instances: which one stays open.
 *
 * Authors: Marcos Alves, <xeon4d@gmail.com>
 *
 *          Copyright 2026 Marcos Alves
 */
#ifndef BEIGE_VK_INSTANCE_KEEP_H
#define BEIGE_VK_INSTANCE_KEEP_H

#ifdef _WIN32
#    include <stdatomic.h>
#endif

/* NVIDIA's Windows driver (seen with 610.47) starts a worker thread with
   the first device and can free that thread's data when the last instance
   goes, though the thread has not run yet. On a busy host it then starts
   on freed memory and the program crashes. While one instance is left the
   driver keeps the data, so a lane asks here before it destroys its
   instance: 1 for the first one, which then stays (and the Vulkan library
   with it) until the program ends; 0 for every other. Each file that
   includes this counts for itself, so at most one a lane stays. The device
   and all that belongs to it are destroyed as always. */
static inline int
vk_keep_instance(void *inst)
{
#ifdef _WIN32
    static _Atomic(void *) kept;
    void                  *none = NULL;

    return inst && atomic_compare_exchange_strong(&kept, &none, inst);
#else
    (void) inst;
    return 0;
#endif
}

#endif
