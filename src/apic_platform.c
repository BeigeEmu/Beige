/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM PC
 *          systems and compatibles.
 *
 *          This file is part of the Beige distribution.
 *
 *          Copyright 2026 skiretic.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <beige/beige.h>

#include <beige/mem.h>
#include <beige/machine.h>
#include <beige/plat_unused.h>
#include "apic_platform.h"
#include "cpu_smp.h"

#define APIC_MP_FP_SIGNATURE   0x5f504d5f
#define APIC_MP_PCMP_SIGNATURE 0x504d4350
#define APIC_MP_SCAN_1KB       1024
#define APIC_MP_BDA_EBDA_SEG   0x040e
#define APIC_MP_BDA_BASE_KB    0x0413
#define APIC_IOAPIC_PHYS_BROADCAST_4BIT 1

/* Platform owns policy and lifetime; LAPIC core owns register/timer state. */
struct apic_platform_t {
    local_apic_t *lapic;
    void         *owner;
    uint8_t       uniprocessor_apic;
    lapic_log_handler_t log;
    /* Where the BIOS's floating pointer was found, once it has been. The
       trigger POST code comes back again and again, and a warm reboot
       rebuilds the table in the same place; a signature check there
       costs four bytes where a search costs sixty-four kilobytes. */
    uint32_t mp_fps;
    /* The table as the last walk left it, fixups and all: the BIOS writes
       the trigger around every INT 13h transfer, so a loader reading its
       drivers through the BIOS sends it by the thousand a second, and a
       table that has not changed since has nothing left to fix or teach.
       Forgotten at every reset, after which POST builds the table again
       (in the same bytes, as likely as not), and at a state load. */
    uint8_t *mp_seen;
    uint32_t mp_seen_fps;
    uint32_t mp_seen_pcmp;
    uint32_t mp_seen_len;
    /* Where both are in plain memory, what they are read through, good
       while mem_mapping_gen is mp_seen_gen: then a trigger costs two
       compares and no lookups. NULL where they are not. */
    const uint8_t *mp_seen_fps_ptr;
    const uint8_t *mp_seen_pcmp_ptr;
    uint32_t       mp_seen_gen;
    /* Where the floating pointer was found gone (hidden, or overwritten
       once the OS took the memory) or pointing at no table: its bytes then,
       and the table's first four when it pointed at one, through the same
       mapping. The same again answers the same, with no lookup. */
    const uint8_t *mp_gone_fps_ptr;
    const uint8_t *mp_gone_pcmp_ptr;
    uint8_t        mp_gone_fps[16];
    uint8_t        mp_gone_pcmp[4];
    uint32_t       mp_gone_gen;
    /* Beige: the ACPI tables' MADT (apic_platform_acpi_post()). Whether
       they have been seen to and how often they were looked for since the
       last reset; and where the MADT was put, which a rebuilt set of tables
       gets again (kept over resets: shadow RAM keeps it too). */
    uint8_t  acpi_done;
    uint32_t acpi_triggers;
    uint32_t acpi_scans;
    uint32_t acpi_madt;
    uint32_t acpi_madt_room;
    uint32_t acpi_ssdt;
    uint32_t acpi_ssdt_room;
};

typedef struct apic_platform_mp_range_t {
    uint32_t base;
    uint32_t len;
} apic_platform_mp_range_t;

static void
apic_platform_log(apic_platform_t *platform, const char *fmt, ...)
{
    va_list ap;

    if ((platform == NULL) || (platform->log == NULL))
        return;

    va_start(ap, fmt);
    platform->log(platform->owner, fmt, ap);
    va_end(ap);
}

static uint8_t
apic_platform_reset_lapic_id(void *priv, uint8_t index)
{
    apic_platform_t *platform = (apic_platform_t *) priv;

    /* Beige policy: BSP ID follows UP APIC mode; AP slots keep their slot index. */
    if (index == 0)
        return ((platform != NULL) && platform->uniprocessor_apic) ? cpu_smp_apic_id(0) : 15;

    return cpu_smp_apic_id(index);
}

apic_platform_t *
apic_platform_create(void *owner)
{
    apic_platform_t *platform = calloc(1, sizeof(apic_platform_t));

    if (platform == NULL)
        return NULL;

    platform->owner = owner;
    platform->lapic = local_apic_create(owner);
    if (platform->lapic == NULL) {
        free(platform);
        return NULL;
    }

    return platform;
}

void
apic_platform_free(apic_platform_t *platform)
{
    if (platform == NULL)
        return;

    local_apic_free(platform->lapic);
    free(platform->mp_seen);
    free(platform);
}

void
apic_platform_set_log_handler(apic_platform_t *platform, lapic_log_handler_t log)
{
    platform->log = log;
    local_apic_set_log_handler(platform->lapic, log);
}

void
apic_platform_set_icr_write_handler(apic_platform_t *platform,
                                    lapic_mmio_icr_write_handler_t icr_write)
{
    local_apic_set_icr_write_handler(platform->lapic, icr_write);
}

void
apic_platform_set_lapic_policy(apic_platform_t *platform, int uniprocessor_apic)
{
    platform->uniprocessor_apic = !!uniprocessor_apic;
}

/* One local APIC for each processor: one, or two on a board running both
   its sockets (cpu_smp.c). */
uint8_t
apic_platform_requested_lapic_count(UNUSED(apic_platform_t *platform))
{
    return (cpu_smp_count > 1) ? (uint8_t) cpu_smp_count : APIC_UP_LAPIC_COUNT;
}

void
apic_platform_reset_lapics(apic_platform_t *platform)
{
    local_apic_reset(platform->lapic,
                     apic_platform_requested_lapic_count(platform),
                     apic_platform_reset_lapic_id, platform);
}

int
apic_platform_lapic_state_save(apic_platform_t *platform,
                               struct ioapic_state_t *state)
{
    return local_apic_state_save(platform->lapic, state);
}

int
apic_platform_lapic_state_load(apic_platform_t *platform,
                               const struct ioapic_state_t *state)
{
    /* Load through current machine policy so saved LAPIC IDs/counts stay bounded. */
    return local_apic_state_load(platform->lapic, state,
                                 apic_platform_requested_lapic_count(platform),
                                 apic_platform_reset_lapic_id, platform);
}

void
apic_platform_enable_lapic_mappings(apic_platform_t *platform)
{
    local_apic_enable_mappings(platform->lapic);
}

void
apic_platform_update_lapic_mapping(apic_platform_t *platform)
{
    local_apic_update_mapping(platform->lapic);
}

void
apic_platform_stop_lapic_timers(apic_platform_t *platform)
{
    local_apic_stop_timers(platform->lapic);
}

void
apic_platform_disable_lapic_mappings(apic_platform_t *platform)
{
    local_apic_disable_mappings(platform->lapic);
}

void
apic_platform_set_external_ioapic(apic_platform_t *platform,
                                  void *external_ioapic,
                                  lapic_external_eoi_handler_t external_eoi)
{
    local_apic_set_external_ioapic(platform->lapic, external_ioapic,
                                   external_eoi);
}

/* Beige: a STARTUP starts the processor behind the target local APIC
   (cpu_smp.c); with one processor there is none to start. */
static int
apic_platform_startup(UNUSED(void *priv), uint8_t target_index, uint8_t vector)
{
    return cpu_smp_startup(target_index, vector);
}

void
apic_platform_lapic_icr_write(apic_platform_t *platform, uint32_t val)
{
    local_apic_icr_write(platform->lapic, val, 0,
                         (cpu_smp_count > 1) ? apic_platform_startup : NULL, NULL);
}

uint8_t
apic_platform_lapic_count(apic_platform_t *platform)
{
    return local_apic_count(platform->lapic);
}

int
apic_platform_lapic_id_at(apic_platform_t *platform, uint8_t index, uint8_t *id)
{
    return local_apic_id_at(platform->lapic, index, id);
}

int
apic_platform_bsp_lapic_id(apic_platform_t *platform, uint8_t *id)
{
    return local_apic_bsp_id(platform->lapic, id);
}

int
apic_platform_current_external_pending(apic_platform_t *platform,
                                       local_apic_pic_pending_handler_t pic_pending,
                                       void *pic_priv)
{
    return local_apic_current_external_pending(platform->lapic, pic_pending,
                                               pic_priv);
}

int
apic_platform_current_external_vector(apic_platform_t *platform,
                                      local_apic_pic_pending_handler_t pic_pending,
                                      local_apic_pic_interrupt_handler_t pic_interrupt,
                                      void *pic_priv)
{
    return local_apic_current_external_vector(platform->lapic, pic_pending,
                                             pic_interrupt, pic_priv);
}

int
apic_platform_current_base_enabled(apic_platform_t *platform)
{
    return local_apic_current_base_enabled(platform->lapic);
}

int
apic_platform_current_software_enabled(apic_platform_t *platform)
{
    return local_apic_current_software_enabled(platform->lapic);
}

int
apic_platform_lint_deliver_all(apic_platform_t *platform, uint32_t lint_reg)
{
    return local_apic_lint_deliver_all(platform->lapic, lint_reg);
}

int
apic_platform_current_lint_deliver(apic_platform_t *platform, uint32_t lint_reg)
{
    return local_apic_current_lint_deliver(platform->lapic, lint_reg);
}

/* Where a configuration table may lie: "within any unreported, hidden
   system memory space or within the BIOS ROM region" (MP spec 1.1,
   Appendix A) -- anywhere in the 32-bit space. The floating pointer stays
   below 1 MB. */
#define APIC_MP_TABLE_LIMIT 0x100000000ULL

static uint8_t
apic_platform_mp_checksum(uint32_t addr, uint32_t len)
{
    uint8_t sum = 0x00;

    for (uint32_t i = 0; i < len; i++)
        sum += mem_readb_phys(addr + i);

    return sum;
}

static int
apic_platform_mp_range_valid(uint32_t base, uint32_t len)
{
    return len && (base < 0x100000) && (len <= (0x100000 - base));
}

static uint8_t
apic_platform_mp_search_ranges(apic_platform_mp_range_t ranges[4])
{
    uint8_t  count = 0;
    uint16_t ebda_segment;
    uint32_t ebda_base;
    int      ebda_valid;
    uint16_t base_kb;
    uint32_t base_last_kb;

    ebda_segment = mem_readw_phys(APIC_MP_BDA_EBDA_SEG);
    ebda_base    = ((uint32_t) ebda_segment) << 4;
    ebda_valid    = (ebda_segment != 0) && (ebda_base >= 0x0400) &&
                    ((ebda_base + APIC_MP_SCAN_1KB) <= 0x0a0000);
    if (ebda_valid) {
        ranges[count].base = ebda_base;
        ranges[count].len  = APIC_MP_SCAN_1KB;
        count++;
    }

    /* "Within the last kilobyte of system base memory" (MP spec 1.1, 4):
       40:13h may count the kilobyte an EBDA would take, or not, so the
       kilobyte below the size it gives and the one at it are both looked
       at (clipped to 640K). */
    base_kb = mem_readw_phys(APIC_MP_BDA_BASE_KB);
    if (!ebda_valid && (base_kb != 0) && (base_kb <= 640)) {
        base_last_kb = (((uint32_t) base_kb) << 10) - APIC_MP_SCAN_1KB;
        if (apic_platform_mp_range_valid(base_last_kb, (base_kb < 640) ? (2 * APIC_MP_SCAN_1KB) : APIC_MP_SCAN_1KB)) {
            ranges[count].base = base_last_kb;
            ranges[count].len  = (base_kb < 640) ? (2 * APIC_MP_SCAN_1KB) : APIC_MP_SCAN_1KB;
            count++;
        }
    }

    /* And 639K-640K whatever the EBDA says: operating systems look there
       anyway, so a pointer there is one they find -- and one to hide with
       the APIC off. */
    if (ebda_valid && (ebda_base != 0x9fc00)) {
        ranges[count].base = 0x9fc00;
        ranges[count].len  = APIC_MP_SCAN_1KB;
        count++;
    }

    ranges[count].base = 0xf0000;
    ranges[count].len  = 0x10000;
    count++;

    return count;
}

/* A configuration table at pcmp: anywhere in memory, "within any
   unreported, hidden system memory space or within the BIOS ROM region"
   (MP spec 1.1, Appendix A). */
static int
apic_platform_mp_pcmp_present(uint32_t pcmp)
{
    return (pcmp != 0) && (pcmp <= 0xfffffffc) &&
           (mem_readl_phys(pcmp) == APIC_MP_PCMP_SIGNATURE);
}

/* A floating pointer at fps: LENGTH 1 (16 bytes), bytes summing to zero
   (MP spec 1.1, Table 4-1). */
static int
apic_platform_mp_fps_valid(uint32_t fps)
{
    return (mem_readl_phys(fps) == APIC_MP_FP_SIGNATURE) && (mem_readb_phys(fps + 8) == 1) &&
           (apic_platform_mp_checksum(fps, 16) == 0);
}

static int
apic_platform_mp_find_table(uint32_t *fps_out, uint32_t *pcmp_out)
{
    apic_platform_mp_range_t ranges[4];
    uint8_t                  range_count;

    range_count = apic_platform_mp_search_ranges(ranges);
    for (uint8_t range = 0; range < range_count; range++) {
        uint32_t end = ranges[range].base + ranges[range].len;

        for (uint32_t addr = ranges[range].base; (addr + 16) <= end; addr += 16) {
            /* A granule of plain memory is looked through directly: POST
               writes the trigger by the hundred thousand before it builds
               the table, and each searched these 64 KB a lookup at a time. */
            const uint32_t gran_end = (addr | MEM_GRANULARITY_MASK) + 1;
            const uint32_t stop     = (gran_end < end) ? gran_end : end;
            const uint8_t *p        = ((stop - addr) >= 16) ? mem_phys_ptr(addr, stop - addr) : NULL;
            uint32_t       sig;

            if (p != NULL) {
                const uint32_t last = addr + (((stop - addr) - 16) & ~15u);

                for (;; addr += 16, p += 16) {
                    memcpy(&sig, p, 4);
                    if ((sig == APIC_MP_FP_SIGNATURE) || (addr == last))
                        break;
                }
                if (sig != APIC_MP_FP_SIGNATURE)
                    continue;
            }
            if (apic_platform_mp_fps_valid(addr)) {
                uint32_t pcmp = mem_readl_phys(addr + 4);

                /* A table, or a default configuration: no table, feature
                   byte 1 naming it (Table 4-1). pcmp 0 then. */
                if (apic_platform_mp_pcmp_present(pcmp) || ((pcmp == 0) && mem_readb_phys(addr + 11))) {
                    *fps_out  = addr;
                    *pcmp_out = pcmp;
                    return 1;
                }
            }
        }
    }

    return 0;
}

/* Whether bytes of the table are in RAM (memory, or shadow RAM, even
   write-protected), not the ROM or flash image itself: only then are they
   fixed or hidden, so no chip image is ever edited. */
static int
apic_platform_mp_writable(uint32_t addr, uint32_t len)
{
    const uint32_t ends[2] = { addr, addr + (len ? len : 1) - 1 };

    for (int i = 0; i < 2; i++) {
        const uint8_t *p = mem_phys_ptr(ends[i], 1);

        if ((p == NULL) || (p < ram) || (p >= (ram + mem_ram_size())))
            return 0;
    }
    return 1;
}

/* Where a byte of the table is, as the processor reads it: the memory
   behind that address in the map (shadow RAM, or the ROM image itself when
   it is not shadowed), else RAM. The fixups write there, so what they write
   is what the operating system reads. */
static uint8_t *
apic_platform_mp_at(uint32_t addr)
{
    static uint8_t nowhere; /* a byte nothing is behind: writes go nowhere */
    const uint8_t *p = mem_phys_ptr(addr, 1);

    if (p != NULL)
        return (uint8_t *) p;
    return (addr < mem_ram_size()) ? &ram[addr] : &nowhere;
}

/* The extended table's length, which a table of MP spec 1.4 carries at
   offset 28h; in a 1.1 table (SPEC_REV 1) that word is reserved (MP spec
   1.1, Table 4-2) and there is no extended table. */
static uint16_t
apic_platform_mp_ext_len(uint32_t pcmp)
{
    return (mem_readb_phys(pcmp + 6) >= 4) ? mem_readw_phys(pcmp + 40) : 0;
}

static void
apic_platform_mp_fixup_processor_lapic_ids(
        apic_platform_t *platform,
        uint32_t pcmp,
        const apic_platform_mp_table_policy_t *policy)
{
    uint16_t base_len;
    uint16_t ext_len;
    uint16_t entry_count;
    uint32_t entry_addr;
    uint32_t table_end;
    uint32_t full_table_end;
    uint8_t  bsp_id;
    int      patched = 0;

    /* Compatibility fixups mutate guest MP tables only under UP APIC policy. */
    if (!platform->uniprocessor_apic)
        return;
    /* Beige: with two processors the table the BIOS built is the truth. */
    if (cpu_smp_count > 1)
        return;

    if (!apic_platform_bsp_lapic_id(platform, &bsp_id))
        return;

    base_len = mem_readw_phys(pcmp + 4);
    if (base_len < 44)
        return;

    ext_len        = apic_platform_mp_ext_len(pcmp);
    entry_count    = mem_readw_phys(pcmp + 34);
    entry_addr     = pcmp + 44;
    table_end      = pcmp + base_len;
    full_table_end = table_end + ext_len;
    if ((((uint64_t) pcmp + base_len) > APIC_MP_TABLE_LIMIT) || ((uint64_t) full_table_end > APIC_MP_TABLE_LIMIT) ||
        (full_table_end < table_end))
        return;

    for (uint16_t entry = 0; (entry < entry_count) && (entry_addr < table_end); entry++) {
        uint8_t type = mem_readb_phys(entry_addr);

        switch (type) {
            case 0x00:
                if ((entry_addr + 20) > table_end)
                    return;

                /* Keep existing BSP entry aligned with LAPIC policy before table use. */
                if ((mem_readb_phys(entry_addr + 3) & 0x03) == 0x03) {
                    uint8_t old_id = mem_readb_phys(entry_addr + 1);

                    if (old_id != bsp_id) {
                        *apic_platform_mp_at(entry_addr + 1) = bsp_id;
                        patched = 1;
                        apic_platform_log(platform,
                                          "IOAPIC: MP CPU BSP LAPIC ID fixup %u -> %u\n",
                                          old_id, bsp_id);
                    }
                }
                entry_addr += 20;
                break;

            case 0x01:
            case 0x03:
            case 0x04:
                entry_addr += 8;
                break;

            case 0x02:
                entry_addr += 8;
                break;

            default:
                return;
        }
    }

    if (patched) {
        /* Any byte edit invalidates MP checksums and table metadata; repair together. */
        *apic_platform_mp_at(pcmp + 4)  = base_len & 0xff;
        *apic_platform_mp_at(pcmp + 5)  = base_len >> 8;
        *apic_platform_mp_at(pcmp + 34) = entry_count & 0xff;
        *apic_platform_mp_at(pcmp + 35) = entry_count >> 8;
        *apic_platform_mp_at(pcmp + 7)  = 0x00;
        *apic_platform_mp_at(pcmp + 7)  = (uint8_t) (0x00 - apic_platform_mp_checksum(pcmp, base_len));
    }
}

static void
apic_platform_mp_string(char *dst, uint32_t addr, uint8_t len)
{
    uint8_t pos;

    for (pos = 0; pos < len; pos++)
        dst[pos] = mem_readb_phys(addr + pos);

    while (pos && ((dst[pos - 1] == ' ') || (dst[pos - 1] == '\0')))
        pos--;

    dst[pos] = '\0';
}

static const char *
apic_platform_mp_int_type(uint8_t type)
{
    switch (type) {
        case 0x00: return "INT";
        case 0x01: return "NMI";
        case 0x02: return "SMI";
        case 0x03: return "ExtINT";
        default:   return "unknown";
    }
}

static const char *
apic_platform_mp_polarity(uint16_t flags)
{
    switch (flags & 0x0003) {
        case 0x0000: return "bus";
        case 0x0001: return "high";
        case 0x0003: return "low";
        default:     return "reserved";
    }
}

static const char *
apic_platform_mp_trigger(uint16_t flags)
{
    switch (flags & 0x000c) {
        case 0x0000: return "bus";
        case 0x0004: return "edge";
        case 0x000c: return "level";
        default:     return "reserved";
    }
}

static void
apic_platform_log_mp_table(apic_platform_t *platform, uint32_t fps, uint32_t pcmp)
{
    char     oem_id[9];
    char     product_id[13];
    uint8_t  fps_len      = mem_readb_phys(fps + 8);
    uint16_t base_len     = mem_readw_phys(pcmp + 4);
    uint8_t  spec_rev     = mem_readb_phys(pcmp + 6);
    uint32_t oem_table    = mem_readl_phys(pcmp + 28);
    uint16_t oem_len      = mem_readw_phys(pcmp + 32);
    uint16_t entry_count  = mem_readw_phys(pcmp + 34);
    uint32_t lapic_addr   = mem_readl_phys(pcmp + 36);
    uint16_t ext_len      = apic_platform_mp_ext_len(pcmp);
    uint8_t  ext_checksum = mem_readb_phys(pcmp + 42);
    uint32_t entry_addr   = pcmp + 44;
    uint32_t table_end    = pcmp + base_len;
    uint32_t fps_bytes    = fps_len * 16;
    int      fps_valid    = fps_len && ((fps + fps_bytes) <= 0x100000);
    int      pcmp_valid   = (base_len >= 44) && (((uint64_t) pcmp + base_len) <= APIC_MP_TABLE_LIMIT);

    apic_platform_mp_string(oem_id, pcmp + 8, 8);
    apic_platform_mp_string(product_id, pcmp + 16, 12);

    apic_platform_log(platform,
                      "IOAPIC: MP FPS addr=%08x len=%u spec=1.%u checksum=%s default_config=%02x features=%02x,%02x,%02x,%02x\n",
                      fps, fps_bytes, mem_readb_phys(fps + 9),
                      fps_valid ? (apic_platform_mp_checksum(fps, fps_bytes) ? "bad" : "ok") : "skipped",
                      mem_readb_phys(fps + 11), mem_readb_phys(fps + 12),
                      mem_readb_phys(fps + 13), mem_readb_phys(fps + 14), mem_readb_phys(fps + 15));

    apic_platform_log(platform,
                      "IOAPIC: MP PCMP addr=%08x len=%u spec=1.%u checksum=%s oem=\"%s\" product=\"%s\" entries=%u lapic=%08x oem_table=%08x oem_len=%u ext_len=%u ext_checksum=%02x\n",
                      pcmp, base_len, spec_rev,
                      pcmp_valid ? (apic_platform_mp_checksum(pcmp, base_len) ? "bad" : "ok") : "skipped",
                      oem_id, product_id, entry_count, lapic_addr, oem_table, oem_len, ext_len, ext_checksum);

    if (!pcmp_valid) {
        apic_platform_log(platform, "IOAPIC: MP PCMP base table has invalid length, skipping entry decode\n");
        return;
    }

    for (uint16_t entry = 0; (entry < entry_count) && (entry_addr < table_end); entry++) {
        uint8_t type = mem_readb_phys(entry_addr);

        switch (type) {
            case 0x00: {
                if ((entry_addr + 20) > table_end) {
                    apic_platform_log(platform, "IOAPIC: MP entry %u processor overruns base table\n", entry);
                    return;
                }
                apic_platform_log(platform,
                                  "IOAPIC: MP CPU entry=%u lapic_id=%u lapic_ver=%02x flags=%02x enabled=%u bsp=%u signature=%08x features=%08x\n",
                                  entry, mem_readb_phys(entry_addr + 1),
                                  mem_readb_phys(entry_addr + 2),
                                  mem_readb_phys(entry_addr + 3),
                                  !!(mem_readb_phys(entry_addr + 3) & 0x01),
                                  !!(mem_readb_phys(entry_addr + 3) & 0x02),
                                  mem_readl_phys(entry_addr + 4),
                                  mem_readl_phys(entry_addr + 8));
                entry_addr += 20;
                break;
            }

            case 0x01: {
                char bus_type[7];

                if ((entry_addr + 8) > table_end) {
                    apic_platform_log(platform, "IOAPIC: MP entry %u bus overruns base table\n", entry);
                    return;
                }
                apic_platform_mp_string(bus_type, entry_addr + 2, 6);
                apic_platform_log(platform, "IOAPIC: MP BUS entry=%u id=%u type=\"%s\"\n",
                                  entry, mem_readb_phys(entry_addr + 1), bus_type);
                entry_addr += 8;
                break;
            }

            case 0x02:
                if ((entry_addr + 8) > table_end) {
                    apic_platform_log(platform, "IOAPIC: MP entry %u I/O APIC overruns base table\n", entry);
                    return;
                }
                apic_platform_log(platform,
                                  "IOAPIC: MP IOAPIC entry=%u id=%u ver=%02x flags=%02x enabled=%u addr=%08x\n",
                                  entry, mem_readb_phys(entry_addr + 1),
                                  mem_readb_phys(entry_addr + 2),
                                  mem_readb_phys(entry_addr + 3),
                                  !!(mem_readb_phys(entry_addr + 3) & 0x01),
                                  mem_readl_phys(entry_addr + 4));
                entry_addr += 8;
                break;

            case 0x03:
            case 0x04:
                if ((entry_addr + 8) > table_end) {
                    apic_platform_log(platform, "IOAPIC: MP entry %u interrupt overruns base table\n", entry);
                    return;
                }
                apic_platform_log(platform,
                                  "IOAPIC: MP %sINT entry=%u type=%s flags=%04x polarity=%s trigger=%s src_bus=%u src_irq=%u dst_id=%u dst_int=%u\n",
                                  (type == 0x03) ? "IO" : "L", entry,
                                  apic_platform_mp_int_type(mem_readb_phys(entry_addr + 1)),
                                  mem_readw_phys(entry_addr + 2),
                                  apic_platform_mp_polarity(mem_readw_phys(entry_addr + 2)),
                                  apic_platform_mp_trigger(mem_readw_phys(entry_addr + 2)),
                                  mem_readb_phys(entry_addr + 4),
                                  mem_readb_phys(entry_addr + 5),
                                  mem_readb_phys(entry_addr + 6),
                                  mem_readb_phys(entry_addr + 7));
                entry_addr += 8;
                break;

            default:
                apic_platform_log(platform,
                                  "IOAPIC: MP unknown entry=%u type=%02x addr=%08x, stopping decode\n",
                                  entry, type, entry_addr);
                return;
        }
    }

    if (entry_addr != table_end)
        apic_platform_log(platform, "IOAPIC: MP decode ended at %08x, table end is %08x\n",
                          entry_addr, table_end);
}

static void
apic_platform_mp_learn_legacy_irq_routes(
        apic_platform_t *platform,
        uint32_t pcmp,
        const apic_platform_mp_table_policy_t *policy)
{
    uint8_t  legacy_bus[256] = { 0 };
    uint8_t  pci_bus[256] = { 0 };
    uint16_t base_len;
    uint16_t entry_count;
    uint32_t entry_addr;
    uint32_t table_end;

    if ((policy == NULL) ||
        ((policy->legacy_irq_route_handler == NULL) &&
         (policy->pci_irq_route_handler == NULL)))
        return;

    base_len = mem_readw_phys(pcmp + 4);
    if ((base_len < 44) || (((uint64_t) pcmp + base_len) > APIC_MP_TABLE_LIMIT))
        return;

    entry_count = mem_readw_phys(pcmp + 34);
    entry_addr  = pcmp + 44;
    table_end   = pcmp + base_len;

    for (uint16_t entry = 0; (entry < entry_count) && (entry_addr < table_end); entry++) {
        uint8_t type = mem_readb_phys(entry_addr);

        switch (type) {
            case 0x00:
                entry_addr += 20;
                break;

            case 0x01: {
                char bus_type[7];
                uint8_t bus_id;

                if ((entry_addr + 8) > table_end)
                    return;

                bus_id = mem_readb_phys(entry_addr + 1);
                apic_platform_mp_string(bus_type, entry_addr + 2, 6);
                if (!strcmp(bus_type, "ISA") || !strcmp(bus_type, "EISA") ||
                    !strcmp(bus_type, "MCA"))
                    legacy_bus[bus_id] = 1;
                else if (!strcmp(bus_type, "PCI"))
                    pci_bus[bus_id] = 1;
                entry_addr += 8;
                break;
            }

            case 0x02:
                entry_addr += 8;
                break;

            case 0x03:
                if ((entry_addr + 8) > table_end)
                    return;

                if (mem_readb_phys(entry_addr + 1) == 0x00) {
                    uint8_t src_bus = mem_readb_phys(entry_addr + 4);
                    uint8_t src_irq = mem_readb_phys(entry_addr + 5);
                    uint8_t dst_int = mem_readb_phys(entry_addr + 7);

                    apic_platform_log(platform,
                                      "IOAPIC: MP IOINT learn src_bus=%u src_irq=%u bus_type=%s dst_int=%u\n",
                                      src_bus, src_irq, pci_bus[src_bus] ? "PCI" :
                                      (legacy_bus[src_bus] ? "legacy" : "unknown"),
                                      dst_int);

                    if ((policy->legacy_irq_route_handler != NULL) &&
                        legacy_bus[src_bus] && (src_irq < 16) && (dst_int < 24))
                        policy->legacy_irq_route_handler(policy->legacy_irq_route_priv,
                                                         src_irq, dst_int);

                    if ((policy->pci_irq_route_handler != NULL) &&
                        pci_bus[src_bus] && ((src_irq >> 2) < 32) &&
                        (dst_int < 24))
                        policy->pci_irq_route_handler(policy->pci_irq_route_priv,
                                                      src_bus, src_irq >> 2,
                                                      src_irq & 0x03, dst_int);
                }
                entry_addr += 8;
                break;

            case 0x04:
                entry_addr += 8;
                break;

            default:
                return;
        }
    }
}

void
apic_platform_mp_forget(apic_platform_t *platform)
{
    if (platform == NULL)
        return;

    free(platform->mp_seen);
    platform->mp_seen          = NULL;
    platform->mp_seen_len      = 0;
    /* A table rebuilt elsewhere after a reset is looked for afresh. */
    platform->mp_fps           = 0;
    platform->mp_seen_fps_ptr  = NULL;
    platform->mp_seen_pcmp_ptr = NULL;
    platform->mp_gone_fps_ptr  = NULL;
    platform->mp_gone_pcmp_ptr = NULL;
    /* Tables rebuilt after a reset are seen to afresh. */
    platform->acpi_done        = 0;
    platform->acpi_triggers    = 0;
    platform->acpi_scans       = 0;
}

/* The floating pointer at fps is not there, or (pcmp_ptr) points at no
   table: remembered for the triggers after. */
static void
apic_platform_mp_gone(apic_platform_t *platform, uint32_t fps, uint32_t pcmp, int pcmp_known)
{
    const uint8_t *f = mem_phys_ptr(fps, 16);
    const uint8_t *t = pcmp_known ? mem_phys_ptr(pcmp, 4) : NULL;

    platform->mp_gone_fps_ptr  = NULL;
    platform->mp_gone_pcmp_ptr = NULL;
    if ((f == NULL) || (pcmp_known && (t == NULL)))
        return;
    memcpy(platform->mp_gone_fps, f, 16);
    if (t != NULL)
        memcpy(platform->mp_gone_pcmp, t, 4);
    platform->mp_gone_pcmp_ptr = t;
    platform->mp_gone_gen      = mem_mapping_gen;
    platform->mp_gone_fps_ptr  = f;
}

/* The whole table, extended part included, wherever in the 32-bit space it
   is. Read as the processor reads it, as the walks do: in the
   F segment that may be ROM, not ram[]. */
static uint32_t
apic_platform_mp_table_len(uint32_t pcmp)
{
    uint32_t len;

    if ((uint64_t) pcmp > (APIC_MP_TABLE_LIMIT - 44))
        return 0;
    len = (uint32_t) mem_readw_phys(pcmp + 4) + apic_platform_mp_ext_len(pcmp);
    if ((len < 44) || (((uint64_t) pcmp + len) > APIC_MP_TABLE_LIMIT))
        return 0;
    return len;
}

/* Whether the len bytes at addr are (cmp) or become (!cmp) buf's: a
   granule at a time straight from memory where it is plain memory, a byte
   at a time through the bus where it is not. */
static int
apic_platform_mp_bytes(uint8_t *buf, uint32_t addr, uint32_t len, int cmp)
{
    while (len) {
        uint32_t       span = MEM_GRANULARITY_SIZE - (addr & MEM_GRANULARITY_MASK);
        const uint8_t *p;

        if (span > len)
            span = len;
        p = mem_phys_ptr(addr, span);
        if (p != NULL) {
            if (!cmp)
                memcpy(buf, p, span);
            else if (memcmp(buf, p, span))
                return 0;
        } else {
            for (uint32_t i = 0; i < span; i++) {
                const uint8_t v = mem_readb_phys(addr + i);

                if (!cmp)
                    buf[i] = v;
                else if (buf[i] != v)
                    return 0;
            }
        }
        buf += span;
        addr += span;
        len -= span;
    }
    return 1;
}

static int
apic_platform_mp_unchanged(const apic_platform_t *platform, uint32_t fps, uint32_t pcmp)
{
    return (platform->mp_seen != NULL) && (platform->mp_seen_fps == fps) &&
           (platform->mp_seen_pcmp == pcmp) &&
           (apic_platform_mp_table_len(pcmp) == platform->mp_seen_len) &&
           apic_platform_mp_bytes(platform->mp_seen, fps, 16, 1) &&
           apic_platform_mp_bytes(platform->mp_seen + 16, pcmp, platform->mp_seen_len, 1);
}

static void
apic_platform_mp_remember(apic_platform_t *platform, uint32_t fps, uint32_t pcmp)
{
    const uint32_t len = apic_platform_mp_table_len(pcmp);

    apic_platform_mp_forget(platform);
    platform->mp_fps = fps; /* forget clears it; this table is where it was */
    if ((len == 0) || (fps > (0x100000 - 16)))
        return;
    platform->mp_seen = (uint8_t *) malloc(16 + len);
    if (platform->mp_seen == NULL)
        return;
    (void) apic_platform_mp_bytes(platform->mp_seen, fps, 16, 0);
    (void) apic_platform_mp_bytes(platform->mp_seen + 16, pcmp, len, 0);
    platform->mp_seen_fps  = fps;
    platform->mp_seen_pcmp = pcmp;
    platform->mp_seen_len  = len;
    platform->mp_seen_fps_ptr  = mem_phys_ptr(fps, 16);
    platform->mp_seen_pcmp_ptr = mem_phys_ptr(pcmp, len);
    platform->mp_seen_gen      = mem_mapping_gen;
}

/* Beige: whether len bytes at addr are unused: all 00h or all FFh. */
static int
apic_platform_mp_lab_free(uint32_t addr, uint32_t len)
{
    const uint8_t first = mem_readb_phys(addr);

    if ((first != 0x00) && (first != 0xff))
        return 0;
    for (uint32_t i = 1; i < len; i++) {
        if (mem_readb_phys(addr + i) != first)
            return 0;
    }
    return 1;
}

/* Beige: BEIGE_SMP_ANY_MACHINE (cpu_smp_machine_max()) runs more processors
   than the board takes, and its BIOS's table lists only the board's. For
   testing, the table in RAM gets a processor entry for each processor it
   does not list -- a copy of its last one, enabled, not the BSP, with the
   next local APIC IDs -- placed after the processor entries; the rest of the
   base table and the extended table move up. Where the bytes after the table
   are in use, the table moves to unused shadow RAM in E0000h-FFFFFh (the
   BIOS's, which no operating system takes) and the floating pointer follows;
   nothing in use is overwritten. The table's address, moved or not. */
static uint32_t
apic_platform_mp_lab_add_cpus(uint32_t fps, uint32_t pcmp)
{
    const uint16_t base_len = mem_readw_phys(pcmp + 4);
    const uint16_t ext_len  = apic_platform_mp_ext_len(pcmp);
    const uint16_t count    = mem_readw_phys(pcmp + 34);
    uint32_t       pos      = pcmp + 44;
    uint32_t       cpu_end  = 0;
    uint32_t       last_cpu = 0;
    int            cpus     = 0;
    int            need;
    uint32_t       add;
    uint32_t       total;
    uint32_t       dst;
    uint8_t        top_id = 0;

    if ((machine < 0) || (cpu_smp_count <= machine_max_cpus(machine)) || (base_len < 44))
        return pcmp;
    /* BEIGE_SMP_LAB_DUAL tests the BIOS's own table: nothing is added. */
    if (cpu_smp_lab_dual())
        return pcmp;
    for (uint16_t i = 0; i < count; i++) {
        const uint8_t type = mem_readb_phys(pos);

        if (type == 0) {
            cpus++;
            last_cpu = pos - pcmp;
            if (mem_readb_phys(pos + 1) > top_id)
                top_id = mem_readb_phys(pos + 1);
            pos += 20;
            cpu_end = pos - pcmp;
        } else if (type <= 4)
            pos += 8;
        else
            return pcmp; /* an entry this does not know: leave the table alone */
        if (pos > (pcmp + base_len))
            return pcmp;
    }
    need = cpu_smp_count - cpus;
    if ((need <= 0) || !last_cpu)
        return pcmp;
    add   = (uint32_t) need * 20;
    total = base_len + ext_len; /* the extended part included */

    /* In place, or a copy somewhere unused. */
    dst = 0;
    if (apic_platform_mp_writable(pcmp, total + add) && apic_platform_mp_lab_free(pcmp + total, add))
        dst = pcmp;
    /* FFh first (the image's padding), then 00h (which may be the BIOS's
       data, zeroed). */
    for (int pass = 0; !dst && (pass < 2); pass++) {
        for (uint32_t a = 0xe0000; !dst && ((a + total + add) <= 0x100000); a += 16) {
            if ((mem_readb_phys(a) == (pass ? 0x00 : 0xff)) && apic_platform_mp_writable(a, total + add) &&
                apic_platform_mp_lab_free(a, total + add) && (((a + total + add) <= fps) || (a >= (fps + 16))))
                dst = a;
        }
    }
    if (!dst || !apic_platform_mp_writable(fps, 16)) {
        always_log("IOAPIC: BEIGE_SMP_ANY_MACHINE: PCMP [%08x] lists %i of %i processors, and there is no room for %u more bytes: left as it is\n",
                   pcmp, cpus, cpu_smp_count, add);
        return pcmp;
    }
    if (dst != pcmp) {
        for (uint32_t i = 0; i < total; i++)
            *apic_platform_mp_at(dst + i) = *apic_platform_mp_at(pcmp + i);
    }

    /* Move what follows the processor entries up, last byte first. */
    for (uint32_t a = total; a-- > cpu_end;)
        *apic_platform_mp_at(dst + a + add) = *apic_platform_mp_at(dst + a);
    for (int n = 0; n < need; n++) {
        const uint32_t e = dst + cpu_end + (uint32_t) n * 20;

        for (int i = 0; i < 20; i++)
            *apic_platform_mp_at(e + i) = *apic_platform_mp_at(dst + last_cpu + i);
        *apic_platform_mp_at(e + 1) = (uint8_t) (top_id + 1 + n); /* local APIC ID */
        *apic_platform_mp_at(e + 3) = 0x01;                        /* enabled, not the BSP */
    }
    /* An I/O APIC whose ID one of the new processors now has moves above them
       all, and so do the interrupt entries sent to it: the IDs share one
       APIC bus, and Linux renumbers such an I/O APIC while its interrupts
       still name the old ID (no timer pin: a NULL dereference in
       check_timer()). The I/O APIC's own ID register is the operating
       system's to set from the table (Linux does). */
    {
        uint8_t  next_id = (uint8_t) (top_id + need + 1);
        uint32_t e       = dst + 44;

        for (uint16_t i = 0; i < (uint16_t) (count + need); i++) {
            const uint8_t type = mem_readb_phys(e);

            if ((type == 2) && (mem_readb_phys(e + 1) > top_id) && (mem_readb_phys(e + 1) <= (top_id + need))) {
                const uint8_t old_id = mem_readb_phys(e + 1);
                uint32_t      f      = dst + 44;

                for (uint16_t j = 0; j < (uint16_t) (count + need); j++) {
                    const uint8_t t = mem_readb_phys(f);

                    if ((t == 3) && (mem_readb_phys(f + 6) == old_id))
                        *apic_platform_mp_at(f + 6) = next_id;
                    f += t ? 8 : 20;
                }
                *apic_platform_mp_at(e + 1) = next_id;
                always_log("IOAPIC: BEIGE_SMP_ANY_MACHINE: the table's I/O APIC %u is now %u\n", old_id, next_id);
                next_id++;
            }
            e += type ? 8 : 20;
        }
    }
    *apic_platform_mp_at(dst + 4)  = (uint8_t) (base_len + add);
    *apic_platform_mp_at(dst + 5)  = (uint8_t) ((base_len + add) >> 8);
    *apic_platform_mp_at(dst + 34) = (uint8_t) (count + need);
    *apic_platform_mp_at(dst + 35) = (uint8_t) ((count + need) >> 8);
    *apic_platform_mp_at(dst + 7)  = 0x00;
    *apic_platform_mp_at(dst + 7)  = (uint8_t) (0x00 - apic_platform_mp_checksum(dst, base_len + add));
    if (dst != pcmp) {
        const uint32_t fps_len = (uint32_t) mem_readb_phys(fps + 8) * 16;

        for (int i = 0; i < 4; i++)
            *apic_platform_mp_at(fps + 4 + i) = (uint8_t) (dst >> (8 * i));
        *apic_platform_mp_at(fps + 10) = 0x00;
        *apic_platform_mp_at(fps + 10) = (uint8_t) (0x00 - apic_platform_mp_checksum(fps, fps_len ? fps_len : 16));
    }
    always_log("IOAPIC: BEIGE_SMP_ANY_MACHINE: %i processor entr%s added to PCMP [%08x]%s (local APIC IDs %u-%u)\n",
               need, (need == 1) ? "y" : "ies", dst, (dst != pcmp) ? ", moved there" : "", top_id + 1, top_id + need);
    return dst;
}

/* Beige: the ACPI tables' MADT.

   A BIOS of 1998-99 may build ACPI tables (RSDT, FADT, DSDT) for a board
   that takes two processors and still give no Multiple APIC Description
   Table: the S2DGE's AMIBIOS 1.0 with "ACPI Aware O/S" on lists FACP alone.
   An operating system in ACPI mode finds processors and I/O APICs only
   there (ACPI 1.0 5.2.8; ArcaOS's ACPI.PSD, Linux's "No APIC-table,
   disabling MPS"), so such a board ran one processor. With two or more,
   once the BIOS's MP table and ACPI tables are there, a MADT is made from
   the MP table -- its processor entries (as fixed above), I/O APICs, ISA
   interrupt assignments that are not identity as source overrides, the
   SCI as level-triggered, active high (the PIIX4 drives IRQ 9 high: 7.2.7),
   NMI inputs -- put in unused shadow RAM in E0000h-FFFFFh as the lab table
   is, and added to the RSDT (in place, or in a moved copy with the RSDP
   following). Processor objects of the DSDT that share one processor ID
   (that BIOS gives CPU0 and CPU1 both 1) are renumbered, so that each MADT
   entry names one. A table set that has a MADT is left alone. */

#define ACPI_SIG(a, b, c, d) ((uint32_t) (a) | ((uint32_t) (b) << 8) | ((uint32_t) (c) << 16) | ((uint32_t) (d) << 24))
#define ACPI_MADT_MAX     1024
#define ACPI_MAX_PROC_OBJ 16

static void
apic_platform_acpi_w32(uint32_t addr, uint32_t val)
{
    for (int i = 0; i < 4; i++)
        *apic_platform_mp_at(addr + i) = (uint8_t) (val >> (8 * i));
}

/* A table header at addr with signature sig (0: any), length at least
   min_len, and bytes summing to zero; its length, else 0. */
static uint32_t
apic_platform_acpi_table(uint32_t addr, uint32_t sig, uint32_t min_len)
{
    uint32_t len;

    if ((addr < 0x1000) || (addr > 0xffffff00))
        return 0;
    if (sig && (mem_readl_phys(addr) != sig))
        return 0;
    len = mem_readl_phys(addr + 4);
    if ((len < min_len) || (len > 0x100000) || (((uint64_t) addr + len) > 0x100000000ULL))
        return 0;
    if (apic_platform_mp_checksum(addr, len) != 0)
        return 0;
    return len;
}

/* The RSDP: "RSD PTR " on a 16-byte boundary in the EBDA's first kilobyte
   or in E0000h-FFFFFh, its first 20 bytes summing to zero (ACPI 1.0
   5.2.4.1). */
static uint32_t
apic_platform_acpi_find_rsdp(void)
{
    const uint32_t ebda   = ((uint32_t) mem_readw_phys(APIC_MP_BDA_EBDA_SEG)) << 4;
    const uint32_t base[2] = { ebda, 0xe0000 };
    const uint32_t len[2]  = { 1024, 0x20000 };

    for (int r = 0; r < 2; r++) {
        if ((r == 0) && ((ebda < 0x400) || (ebda >= 0xa0000)))
            continue;
        for (uint32_t a = base[r]; a < (base[r] + len[r]); a += 16) {
            if ((mem_readl_phys(a) == ACPI_SIG('R', 'S', 'D', ' ')) &&
                (mem_readl_phys(a + 4) == ACPI_SIG('P', 'T', 'R', ' ')) &&
                (apic_platform_mp_checksum(a, 20) == 0))
                return a;
        }
    }
    return 0;
}

/* Where an ACPI Processor object's ID byte is in the DSDT: a ProcessorOp
   (5Bh 83h), its PkgLength, a NameString (root and parent prefixes, then
   one name, or a dual- or multi-name path), ProcID, a dword PblkAddr and a
   PblkLen of 0 or 6 (ACPI 1.0 16.2.3, 16.2.5.2). Returns the offsets of up
   to max ID bytes in their order. */
static int
apic_platform_acpi_proc_objects(uint32_t dsdt, uint32_t len, uint32_t *ids, int max)
{
    int n = 0;

    for (uint32_t o = 36; ((o + 13) < len) && (n < max); o++) {
        uint32_t p;
        uint8_t  lead;
        uint32_t names;

        if ((mem_readb_phys(dsdt + o) != 0x5b) || (mem_readb_phys(dsdt + o + 1) != 0x83))
            continue;
        p    = o + 2;
        lead = mem_readb_phys(dsdt + p);
        p += 1 + (lead >> 6); /* PkgLength's following bytes */
        while ((p < len) && ((mem_readb_phys(dsdt + p) == '\\') || (mem_readb_phys(dsdt + p) == '^')))
            p++;
        if (mem_readb_phys(dsdt + p) == 0x2e) {
            names = 2;
            p++;
        } else if (mem_readb_phys(dsdt + p) == 0x2f) {
            names = mem_readb_phys(dsdt + p + 1);
            p += 2;
        } else
            names = 1;
        if (!names || ((p + (names * 4) + 6) > len))
            continue;
        {
            int good = 1;

            for (uint32_t i = 0; good && (i < (names * 4)); i++) {
                const uint8_t c = mem_readb_phys(dsdt + p + i);

                good = ((c >= 'A') && (c <= 'Z')) || ((c >= '0') && (c <= '9')) || (c == '_');
            }
            if (!good)
                continue;
        }
        p += names * 4;
        if ((mem_readb_phys(dsdt + p + 5) != 0) && (mem_readb_phys(dsdt + p + 5) != 6))
            continue;
        ids[n++] = p;
        o        = p;
    }
    return n;
}

/* Unused shadow RAM in E0000h-FFFFFh for len bytes (FFh, the image's padding,
   before 00h), as the lab MP table takes; 0 if there is none. */
static uint32_t
apic_platform_acpi_room(uint32_t len)
{
    for (int pass = 0; pass < 2; pass++) {
        for (uint32_t a = 0xe0000; (a + len) <= 0x100000; a += 16) {
            if ((mem_readb_phys(a) == (pass ? 0x00 : 0xff)) && apic_platform_mp_writable(a, len) &&
                apic_platform_mp_lab_free(a, len))
                return a;
        }
    }
    return 0;
}

/* Beige: a table's address added to the RSDT: in place where the four bytes
   after it are unused, else in a copy with room, the RSDP pointing at it. */
static int
apic_platform_acpi_rsdt_append(uint32_t rsdp, uint32_t table)
{
    const uint32_t rsdt     = mem_readl_phys(rsdp + 16);
    const uint32_t rsdt_len = apic_platform_acpi_table(rsdt, ACPI_SIG('R', 'S', 'D', 'T'), 36);
    uint32_t       new_rsdt = rsdt;

    if (!rsdt_len)
        return 0;
    if (!apic_platform_mp_writable(rsdt, rsdt_len + 4) || !apic_platform_mp_lab_free(rsdt + rsdt_len, 4)) {
        new_rsdt = apic_platform_acpi_room(rsdt_len + 4 + 16);
        if (!new_rsdt || !apic_platform_mp_writable(rsdp, 20))
            return 0;
        for (uint32_t i = 0; i < rsdt_len; i++)
            *apic_platform_mp_at(new_rsdt + i) = mem_readb_phys(rsdt + i);
    }
    apic_platform_acpi_w32(new_rsdt + rsdt_len, table);
    apic_platform_acpi_w32(new_rsdt + 4, rsdt_len + 4);
    *apic_platform_mp_at(new_rsdt + 9) = 0x00;
    *apic_platform_mp_at(new_rsdt + 9) = (uint8_t) (0x00 - apic_platform_mp_checksum(new_rsdt, rsdt_len + 4));
    if (new_rsdt != rsdt) {
        apic_platform_acpi_w32(rsdp + 16, new_rsdt);
        *apic_platform_mp_at(rsdp + 8) = 0x00;
        *apic_platform_mp_at(rsdp + 8) = (uint8_t) (0x00 - apic_platform_mp_checksum(rsdp, 20));
        if (mem_readb_phys(rsdp + 15) >= 2) {
            const uint32_t xlen = mem_readl_phys(rsdp + 20);

            if ((xlen >= 36) && (xlen <= 64)) {
                *apic_platform_mp_at(rsdp + 32) = 0x00;
                *apic_platform_mp_at(rsdp + 32) = (uint8_t) (0x00 - apic_platform_mp_checksum(rsdp, xlen));
            }
        }
    }
    return 1;
}

/* Beige: Processor objects for the MADT's processors the DSDT has none for
   (the lab's extra processors, or a board whose DSDT lists fewer than it
   takes), in an SSDT of their own: Scope (\_PR) { Processor (BCPn, id, 0, 0)
   { } ... } (ACPI 1.0 5.2.10 and 16.2.5.2-3; \_PR is predefined), without
   a P_BLK, so no throttling or C2/C3 for them. Added to the RSDT; the DSDT
   is not changed. An OS that wants a Processor object for each processor in
   the MADT (Windows' ACPI HAL) gets one. */
static void
apic_platform_acpi_add_ssdt(apic_platform_t *platform, uint32_t rsdp, uint32_t madt)
{
    const uint32_t rsdt     = mem_readl_phys(rsdp + 16);
    const uint32_t rsdt_len = apic_platform_acpi_table(rsdt, ACPI_SIG('R', 'S', 'D', 'T'), 36);
    const uint32_t madt_len = apic_platform_acpi_table(madt, ACPI_SIG('A', 'P', 'I', 'C'), 44);
    uint8_t        have[256] = { 0 };
    uint8_t        ids[CPU_SMP_MAX];
    int            n = 0;
    uint32_t       facp = 0;
    uint8_t        ssdt[64 + (CPU_SMP_MAX * 13)];
    uint32_t       body;
    uint32_t       len;
    uint32_t       dst;

    if (!rsdt_len || !madt_len)
        return;
    for (uint32_t i = 36; (i + 4) <= rsdt_len; i += 4) {
        const uint32_t t = mem_readl_phys(rsdt + i);

        if (apic_platform_acpi_table(t, ACPI_SIG('F', 'A', 'C', 'P'), 116))
            facp = t;
        /* One of these already there (a reset since): nothing to add. */
        if ((mem_readl_phys(t) == ACPI_SIG('S', 'S', 'D', 'T')) &&
            (mem_readl_phys(t + 16) == ACPI_SIG('B', 'E', 'I', 'G')))
            return;
    }
    if (facp) {
        const uint32_t dsdt     = mem_readl_phys(facp + 40);
        const uint32_t dsdt_len = apic_platform_acpi_table(dsdt, ACPI_SIG('D', 'S', 'D', 'T'), 36);
        uint32_t       obj[ACPI_MAX_PROC_OBJ];
        const int      nobj     = dsdt_len ? apic_platform_acpi_proc_objects(dsdt, dsdt_len, obj, ACPI_MAX_PROC_OBJ) : 0;

        for (int i = 0; i < nobj; i++)
            have[mem_readb_phys(dsdt + obj[i])] = 1;
    }
    for (uint32_t e = 44; (e + 8) <= madt_len;) {
        const uint8_t t = mem_readb_phys(madt + e);
        const uint8_t l = mem_readb_phys(madt + e + 1);

        if (l < 2)
            break;
        if ((t == 0) && (l >= 8) && (mem_readb_phys(madt + e + 4) & 1) && !have[mem_readb_phys(madt + e + 2)] &&
            (n < CPU_SMP_MAX)) {
            ids[n++]                          = mem_readb_phys(madt + e + 2);
            have[mem_readb_phys(madt + e + 2)] = 1;
        }
        e += l;
    }
    if (!n)
        return;

    memset(ssdt, 0, sizeof(ssdt));
    memcpy(ssdt, "SSDT", 4);
    ssdt[8] = 1;
    memcpy(ssdt + 10, "BEIGE ", 6);
    memcpy(ssdt + 16, "BEIGECPU", 8);
    ssdt[24] = 1;
    memcpy(ssdt + 28, "BEIG", 4);
    ssdt[32] = 1;
    body     = 36;
    {
        /* ScopeOp PkgLength '\_PR_' then the Processor objects. */
        const uint32_t inner = 5 + (uint32_t) n * 13;
        uint32_t       pkg   = inner + 1;

        ssdt[body++] = 0x10;
        if (pkg < 64)
            ssdt[body++] = (uint8_t) pkg;
        else {
            pkg += 1;
            ssdt[body++] = (uint8_t) (0x40 | (pkg & 0x0f));
            ssdt[body++] = (uint8_t) (pkg >> 4);
        }
        ssdt[body++] = '\\';
        memcpy(ssdt + body, "_PR_", 4);
        body += 4;
        for (int i = 0; i < n; i++) {
            ssdt[body++] = 0x5b;
            ssdt[body++] = 0x83;
            ssdt[body++] = 11; /* PkgLength: itself, NameSeg, ProcID, PblkAddr, PblkLen */
            ssdt[body++] = 'B';
            ssdt[body++] = 'C';
            ssdt[body++] = 'P';
            ssdt[body++] = "0123456789ABCDEF"[ids[i] & 0x0f];
            ssdt[body++] = ids[i];
            body += 4; /* PblkAddr 0 */
            ssdt[body++] = 0; /* PblkLen */
        }
    }
    len = body;
    for (int i = 0; i < 4; i++)
        ssdt[4 + i] = (uint8_t) (len >> (8 * i));
    {
        uint8_t sum = 0;

        for (uint32_t i = 0; i < len; i++)
            sum += ssdt[i];
        ssdt[9] = (uint8_t) (0x00 - sum);
    }

    dst = 0;
    if (platform->acpi_ssdt && (len <= platform->acpi_ssdt_room) && apic_platform_mp_writable(platform->acpi_ssdt, len))
        dst = platform->acpi_ssdt;
    if (!dst)
        dst = apic_platform_acpi_room(len);
    if (!dst) {
        always_log("ACPI: no unused shadow RAM for an SSDT with %i Processor objects: none added\n", n);
        return;
    }
    for (uint32_t i = 0; i < len; i++)
        *apic_platform_mp_at(dst + i) = ssdt[i];
    if (!apic_platform_acpi_rsdt_append(rsdp, dst)) {
        for (uint32_t i = 0; i < len; i++)
            *apic_platform_mp_at(dst + i) = 0xff;
        always_log("ACPI: no room for a longer RSDT: no SSDT for %i processors\n", n);
        return;
    }
    platform->acpi_ssdt      = dst;
    platform->acpi_ssdt_room = (platform->acpi_ssdt_room > len) ? platform->acpi_ssdt_room : len;
    always_log("ACPI: %i of the MADT's processors had no Processor object: an SSDT with them at %08x (%u bytes)\n",
               n, dst, len);
}

/* Beige: the BIOS's own MADT, where it lists fewer processors than the MP
   table (the lab's extra processors, BEIGE_SMP_ANY_MACHINE): a copy with a
   Local APIC entry for each missing one, after the BIOS's, with the next
   ACPI processor IDs, goes to unused shadow RAM, and the RSDT (and XSDT)
   entry is pointed at it. The DSDT is not touched: an OS that wants a
   Processor object for each processor does not get one for these. */
static void
apic_platform_acpi_extend_madt(apic_platform_t *platform, uint32_t rsdp, uint32_t rsdt, uint32_t rsdt_len,
                               uint32_t old)
{
    const uint32_t len  = apic_platform_acpi_table(old, ACPI_SIG('A', 'P', 'I', 'C'), 44);
    const uint32_t fps  = platform->mp_fps;
    uint32_t       pcmp;
    uint8_t        have[256] = { 0 };
    uint8_t        add_apic[CPU_SMP_MAX];
    int            nadd     = 0;
    uint32_t       lapic_end = 44;
    uint8_t        next_id  = 0;
    uint8_t        madt[ACPI_MADT_MAX];
    uint32_t       m;
    uint32_t       dst;

    if (!len || (len > (ACPI_MADT_MAX - (CPU_SMP_MAX * 8))) || !fps ||
        !(pcmp = mem_readl_phys(fps + 4)) || !apic_platform_mp_pcmp_present(pcmp))
        return;

    for (uint32_t e = 44; (e + 2) <= len;) {
        const uint8_t t = mem_readb_phys(old + e);
        const uint8_t l = mem_readb_phys(old + e + 1);

        if (l < 2)
            return; /* not a table this can walk */
        if ((t == 0) && (l >= 8)) {
            have[mem_readb_phys(old + e + 3)] = 1;
            if (mem_readb_phys(old + e + 2) >= next_id)
                next_id = mem_readb_phys(old + e + 2) + 1;
            lapic_end = e + l;
        }
        e += l;
    }

    {
        const uint16_t count = mem_readw_phys(pcmp + 34);
        uint32_t       e     = pcmp + 44;

        for (uint16_t i = 0; i < count; i++) {
            const uint8_t t = mem_readb_phys(e);

            if (t == 0) {
                const uint8_t id = mem_readb_phys(e + 1);

                if ((mem_readb_phys(e + 3) & 1) && !have[id] && (nadd < CPU_SMP_MAX)) {
                    add_apic[nadd++] = id;
                    have[id]         = 1;
                }
                e += 20;
            } else if (t <= 4)
                e += 8;
            else
                break;
        }
    }
    if (!nadd)
        return;

    /* The BIOS's entries, the new Local APICs after its last one. */
    m = 0;
    for (uint32_t i = 0; i < lapic_end; i++)
        madt[m++] = mem_readb_phys(old + i);
    for (int i = 0; i < nadd; i++) {
        madt[m]     = 0;
        madt[m + 1] = 8;
        madt[m + 2] = next_id++;
        madt[m + 3] = add_apic[i];
        madt[m + 4] = 1; /* enabled */
        madt[m + 5] = madt[m + 6] = madt[m + 7] = 0;
        m += 8;
    }
    for (uint32_t i = lapic_end; i < len; i++)
        madt[m++] = mem_readb_phys(old + i);
    /* Each I/O APIC's ID as the MP table now has it: the lab renumbers one
       whose ID a new processor's local APIC takes. */
    for (uint32_t e = 44; (e + 12) <= m; e += (madt[e + 1] >= 2) ? madt[e + 1] : 2) {
        if ((madt[e] == 1) && (madt[e + 1] >= 12)) {
            const uint32_t addr  = madt[e + 4] | (madt[e + 5] << 8) | (madt[e + 6] << 16) | ((uint32_t) madt[e + 7] << 24);
            const uint16_t count = mem_readw_phys(pcmp + 34);
            uint32_t       p     = pcmp + 44;

            for (uint16_t i = 0; i < count; i++) {
                const uint8_t t = mem_readb_phys(p);

                if ((t == 2) && (mem_readl_phys(p + 4) == addr))
                    madt[e + 2] = mem_readb_phys(p + 1);
                p += t ? 8 : 20;
            }
        }
    }
    for (int i = 0; i < 4; i++)
        madt[4 + i] = (uint8_t) (m >> (8 * i));
    madt[9] = 0;
    {
        uint8_t sum = 0;

        for (uint32_t i = 0; i < m; i++)
            sum += madt[i];
        madt[9] = (uint8_t) (0x00 - sum);
    }

    dst = 0;
    if (platform->acpi_madt && (m <= platform->acpi_madt_room) && apic_platform_mp_writable(platform->acpi_madt, m))
        dst = platform->acpi_madt;
    if (!dst)
        dst = apic_platform_acpi_room(m);
    if (!dst || !apic_platform_mp_writable(rsdt, rsdt_len)) {
        always_log("ACPI: the BIOS's MADT lists %i fewer processors than the MP table, and there is no room for a "
                   "longer one: left as it is\n", nadd);
        return;
    }
    for (uint32_t i = 0; i < m; i++)
        *apic_platform_mp_at(dst + i) = madt[i];
    platform->acpi_madt      = dst;
    platform->acpi_madt_room = (platform->acpi_madt_room > m) ? platform->acpi_madt_room : m;

    /* The RSDT's entry, and the XSDT's of an ACPI 2.0 RSDP. */
    for (uint32_t i = 36; (i + 4) <= rsdt_len; i += 4)
        if (mem_readl_phys(rsdt + i) == old)
            apic_platform_acpi_w32(rsdt + i, dst);
    *apic_platform_mp_at(rsdt + 9) = 0x00;
    *apic_platform_mp_at(rsdt + 9) = (uint8_t) (0x00 - apic_platform_mp_checksum(rsdt, rsdt_len));
    if ((mem_readb_phys(rsdp + 15) >= 2) && !mem_readl_phys(rsdp + 28)) {
        const uint32_t xsdt     = mem_readl_phys(rsdp + 24);
        const uint32_t xsdt_len = apic_platform_acpi_table(xsdt, ACPI_SIG('X', 'S', 'D', 'T'), 36);

        if (xsdt_len && apic_platform_mp_writable(xsdt, xsdt_len)) {
            for (uint32_t i = 36; (i + 8) <= xsdt_len; i += 8)
                if ((mem_readl_phys(xsdt + i) == old) && !mem_readl_phys(xsdt + i + 4))
                    apic_platform_acpi_w32(xsdt + i, dst);
            *apic_platform_mp_at(xsdt + 9) = 0x00;
            *apic_platform_mp_at(xsdt + 9) = (uint8_t) (0x00 - apic_platform_mp_checksum(xsdt, xsdt_len));
        }
    }
    always_log("ACPI: the BIOS's MADT (APIC at %08x) lacked %i of the MP table's processors: a copy with them at "
               "%08x (%u bytes)\n", old, nadd, dst, m);
    apic_platform_acpi_add_ssdt(platform, rsdp, dst);
}

static int
apic_platform_acpi_add_madt(apic_platform_t *platform, uint32_t rsdp)
{
    const uint32_t rsdt     = mem_readl_phys(rsdp + 16);
    const uint32_t rsdt_len = apic_platform_acpi_table(rsdt, ACPI_SIG('R', 'S', 'D', 'T'), 36);
    const uint32_t fps      = platform->mp_fps;
    uint32_t       pcmp;
    uint32_t       facp     = 0;
    uint32_t       dsdt     = 0;
    uint32_t       dsdt_len = 0;
    uint16_t       sci      = 0xffff;
    uint8_t        madt[ACPI_MADT_MAX];
    uint32_t       m;
    uint8_t        proc_id[CPU_SMP_MAX + 2];
    uint8_t        proc_apic[CPU_SMP_MAX + 2];
    int            nproc   = 0;
    int            sci_iso = 0;
    uint32_t       obj[ACPI_MAX_PROC_OBJ];
    int            nobj    = 0;
    uint32_t       dst;
    uint32_t       new_rsdt;

    if (!rsdt_len)
        return 0; /* not built yet, or not whole */
    /* (An ACPI 2.0 BIOS, with an XSDT, gives its own MADT: only the RSDT is
       looked at.) */
    for (uint32_t i = 36; (i + 4) <= rsdt_len; i += 4) {
        const uint32_t t = mem_readl_phys(rsdt + i);

        if (mem_readl_phys(t) == ACPI_SIG('A', 'P', 'I', 'C')) {
            if (t != platform->acpi_madt)
                apic_platform_acpi_extend_madt(platform, rsdp, rsdt, rsdt_len, t);
            return 1;
        }
        if (apic_platform_acpi_table(t, ACPI_SIG('F', 'A', 'C', 'P'), 116))
            facp = t;
    }
    if (!facp)
        return 0;
    sci      = mem_readw_phys(facp + 46);
    dsdt     = mem_readl_phys(facp + 40);
    dsdt_len = apic_platform_acpi_table(dsdt, ACPI_SIG('D', 'S', 'D', 'T'), 36);
    if (!dsdt_len)
        return 0;

    if (!fps || !(pcmp = mem_readl_phys(fps + 4)) || !apic_platform_mp_pcmp_present(pcmp))
        return 1; /* a default configuration, or no table: nothing to make it from */

    /* The DSDT's Processor objects; IDs used twice made unique. */
    nobj = apic_platform_acpi_proc_objects(dsdt, dsdt_len, obj, ACPI_MAX_PROC_OBJ);
    if (nobj > 1) {
        uint8_t used[256] = { 0 };
        int     changed   = 0;
        uint8_t next      = 0;

        for (int i = 0; i < nobj; i++)
            if (mem_readb_phys(dsdt + obj[i]) >= next)
                next = mem_readb_phys(dsdt + obj[i]) + 1;
        for (int i = 0; i < nobj; i++) {
            const uint8_t id = mem_readb_phys(dsdt + obj[i]);

            if (used[id] && apic_platform_mp_writable(dsdt + obj[i], 1)) {
                *apic_platform_mp_at(dsdt + obj[i]) = next;
                always_log("ACPI: DSDT Processor object %i had ID %u, used before: now %u\n", i, id, next);
                used[next++] = 1;
                changed      = 1;
            } else
                used[id] = 1;
        }
        if (changed) {
            *apic_platform_mp_at(dsdt + 9) = 0x00;
            *apic_platform_mp_at(dsdt + 9) = (uint8_t) (0x00 - apic_platform_mp_checksum(dsdt, dsdt_len));
        }
    }

    /* The MP table's processors, the boot processor first. */
    {
        const uint16_t count = mem_readw_phys(pcmp + 34);

        for (int bsp_pass = 1; bsp_pass >= 0; bsp_pass--) {
            uint32_t e = pcmp + 44;

            for (uint16_t i = 0; i < count; i++) {
                const uint8_t t = mem_readb_phys(e);

                if (t == 0) {
                    const uint8_t flags = mem_readb_phys(e + 3);

                    if ((flags & 1) && (!!(flags & 2) == bsp_pass) && (nproc < CPU_SMP_MAX)) {
                        proc_apic[nproc] = mem_readb_phys(e + 1);
                        proc_id[nproc]   = (nproc < nobj) ? mem_readb_phys(dsdt + obj[nproc]) :
                                           (uint8_t) (((nobj > 0) ? mem_readb_phys(dsdt + obj[nobj - 1]) : 0) + 1 + nproc - nobj);
                        nproc++;
                    }
                    e += 20;
                } else if (t <= 4)
                    e += 8;
                else
                    break;
            }
        }
    }
    if (nproc < 2)
        return 1;

    /* The MADT (ACPI 1.0 5.2.8): header, local APIC address, PCAT_COMPAT. */
    memset(madt, 0, sizeof(madt));
    memcpy(madt, "APIC", 4);
    madt[8] = 1;
    for (int i = 0; i < 6; i++)
        madt[10 + i] = mem_readb_phys(rsdt + 10 + i);
    memcpy(madt + 16, "BEIGEMAD", 8);
    madt[24] = 1;
    memcpy(madt + 28, "BEIG", 4);
    madt[32] = 1;
    {
        const uint32_t lapic = mem_readl_phys(pcmp + 36);

        for (int i = 0; i < 4; i++)
            madt[36 + i] = (uint8_t) (lapic >> (8 * i));
    }
    madt[40] = 1;
    m        = 44;
    for (int i = 0; i < nproc; i++) {
        madt[m]     = 0;
        madt[m + 1] = 8;
        madt[m + 2] = proc_id[i];
        madt[m + 3] = proc_apic[i];
        madt[m + 4] = 1; /* enabled */
        m += 8;
    }

    {
        const uint16_t count = mem_readw_phys(pcmp + 34);
        uint8_t        isa_bus[256] = { 0 };
        uint8_t        ioapic_ids[8];
        uint32_t       ioapic_gsi[8];
        int            nioapic = 0;
        uint32_t       gsi     = 0;
        uint8_t        iso_done[16] = { 0 };
        uint32_t       e;

        /* Buses named ISA or EISA; I/O APICs, each after the last one's
           24 inputs (16 for the ESC's). */
        e = pcmp + 44;
        for (uint16_t i = 0; i < count; i++) {
            const uint8_t t = mem_readb_phys(e);

            if (t == 1) {
                char name[7];

                for (int k = 0; k < 6; k++)
                    name[k] = (char) mem_readb_phys(e + 2 + k);
                name[6] = 0;
                if (!strncmp(name, "ISA", 3) || !strncmp(name, "EISA", 4))
                    isa_bus[mem_readb_phys(e + 1)] = 1;
            } else if ((t == 2) && (mem_readb_phys(e + 3) & 1) && (nioapic < 8) && ((m + 12) <= ACPI_MADT_MAX)) {
                const uint32_t addr = mem_readl_phys(e + 4);

                ioapic_ids[nioapic] = mem_readb_phys(e + 1);
                ioapic_gsi[nioapic] = gsi;
                madt[m]             = 1;
                madt[m + 1]         = 12;
                madt[m + 2]         = ioapic_ids[nioapic];
                for (int k = 0; k < 4; k++) {
                    madt[m + 4 + k] = (uint8_t) (addr >> (8 * k));
                    madt[m + 8 + k] = (uint8_t) (gsi >> (8 * k));
                }
                gsi += ((mem_readb_phys(e + 2) == 0x13) || (mem_readb_phys(e + 2) < 0x11)) ? 16 : 24;
                nioapic++;
                m += 12;
            }
            e += t ? 8 : 20;
        }

        /* ISA interrupts: overrides for those not wired to the input of
           their number with the bus's polarity and trigger; NMI inputs. */
        e = pcmp + 44;
        for (uint16_t i = 0; i < count; i++) {
            const uint8_t t = mem_readb_phys(e);

            if ((t == 3) && ((m + 10) <= ACPI_MADT_MAX)) {
                const uint8_t  type  = mem_readb_phys(e + 1);
                uint16_t       flags = mem_readw_phys(e + 2);
                const uint8_t  bus   = mem_readb_phys(e + 4);
                const uint8_t  irq   = mem_readb_phys(e + 5);
                const uint8_t  apic  = mem_readb_phys(e + 6);
                const uint8_t  intin = mem_readb_phys(e + 7);
                uint32_t       g     = 0xffffffff;

                for (int k = 0; k < nioapic; k++)
                    if ((ioapic_ids[k] == apic) || (apic == 0xff))
                        g = ioapic_gsi[k] + intin;
                if (g == 0xffffffff) {
                    e += 8;
                    continue;
                }
                if ((type == 0) && isa_bus[bus] && (irq < 16) && !iso_done[irq]) {
                    if ((irq == sci) && (((flags >> 2) & 3) != 3))
                        flags = 0x000d; /* the SCI: level, active high */
                    if ((g != irq) || flags) {
                        madt[m]     = 2;
                        madt[m + 1] = 10;
                        madt[m + 2] = 0; /* ISA */
                        madt[m + 3] = irq;
                        for (int k = 0; k < 4; k++)
                            madt[m + 4 + k] = (uint8_t) (g >> (8 * k));
                        madt[m + 8] = (uint8_t) flags;
                        madt[m + 9] = (uint8_t) (flags >> 8);
                        m += 10;
                        if (irq == sci)
                            sci_iso = 1;
                    }
                    iso_done[irq] = 1;
                } else if (type == 1) {
                    madt[m]     = 3;
                    madt[m + 1] = 8;
                    madt[m + 2] = (uint8_t) flags;
                    madt[m + 3] = (uint8_t) (flags >> 8);
                    for (int k = 0; k < 4; k++)
                        madt[m + 4 + k] = (uint8_t) (g >> (8 * k));
                    m += 8;
                }
            } else if ((t == 4) && (mem_readb_phys(e + 1) == 1) && ((m + 6) <= ACPI_MADT_MAX)) {
                const uint16_t flags = mem_readw_phys(e + 2);
                const uint8_t  dest  = mem_readb_phys(e + 6);
                uint8_t        id    = 0xff;

                for (int k = 0; k < nproc; k++)
                    if ((dest != 0xff) && (proc_apic[k] == dest))
                        id = proc_id[k];
                if ((dest == 0xff) || (id != 0xff)) {
                    madt[m]     = 4;
                    madt[m + 1] = 6;
                    madt[m + 2] = id;
                    madt[m + 3] = (uint8_t) flags;
                    madt[m + 4] = (uint8_t) (flags >> 8);
                    madt[m + 5] = mem_readb_phys(e + 7); /* LINT# */
                    m += 6;
                }
            }
            e += t ? 8 : 20;
        }
        if (!sci_iso && (sci < 16) && !iso_done[sci] && nioapic && ((m + 10) <= ACPI_MADT_MAX)) {
            madt[m]     = 2;
            madt[m + 1] = 10;
            madt[m + 3] = (uint8_t) sci;
            madt[m + 4] = (uint8_t) sci;
            madt[m + 8] = 0x0d;
            m += 10;
        }
    }
    madt[4] = (uint8_t) m;
    madt[5] = (uint8_t) (m >> 8);
    {
        uint8_t sum = 0;

        for (uint32_t i = 0; i < m; i++)
            sum += madt[i];
        madt[9] = (uint8_t) (0x00 - sum);
    }

    /* Where it goes: where the last one went, if this set's MADT was put
       there before a reset and it fits, else unused shadow RAM. */
    dst = 0;
    if (platform->acpi_madt && (m <= platform->acpi_madt_room) &&
        apic_platform_mp_writable(platform->acpi_madt, m) &&
        (mem_readl_phys(platform->acpi_madt) == ACPI_SIG('A', 'P', 'I', 'C')))
        dst = platform->acpi_madt;
    if (!dst)
        dst = apic_platform_acpi_room(m);
    if (!dst) {
        always_log("ACPI: no unused shadow RAM for a %u-byte MADT: the tables are left as they are\n", m);
        return 1;
    }

    /* The RSDT gets its address: in place where the four bytes after it are
       unused, else a copy with room, the RSDP pointing at it. */
    new_rsdt = rsdt;
    if (!apic_platform_mp_writable(rsdt, rsdt_len + 4) || !apic_platform_mp_lab_free(rsdt + rsdt_len, 4)) {
        new_rsdt = apic_platform_acpi_room(rsdt_len + 4 + 16);
        if (new_rsdt && ((new_rsdt + rsdt_len + 4 + 16) > dst) && (new_rsdt < (dst + m)))
            new_rsdt = 0; /* the MADT's own bytes: not yet written */
        if (!new_rsdt || !apic_platform_mp_writable(rsdp, 20)) {
            always_log("ACPI: no room for a longer RSDT: the tables are left as they are\n");
            return 1;
        }
        for (uint32_t i = 0; i < rsdt_len; i++)
            *apic_platform_mp_at(new_rsdt + i) = mem_readb_phys(rsdt + i);
    }
    for (uint32_t i = 0; i < m; i++)
        *apic_platform_mp_at(dst + i) = madt[i];
    platform->acpi_madt      = dst;
    platform->acpi_madt_room = (platform->acpi_madt_room > m) ? platform->acpi_madt_room : m;
    apic_platform_acpi_w32(new_rsdt + rsdt_len, dst);
    apic_platform_acpi_w32(new_rsdt + 4, rsdt_len + 4);
    *apic_platform_mp_at(new_rsdt + 9) = 0x00;
    *apic_platform_mp_at(new_rsdt + 9) = (uint8_t) (0x00 - apic_platform_mp_checksum(new_rsdt, rsdt_len + 4));
    if (new_rsdt != rsdt) {
        apic_platform_acpi_w32(rsdp + 16, new_rsdt);
        *apic_platform_mp_at(rsdp + 8) = 0x00;
        *apic_platform_mp_at(rsdp + 8) = (uint8_t) (0x00 - apic_platform_mp_checksum(rsdp, 20));
        if (mem_readb_phys(rsdp + 15) >= 2) {
            const uint32_t xlen = mem_readl_phys(rsdp + 20);

            if ((xlen >= 36) && (xlen <= 64)) {
                *apic_platform_mp_at(rsdp + 32) = 0x00;
                *apic_platform_mp_at(rsdp + 32) = (uint8_t) (0x00 - apic_platform_mp_checksum(rsdp, xlen));
            }
        }
    }
    always_log("ACPI: the BIOS's tables had no MADT: one made from the MP table at %08x (%u bytes, %i processors), "
               "RSDT %08x%s\n",
               dst, m, nproc, new_rsdt, (new_rsdt != rsdt) ? " (moved, RSDP updated)" : "");
    apic_platform_acpi_add_ssdt(platform, rsdp, dst);
    return 1;
}

/* Beige: from the I/O APIC's POST trigger, after the MP table's work: with
   two or more processors, the ACPI tables are looked for until they have
   been seen to -- at the 1st, 2nd, 4th, 8th... trigger after the MP table
   was found and every 4096th, so a board without ACPI tables, whose BIOS
   sends the trigger by the hundred thousand, pays for a few dozen searches
   (the S2DGE's had its tables at the first). */
void
apic_platform_acpi_post(apic_platform_t *platform)
{
    uint32_t rsdp;

    uint32_t n;

    if ((platform == NULL) || platform->acpi_done || (cpu_smp_count < 2) || !platform->mp_fps)
        return;
    n = ++platform->acpi_triggers;
    if ((n & (n - 1)) && (n & 4095))
        return;
    platform->acpi_scans++;
    rsdp = apic_platform_acpi_find_rsdp();
    if (rsdp && apic_platform_acpi_add_madt(platform, rsdp))
        platform->acpi_done = 1;
}

int
apic_platform_mp_table_post(apic_platform_t *platform, uint8_t val,
                            const apic_platform_mp_table_policy_t *policy)
{
    uint32_t fps;
    uint32_t pcmp;

    if ((platform == NULL) || (policy == NULL) || (val != policy->post_trigger))
        return 0;

    /* The table in plain memory, mapped as it was, and the same bytes. */
    if ((platform->mp_seen_fps_ptr != NULL) && (platform->mp_seen_pcmp_ptr != NULL) &&
        (platform->mp_seen_gen == mem_mapping_gen) &&
        !memcmp(platform->mp_seen_fps_ptr, platform->mp_seen, 16) &&
        !memcmp(platform->mp_seen_pcmp_ptr, platform->mp_seen + 16, platform->mp_seen_len))
        return 1;
    /* Gone, and still the same bytes where it was. */
    if ((platform->mp_gone_fps_ptr != NULL) && (platform->mp_gone_gen == mem_mapping_gen) &&
        !memcmp(platform->mp_gone_fps_ptr, platform->mp_gone_fps, 16) &&
        ((platform->mp_gone_pcmp_ptr == NULL) || !memcmp(platform->mp_gone_pcmp_ptr, platform->mp_gone_pcmp, 4)))
        return 1;

    if ((platform->mp_fps != 0) && (mem_readl_phys(platform->mp_fps) != APIC_MP_FP_SIGNATURE)) {
        /* Hidden (or never rebuilt) since last time, unless the table is
           now somewhere else: looked for once, then remembered as gone. */
        if (!apic_platform_mp_find_table(&fps, &pcmp)) {
            apic_platform_mp_gone(platform, platform->mp_fps, 0, 0);
            return 1;
        }
    } else if (platform->mp_fps != 0) {
        fps  = platform->mp_fps;
        pcmp = mem_readl_phys(fps + 4);
        if (!apic_platform_mp_pcmp_present(pcmp) && !((pcmp == 0) && mem_readb_phys(fps + 11))) {
            if (pcmp <= 0xfffffffc)
                apic_platform_mp_gone(platform, fps, pcmp, 1);
            return 1;
        }
    } else if (!apic_platform_mp_find_table(&fps, &pcmp))
        return 0;
    platform->mp_fps = fps;

    /* A default configuration (MP spec 1.1, 5): no table to fix, only the
       pointer to hide. */
    if (pcmp == 0) {
        if (!policy->expose_mp_tables && apic_platform_mp_writable(fps, 16)) {
            apic_platform_log(platform, "IOAPIC: Patching _MP_ [%08x], default configuration %u\n", fps,
                              mem_readb_phys(fps + 11));
            for (int k = 0; k < 4; k++)
                *apic_platform_mp_at(fps + k) = 0xff;
        }
        return 1;
    }

    /* A table in ROM or flash is read, not changed: fixing or hiding it
       would edit the chip's image (and a flash's saved file). */
    const int in_ram = apic_platform_mp_writable(fps, 16) &&
                       apic_platform_mp_writable(pcmp, apic_platform_mp_table_len(pcmp));

    if (apic_platform_mp_unchanged(platform, fps, pcmp)) {
        /* The mappings moved and the table did not: look through the new. */
        platform->mp_seen_fps_ptr  = mem_phys_ptr(fps, 16);
        platform->mp_seen_pcmp_ptr = mem_phys_ptr(pcmp, platform->mp_seen_len);
        platform->mp_seen_gen      = mem_mapping_gen;
        return 1;
    }

    /* Learning is for the I/O APIC's routing, which nothing uses with the
       APIC off. */
    if (platform->uniprocessor_apic)
        apic_platform_mp_learn_legacy_irq_routes(platform, pcmp, policy);
    if (in_ram)
        apic_platform_mp_fixup_processor_lapic_ids(platform, pcmp, policy);

    if ((policy->mp_table_logged != NULL) && !*policy->mp_table_logged) {
        apic_platform_log_mp_table(platform, fps, pcmp);
        *policy->mp_table_logged = 1;
    } else if ((policy->mp_table_skip_logged != NULL) && !*policy->mp_table_skip_logged) {
        apic_platform_log(platform, "IOAPIC: MP table already logged, suppressing repeated POST decode\n");
        *policy->mp_table_skip_logged = 1;
    }
    /* Beige: two processors need the table that lists them (cpu_smp.c). */
    if (policy->expose_mp_tables || (cpu_smp_count > 1)) {
        if (in_ram && (cpu_smp_count > 1)) {
            pcmp = apic_platform_mp_lab_add_cpus(fps, pcmp);
            cpu_smp_lab_open(); /* the table lists them all now */
        }
        if ((policy->mp_table_skip_logged != NULL) && !*policy->mp_table_skip_logged)
            apic_platform_log(platform, "IOAPIC: Leaving _MP_ [%08x] and PCMP [%08x] tables visible\n", fps, pcmp);
        apic_platform_mp_remember(platform, fps, pcmp);
        return 1;
    }

    /* Hide MP tables after optional logging by corrupting signatures, not
       contents. A table in ROM stays visible, and is remembered as the
       exposed one is, so the next trigger finds it unchanged. */
    if (!in_ram) {
        apic_platform_mp_remember(platform, fps, pcmp);
        return 1;
    }
    apic_platform_log(platform, "IOAPIC: Patching _MP_ [%08x] and PCMP [%08x] tables\n", fps, pcmp);
    for (int k = 0; k < 4; k++) {
        *apic_platform_mp_at(fps + k)  = 0xff;
        *apic_platform_mp_at(pcmp + k) = 0xff;
    }
    return 1;
}

int
apic_platform_ioapic_select_targets(apic_platform_t *platform, uint8_t dest,
                                    int logical,
                                    lapic_target_info_t *targets)
{
    return local_apic_select_interruptible_targets(platform->lapic, dest, logical,
                                                   APIC_IOAPIC_PHYS_BROADCAST_4BIT,
                                                   0, targets);
}

apic_bus_result_t
apic_platform_ioapic_deliver(apic_platform_t *platform, const lapic_target_info_t *targets,
                             uint8_t *lowest_priority_next,
                             const apic_bus_message_t *message)
{
    /* LAPIC core applies arbitration; IOAPIC keeps the tie cursor storage. */
    if ((message != NULL) && (message->delivery == APIC_BUS_DELIVERY_LOWEST))
        return local_apic_targets_accept_lowest_priority(platform->lapic, targets,
                                                         lowest_priority_next,
                                                         0,
                                                         message);

    return local_apic_targets_accept_fixed(platform->lapic, targets, message);
}

int
apic_platform_ioapic_deliver_init(apic_platform_t *platform,
                                  const lapic_target_info_t *targets)
{
    /* "INIT is always treated as an edge triggered interrupt, even if
       programmed otherwise" (82093AA, delivery mode 101): no de-assert. */
    return local_apic_targets_deliver_init(platform->lapic, targets);
}

int
apic_platform_ioapic_mark_extint(apic_platform_t *platform,
                                 const lapic_target_info_t *targets,
                                 uint8_t pin)
{
    return local_apic_targets_mark_extint(platform->lapic, targets, pin);
}

uint8_t
apic_platform_current_lapic_id(apic_platform_t *platform)
{
    return local_apic_current_id(platform->lapic);
}

void
apic_platform_ioapic_bus_message_complete(apic_platform_t *platform,
                                          uint8_t *ioapic_arb_id)
{
    local_apic_arbitration_rotate_with_ioapic(platform->lapic, ioapic_arb_id);
}
