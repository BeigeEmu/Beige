/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          bios_id: chipset families.  A BIOS ID names its chipset in the
 *          vendor's own shorthand (Award "i440BX-W977", "694X-686A",
 *          "ALADDIN5", AMI "ACER1217", Intel code names "NEPTUNE-P/I"); this
 *          maps it to the chipset names of Beige's machine table ("Intel
 *          440BX", "VIA Apollo Pro 133A", "ALi ALADDiN V"), and finds the
 *          chipset from part numbers in the image when the ID says nothing.
 */
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bios_id.h"

/* Patterns are matched against the name in upper case with everything but
   letters and digits removed ("i440BX-W977" -> "I440BXW977"), first hit wins,
   so the more specific ones come first.  A family may be several machine
   chipsets, '|'-separated, when the shorthand does not tell them apart. */
static const struct {
    const char *pat;
    const char *family;
} id_map[] = {
    /* Intel */
    { "440BX", "Intel 440BX" },
    { "443BX", "Intel 440BX" },
    { "440ZX", "Intel 440ZX" },
    { "443ZX", "Intel 440ZX" },
    { "440LX", "Intel 440LX" },
    { "443LX", "Intel 440LX" },
    { "440EX", "Intel 440EX" },
    { "443EX", "Intel 440EX" },
    { "440GX", "Intel 440GX" },
    { "443GX", "Intel 440GX" },
    { "440FX", "Intel 440FX" },
    { "441FX", "Intel 440FX" },
    { "NATOMA", "Intel 440FX" },
    { "450GX", "Intel 450GX" },
    { "450KX", "Intel 450KX" },
    { "ORION", "Intel 450KX|Intel 450GX" },
    { "430TX", "Intel 430TX" },
    { "439TX", "Intel 430TX" },
    { "430HX", "Intel 430HX" },
    { "439HX", "Intel 430HX" },
    { "430VX", "Intel 430VX" },
    { "437VX", "Intel 430VX" },
    { "430FX", "Intel 430FX" },
    { "437FX", "Intel 430FX" },
    { "TRITONII", "Intel 430HX|Intel 430VX" },
    { "TRITON", "Intel 430FX" },
    { "430NX", "Intel 430NX" },
    { "434NX", "Intel 430NX" },
    { "NEPTUNE", "Intel 430NX" },
    { "430LX", "Intel 430LX" },
    { "434LX", "Intel 430LX" },
    { "MERCURY", "Intel 430LX" },
    { "PCI82430", "Intel 430LX|Intel 430NX" },
    { "420EX", "Intel 420EX" },
    { "425EX", "Intel 420EX" },
    { "ARIES", "Intel 420EX" },
    { "SATURNII", "Intel 420ZX" },
    { "420ZX", "Intel 420ZX" },
    { "420TX", "Intel 420TX" },
    { "SATURN", "Intel 420TX|Intel 420ZX" },
    { "PCI82420", "Intel 420TX|Intel 420ZX" },
    { "82424", "Intel 420TX|Intel 420ZX" },
    { "815EP", "Intel 815EP" },
    { "815E", "Intel 815E" },
    { "I815", "Intel 815E|Intel 815EP" },
    { "82815", "Intel 815E|Intel 815EP" },
    { "I845", "Intel 845" },
    { "82845", "Intel 845" },
    { "82335", "Intel 82335" },
    { "I386SL", "Intel 386SL" },
    /* VIA */
    { "694X", "VIA Apollo Pro 133A" },
    { "694T", "VIA Apollo Pro 133A" },
    { "VT82C694", "VIA Apollo Pro 133A" },
    { "693A", "VIA Apollo Pro 133" },
    { "VT82C693", "VIA Apollo Pro" },
    { "693", "VIA Apollo Pro" },
    { "692", "VIA Apollo Pro" },
    { "691", "VIA Apollo Pro" },
    { "598MVP", "VIA Apollo MVP3" },
    { "MVP3", "VIA Apollo MVP3" },
    { "VT82C598", "VIA Apollo MVP3" },
    { "VP3", "VIA Apollo VP3" },
    { "VT82C597", "VIA Apollo VP3" },
    { "580VPX", "VIA Apollo VPX" },
    { "VPX", "VIA Apollo VPX" },
    { "VT82C585", "VIA Apollo VPX" },
    { "VT496G", "VIA VT82C496G" },
    { "82C496", "VIA VT82C496G" },
    { "VT495", "VIA VT82C495" },
    { "82C495", "VIA VT82C495" },
    /* SiS */
    { "SIS4960", "SiS 496" },
    { "SIS496", "SiS 496" },
    { "85C496", "SiS 496" },
    { "SIS5597", "SiS 5597/5598" },
    { "SIS5598", "SiS 5597/5598" },
    { "SIS5591", "SiS 5591" },
    { "SIS5581", "SiS 5581" },
    { "SIS5582", "SiS 5581" },
    { "SIS5571", "SiS 5571" },
    { "SIS5511", "SiS 5511" },
    { "SIS5501", "SiS 5501" },
    { "SIS5600", "SiS (5)600" },
    { "SIS600", "SiS (5)600" },
    { "SIS620", "SiS 620" },
    { "SIS530", "SiS 530" },
    { "SIS501", "SiS 501" },
    { "SIS85C471", "SiS 471" },
    { "SIS471", "SiS 471" },
    { "SIS461", "SiS 461" },
    { "SIS460", "SiS 460" },
    { "SIS411", "SiS 411" },
    { "SIS401", "SiS 401" },
    { "SIS310", "SiS 310" },
    /* ALi / Acer Labs */
    { "ALADDINPROII", "ALi ALADDiN-PRO II" },
    { "ALADDINPRO", "ALi ALADDiN-PRO II" },
    { "M1621", "ALi ALADDiN-PRO II" },
    { "ALADDIN5", "ALi ALADDiN V" },
    { "ALADDINV", "ALi ALADDiN V" },
    { "ALI154", "ALi ALADDiN V" },
    { "M1541", "ALi ALADDiN V" },
    { "ALADDIN4", "ALi ALADDiN IV+" },
    { "ALADDINIV", "ALi ALADDiN IV+" },
    { "M1531", "ALi ALADDiN IV+" },
    { "1429G", "ALi M1429G" },
    { "1429", "ALi M1429|ALi M1429G" },
    { "1487", "ALi M1489" },
    { "1489", "ALi M1489" },
    { "ACER1217", "ALi M1217" },
    { "M1217", "ALi M1217" },
    { "M6117", "ALi M6117" },
    /* OPTi */
    { "VIPER", "OPTi Viper" },
    { "802G", "OPTi 895/802G" },
    { "82C895", "OPTi 895/802G" },
    { "OPTI597", "OPTi 597" },
    { "OPTI571", "OPTi 571" },
    { "OP571", "OPTi 571" },
    { "OPTI547", "OPTi 547" },
    { "OPTI596", "OPTi 547" },
    { "OPTI499", "OPTi 499" },
    { "OPTI498", "OPTi 498" },
    { "495SLC", "OPTi 495SLC" },
    { "495SX", "OPTi 495SX" },
    { "OPTI493", "OPTi 493" },
    { "OPTI481", "OPTi 481" },
    { "OPTI391", "OPTi 391" },
    { "82C291", "OPTi 291" },
    { "OPTI291", "OPTi 291" },
    { "OPTI283", "OPTi 283" },
    /* UMC */
    { "UMC881", "UMC UM8881" },
    { "UM8881", "UMC UM8881" },
    { "UM8890", "UMC UM8890BF" },
    /* Chips and Technologies */
    { "NEATSX", "C&T CS8281 NEATsx" },
    { "CS8281", "C&T CS8281 NEATsx" },
    { "NEAT", "C&T CS8221 NEAT" },
    { "CS8221", "C&T CS8221 NEAT" },
    { "SCAT", "C&T 82C235 SCAT" },
    { "82C235", "C&T 82C235 SCAT" },
    /* Headland */
    { "HT18", "Headland HT18" },
    { "GC103", "Headland GC103" },
    { "GC100", "Headland GC100A" },
    /* VLSI */
    { "SCAMP", "VLSI SCAMP" },
    { "WILDCAT", "VLSI Wildcat" },
    { "VLSI590", "VLSI Wildcat" },
    { "SUPERCORE", "VLSI SuperCore" },
    { "VL82C486", "VLSI VL82C486" },
    { "VL82C480", "VLSI VL82C480" },
    { "VL82C481", "VLSI VL82C481" },
    /* others */
    { "CTQ", "Contaq 82C596|Contaq 82C597" },
    { "82C596", "Contaq 82C596" },
    { "82C597", "Contaq 82C597" },
    { "IMS884", "IMS 8848" },
    { "CX5530", "Cyrix MediaGX MMX/Cx5530" },
    { "MEDIAGX", "Cyrix MediaGX MMX/Cx5530" },
    { "GXM", "Cyrix MediaGX MMX/Cx5530" },
    { "STPCATLAS", "STPC Atlas" },
    { "STPCCLIENT", "STPC Client" },
    { "STPCELITE", "STPC Elite" },
    { "STPCCONSUMER", "STPC Consumer-II" },
    { "STPC", "STPC Consumer-II|STPC Elite|STPC Client|STPC Atlas" },
    { "SLC90E66", "SMSC VictoryBX-66" },
    { "VICTORY", "SMSC VictoryBX-66" },
    { "SYMP", "Symphony SL82C460 Haydn II" },
    { "SL82C46", "Symphony SL82C460 Haydn II" },
    { "ACC2168", "ACC 2168" },
    { "UT85C50", "UTRON UT85C50X" },
    { "WD76C10", "WD76C10" },
    { "POACH", "ZyMOS POACH" },
};

static void
squash(const char *in, char *out, int max)
{
    int n = 0;

    for (; *in && (n < max - 1); in++) {
        if (isalnum((uint8_t) *in))
            out[n++] = (char) toupper((uint8_t) *in);
    }
    out[n] = 0;
}

const char *
bid_chipset_family(const char *name, char *out, int max)
{
    char s[128];

    out[0] = 0;
    if ((name == NULL) || !name[0])
        return out;
    squash(name, s, sizeof(s));

    /* "SiS-5511-5513", "SiS-501-503-P/I": SiS followed by its part number. */
    if (!strncmp(s, "SIS", 3) && isdigit((uint8_t) s[3])) {
        char sis[16];
        int  n = 0;
        for (const char *p = s + 3; isdigit((uint8_t) *p) && (n < 4); p++)
            sis[n++] = *p;
        sis[n] = 0;
        char probe[24];
        snprintf(probe, sizeof(probe), "SIS%s", sis);
        for (size_t i = 0; i < sizeof(id_map) / sizeof(id_map[0]); i++) {
            if (id_map[i].family[0] && !strcmp(id_map[i].pat, probe)) {
                snprintf(out, max, "%s", id_map[i].family);
                return out;
            }
        }
    }

    for (size_t i = 0; i < sizeof(id_map) / sizeof(id_map[0]); i++) {
        if (id_map[i].family[0] && strstr(s, id_map[i].pat)) {
            snprintf(out, max, "%s", id_map[i].family);
            return out;
        }
    }
    return out;
}

/* Part numbers and names that, found as text in an image or one of its
   modules, say which chipset the BIOS was built for.  Only northbridge
   (system controller) parts: southbridges and Super I/Os go with several. */
static const struct {
    const char *text;
    const char *family;
} part_map[] = {
    { "82443BX", "Intel 440BX" },
    { "82443ZX", "Intel 440ZX" },
    { "82443LX", "Intel 440LX" },
    { "82443EX", "Intel 440EX" },
    { "82443GX", "Intel 440GX" },
    { "82441FX", "Intel 440FX" },
    { "82439TX", "Intel 430TX" },
    { "82439HX", "Intel 430HX" },
    { "82437VX", "Intel 430VX" },
    { "82437FX", "Intel 430FX" },
    { "82434NX", "Intel 430NX" },
    { "82434LX", "Intel 430LX" },
    { "82845", "Intel 845" },
    { "i845", "Intel 845" },
    { "I845", "Intel 845" },
    { "82815", "Intel 815E|Intel 815EP" },
    { "i815", "Intel 815E|Intel 815EP" },
    { "VT82C694", "VIA Apollo Pro 133A" },
    { "VT82C693A", "VIA Apollo Pro 133" },
    { "VT82C691", "VIA Apollo Pro" },
    { "VT82C598", "VIA Apollo MVP3" },
    { "VT82C597", "VIA Apollo VP3" },
    { "VT82C585", "VIA Apollo VPX" },
    { "SiS5591", "SiS 5591" },
    { "SiS5597", "SiS 5597/5598" },
    { "SiS5598", "SiS 5597/5598" },
    { "SiS5571", "SiS 5571" },
    { "SiS5581", "SiS 5581" },
    { "SiS5511", "SiS 5511" },
    { "SiS 530", "SiS 530" },
    { "SiS530", "SiS 530" },
    { "SiS620", "SiS 620" },
    { "M1541", "ALi ALADDiN V" },
    { "M1621", "ALi ALADDiN-PRO II" },
    /* AMI's boot block names the northbridge by Intel's name for it: PAC,
       the PCI/AGP Controller of the 440LX/BX/EX/ZX. */
    { "INTEL PAC BootBlock", "Intel 440BX|Intel 440LX|Intel 440ZX|Intel 440EX" },
};

static int
count_text(const uint8_t *buf, uint32_t size, const char *t)
{
    const size_t n = strlen(t);
    int          c = 0;

    for (uint32_t i = 0; i + n <= size; i++) {
        if ((buf[i] == (uint8_t) t[0]) && !memcmp(buf + i, t, n)) {
            /* Not inside a word ("Pi845x"); a digit before is fine: AMI's
               board strings run them together ("1I845000"). */
            if ((i > 0) && isalpha(buf[i - 1]))
                continue;
            c++;
        }
    }
    return c;
}

void
bid_chipset_from_parts(bid_info_t *info, const uint8_t *buf, uint32_t size, const char *where)
{
    (void) where;
    for (size_t i = 0; (i < sizeof(part_map) / sizeof(part_map[0])) && (i < BID_PARTS_MAX); i++)
        info->part_hits[i] += count_text(buf, size, part_map[i].text);
}

void
bid_chipset_finish(bid_info_t *info)
{
    char fam[96];

    if (info->chipset[0] && bid_chipset_family(info->chipset, fam, sizeof(fam))[0]) {
        snprintf(info->chipset_family, sizeof(info->chipset_family), "%s", fam);
        snprintf(info->chipset_from, sizeof(info->chipset_from), "BIOS ID");
        return;
    }
    if (!info->is_system)
        return;

    /* The family named most often; a tie between different families says nothing. */
    int best = -1, tie = 0;
    for (size_t i = 0; (i < sizeof(part_map) / sizeof(part_map[0])) && (i < BID_PARTS_MAX); i++) {
        if (!info->part_hits[i])
            continue;
        if ((best < 0) || (info->part_hits[i] > info->part_hits[best])) {
            best = (int) i;
            tie  = 0;
        } else if ((info->part_hits[i] == info->part_hits[best]) && strcmp(part_map[i].family, part_map[best].family))
            tie = 1;
    }
    if ((best >= 0) && !tie) {
        snprintf(info->chipset_family, sizeof(info->chipset_family), "%s", part_map[best].family);
        snprintf(info->chipset_from, sizeof(info->chipset_from), "text \"%s\"", part_map[best].text);
    }
}
