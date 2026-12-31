/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The settings of a socket for a DiskOnChip, for the cards and
 *          boards that have one.
 *
 * Authors: Nathan Lewis
 *
 *          Copyright 2026 Nathan Lewis.
 */
#ifndef EMU_DISKONCHIP_SOCKET_H
#define EMU_DISKONCHIP_SOCKET_H

/* The firmware of a new chip as choices in the settings. From then on it is in the
   image, together with the disk. The settings only have those whose files are
   there, and none at all last. */
#define DOC_SOCKET_FIRMWARE_ROW(title, id, bytes, file, version, cpu, phoenix) \
    {                                                                          \
        .name          = title,                                                \
        .internal_name = id,                                                   \
        .bios_type     = BIOS_NORMAL,                                          \
        .files_no      = 1,                                                    \
        .local         = 0,                                                    \
        .size          = bytes,                                                \
        .files         = { DOC_ROM_DIR file }                                  \
    },

#define DOC_SOCKET_FIRMWARE                        \
    {                                              \
        DOC_FIRMWARE_LIST(DOC_SOCKET_FIRMWARE_ROW) \
        {                                          \
            .name          = "None (erased)",      \
            .internal_name = "none",               \
            .bios_type     = BIOS_NORMAL,          \
            .files_no      = -1,                   \
            .local         = 0,                    \
            .size          = 0,                    \
            .files         = { "" }                \
        },                                         \
        { .files_no = 0 }                          \
    }

/* The choices for what is in a socket: something else as 0, or the number of a
   model. Only DIPs fit, so the models in other packages are left out. */
#define DOC_SOCKET_MODEL_DIP(text, num)  { .description = text, .value = num },
#define DOC_SOCKET_MODEL_TSOP(text, num)
#define DOC_SOCKET_MODEL_ROW(title, id, num, part_number, size, package, asic, chips, part, version, boot) \
    DOC_SOCKET_MODEL_##package(title, num)
#define DOC_SOCKET_MODELS(other)               \
    {                                          \
        { .description = other, .value = 0 },  \
        DOC_MODEL_LIST(DOC_SOCKET_MODEL_ROW)   \
        { .description = "" }                  \
    }

/* The names of the settings below, without the suffix for the socket. */
#define DOC_SOCKET_FIRMWARE_NAME "doc_firmware"
#define DOC_SOCKET_IMAGE_NAME    "doc_image"

/* The settings that a socket needs for a DiskOnChip, after the one for its model. */
#define DOC_SOCKET_FILES(suffix)                                           \
    {                                                                      \
        .name           = DOC_SOCKET_FIRMWARE_NAME suffix,                 \
        .description    = "Initial firmware",                              \
        .type           = CONFIG_BIOS,                                     \
        .default_string = "v42_8086",                                      \
        .default_int    = 0,                                               \
        .file_filter    = NULL,                                            \
        .spinner        = { 0 },                                           \
        .selection      = { { 0 } },                                       \
        .bios           = DOC_SOCKET_FIRMWARE,                             \
        .bios_fits      = doc_socket_firmware_fits                         \
    },                                                                     \
    {                                                                      \
        .name           = DOC_SOCKET_IMAGE_NAME suffix,                    \
        .description    = "Image file",                                    \
        .type           = CONFIG_FNAME,                                    \
        .default_string = "",                                              \
        .default_int    = 0,                                               \
        .file_filter    = "DiskOnChip images (*.img)|*.img",               \
        .spinner        = { 0 },                                           \
        .selection      = { { 0 } },                                       \
        .bios           = { { 0 } },                                       \
        .value_of_file  = doc_socket_model_of_image,                       \
        .file_fits      = doc_socket_image_fits                            \
    }

/* All settings of a socket that is only for a DiskOnChip, and empty by default. They
   are on a page of their own. */
#define DOC_SOCKET_CONFIG(title)                                   \
    {                                                              \
        .name           = "",                                      \
        .description    = title,                                   \
        .type           = CONFIG_ADVANCED                          \
    },                                                             \
    {                                                              \
        .name           = "doc_model",                             \
        .description    = "Model",                                 \
        .type           = CONFIG_SELECTION | CONFIG_GROUP_SWITCH,  \
        .default_string = NULL,                                    \
        .default_int    = 0,                                       \
        .file_filter    = NULL,                                    \
        .spinner        = { 0 },                                   \
        .selection      = DOC_SOCKET_MODELS("None"),               \
        .bios           = { { 0 } }                                \
    },                                                             \
    DOC_SOCKET_FILES("")

#ifdef __cplusplus
extern "C" {
#endif

struct _mem_mapping_;

/* Puts the chip with this number together, with the settings of the socket with
   this suffix, and makes a new one if its image is not there. Without a name for
   that, it is in the machine's own directory, and has the name of the file given
   here with the model after it. Returns NULL for an empty socket: if the number
   is 0, or, with a warning, if there is no such model, it is not a DIP, or its files
   are no use. */
extern doc_t *doc_socket_open(const device_t *info, int model, const char *suffix, const char *file);

/* If a new chip with this number can have the firmware with this internal name,
   for the lists in the settings. An erased chip is always possible. */
extern int doc_socket_firmware_fits(int model, const char *firmware);

/* The number of the model that this image is of, for the settings, or -1. */
extern int doc_socket_model_of_image(const char *image);

/* If the model with this number can have this image, also if there is none yet. */
extern int doc_socket_image_fits(int model, const char *image);

/* A warning, unless there was the same one before: a machine can reset over and
   over. */
extern void doc_socket_warning(const char *fmt, ...);

/* Adds a mapping of the chip, for a block that starts with its window. */
extern void doc_socket_map(doc_t *doc, struct _mem_mapping_ *mapping, uint32_t base, uint32_t size, uint32_t flags);

#ifdef __cplusplus
}
#endif

#endif /* EMU_DISKONCHIP_SOCKET_H */
