/* The real floppy path (fdd.c, fdd_86f.c, fdd_img.c, fdc_common_upd765.c,
   fdc_common_ctrl.c) as compiled in pcjx_floppy_engine (tests/CMakeLists.txt),
   with its host services renamed: a test that links the engine includes this
   to see the engine's names. Inert services are in pcjx_floppy_shim.c; each
   test defines the ones it observes (clock, timers, PIC, DMA, I/O, machine). */
#ifndef TEST_FLOPPY_ENGINE_H
#define TEST_FLOPPY_ENGINE_H

#define TIMER_USEC        pcjx_floppy_TIMER_USEC
#define tsc               pcjx_floppy_tsc
#define timer_target      pcjx_floppy_timer_target
#define timer_enable      pcjx_floppy_timer_enable
#define timer_disable     pcjx_floppy_timer_disable
#define timer_add         pcjx_floppy_timer_add
#define machine_is_pcjx   pcjx_floppy_machine_is_pcjx
#define machine_getname   pcjx_floppy_machine_getname
#define picint_common     pcjx_floppy_picint_common
#define dma_set_drq       pcjx_floppy_dma_set_drq
#define dma_get_drq       pcjx_floppy_dma_get_drq
#define dma_channel_read  pcjx_floppy_dma_channel_read
#define dma_channel_write pcjx_floppy_dma_channel_write
#define dma_mode          pcjx_floppy_dma_mode
#define io_sethandler     pcjx_floppy_io_sethandler
#define io_removehandler  pcjx_floppy_io_removehandler

#include <cstdarg>
#define HAVE_STDARG_H
/* Not every header has its own extern "C". */
extern "C" {
#include <beige/beige.h>
#include <beige/timer.h>
#include <beige/device.h>
#include <beige/pic.h>
#include <beige/dma.h>
#include <beige/io.h>
#include <beige/fdd.h>
#include <beige/fdd_86f.h>
#include <beige/fdd_img.h>
#include <beige/fdc.h>
}

#endif
