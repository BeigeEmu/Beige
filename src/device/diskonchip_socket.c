/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          A socket with a DiskOnChip as the settings have it.
 *
 * Authors: Nathan Lewis
 *
 *          Copyright 2026 Nathan Lewis.
 */
#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <beige/beige.h>
#include <beige/device.h>
#include <beige/mem.h>
#include <beige/path.h>
#include <beige/plat.h>
#include <beige/diskonchip.h>
#include <beige/diskonchip_socket.h>

/* The kinds of DiskOnChip, as DOC_ASIC_x. */
static const char *const doc_socket_kinds[] = {
    "DiskOnChip 2000 of the older kind",
    "DiskOnChip Millennium",
    "DiskOnChip 2000 of the later kind"
};

/* The warnings that there have been. */
static struct doc_warning_t {
    struct doc_warning_t *next;
    char                  text[];
} *doc_socket_warnings = NULL;

void
doc_socket_warning(const char *fmt, ...)
{
    struct doc_warning_t *entry;
    char                  text[4096];
    va_list               ap;

    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);

    for (entry = doc_socket_warnings; entry != NULL; entry = entry->next) {
        if (!strcmp(entry->text, text))
            return;
    }

    entry = (struct doc_warning_t *) malloc(sizeof(struct doc_warning_t) + strlen(text) + 1);
    if (entry != NULL) {
        strcpy(entry->text, text);
        entry->next         = doc_socket_warnings;
        doc_socket_warnings = entry;
    }

    warning("DiskOnChip: %s\n", text);
}

int
doc_socket_firmware_fits(int num, const char *firmware)
{
    const doc_model_t         *model = doc_get_model(num);
    const doc_firmware_info_t *info  = doc_get_firmware(firmware);

    return (model == NULL) || (info == NULL) || doc_takes_version(model, info->version);
}

/* Not in the nvr directory, whose files are not expected to be disks. Returns 0 if
   the path is too long. */
static int
doc_socket_path(char *path, size_t size, const char *image)
{
    const char *dir = path_abs((char *) image) ? "" : usr_path;
    size_t      len = strlen(dir);
    const char *sep = (len && (dir[len - 1] != '/') && (dir[len - 1] != '\\')) ? "/" : "";
    int         ret = snprintf(path, size, "%s%s%s", dir, sep, image);

    return (ret >= 0) && ((size_t) ret < size);
}

int
doc_socket_model_of_image(const char *image)
{
    const doc_model_t *model = NULL;
    char               path[2048];

    if ((image[0] != '\0') && doc_socket_path(path, sizeof(path), image))
        model = doc_identify(path);

    return (model != NULL) ? model->id : -1;
}

int
doc_socket_image_fits(int num, const char *image)
{
    doc_candidates_t models;
    char             path[2048];

    if (image[0] == '\0')
        return 1;
    if (!doc_socket_path(path, sizeof(path), image))
        return 0;
    if (!plat_file_check(path))
        return 1;

    models = doc_image_models(path);
    for (int i = 0; i < models.num; i++) {
        if (models.model[i]->id == num)
            return 1;
    }

    return 0;
}

doc_t *
doc_socket_open(const device_t *info, int num, const char *suffix, const char *file)
{
    const doc_model_t *model;
    const char        *firmware;
    const char        *firmware_name;
    const char        *image;
    doc_t             *doc;
    char               name[64];
    char               path[2048];
    int                made = DOC_MAKE_NO_FIRMWARE;
    int                asic;
    int                err;

    if (num == 0)
        return NULL;

    /* From a version that has more of them, perhaps. */
    model = doc_get_model(num);
    if (model == NULL) {
        doc_socket_warning("model %i is not known. The socket is left empty.", num);
        return NULL;
    }

    /* The settings do not offer these. */
    if (model->package != DOC_PACKAGE_DIP) {
        doc_socket_warning("a %s does not fit in a socket. The socket is left empty.", model->name);
        return NULL;
    }

    snprintf(name, sizeof(name), DOC_SOCKET_IMAGE_NAME "%s", suffix);
    image = device_get_config_string(name);
    if (image[0] == '\0') {
        snprintf(name, sizeof(name), "%s_%s.img", file, model->internal_name);
        image = name;
    }
    if (!doc_socket_path(path, sizeof(path), image)) {
        doc_socket_warning("the path of the image %s is too long. The socket is left empty.", image);
        return NULL;
    }

    if (!doc_has_boot_code(model)) {
        doc_socket_warning("a %s needs its boot code, %s. The socket is left empty.", model->name, DOC_BOOT_ROM_FILE);
        return NULL;
    }

    /* This does nothing to a chip that exists. "None" is an empty name, and there
       is no file for a firmware that is not known: device_get_bios_file() has the
       default one for that, and the chip would keep it. */
    snprintf(name, sizeof(name), DOC_SOCKET_FIRMWARE_NAME "%s", suffix);
    firmware_name = device_get_config_bios(name);
    firmware      = NULL;
    if (!strcmp(firmware_name, "none") || (doc_get_firmware(firmware_name) != NULL))
        firmware = device_get_bios_file(info, firmware_name, 0);
    if (firmware != NULL)
        made = doc_make(model, path, (firmware[0] != '\0') ? firmware : NULL);
    else
        firmware = firmware_name;
    err = errno;

    doc = doc_open(model, path);
    if (doc != NULL) {
        asic = doc_firmware_asic(path);
        if ((asic >= 0) && (asic != model->asic))
            doc_socket_warning("the firmware in %s is for a %s, and the socket has a %s. It will not start.", path,
                               doc_socket_kinds[asic], model->name);
        return doc;
    }

    /* Why there is no new one, unless there is something in its place. An erased
       chip instead would stay one when the firmware is there. */
    if (plat_file_check(path) || ((made == DOC_MAKE_FAILED) && (err == EEXIST)))
        doc_socket_warning("%s cannot be used. The socket is left empty.", path);
    else if (made == DOC_MAKE_NO_FIRMWARE)
        doc_socket_warning("a new chip needs its firmware, %s. The socket is left empty.", firmware);
    else if (made == DOC_MAKE_BAD_FIRMWARE)
        doc_socket_warning("%s is not a firmware for a new chip. The socket is left empty.", firmware);
    else if (made == DOC_MAKE_OLD_FIRMWARE)
        doc_socket_warning("the firmware %s is too old for a %s. The socket is left empty.", firmware, model->name);
    else
        doc_socket_warning("%s cannot be made: %s. The socket is left empty.", path, strerror(err));

    return NULL;
}

static uint8_t
doc_socket_read(uint32_t addr, void *priv)
{
    return doc_read((doc_t *) priv, addr);
}

/* Reads have effects, so their order matters. */
static uint16_t
doc_socket_readw(uint32_t addr, void *priv)
{
    uint16_t ret = doc_read((doc_t *) priv, addr);

    ret |= doc_read((doc_t *) priv, addr + 1) << 8;

    return ret;
}

static uint32_t
doc_socket_readl(uint32_t addr, void *priv)
{
    uint32_t ret = doc_socket_readw(addr, priv);

    ret |= (uint32_t) doc_socket_readw(addr + 2, priv) << 16;

    return ret;
}

static void
doc_socket_write(uint32_t addr, uint8_t val, void *priv)
{
    doc_write((doc_t *) priv, addr, val);
}

void
doc_socket_map(doc_t *doc, mem_mapping_t *mapping, uint32_t base, uint32_t size, uint32_t flags)
{
    mem_mapping_add(mapping, base, size,
                    doc_socket_read, doc_socket_readw, doc_socket_readl,
                    doc_socket_write, NULL, NULL,
                    NULL, MEM_MAPPING_EXTERNAL | MEM_MAPPING_ROM_WS | flags, doc);
}
