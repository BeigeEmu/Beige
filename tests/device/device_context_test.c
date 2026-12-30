/* Which device's settings the init of a device reads after it added others,
   whether those started or failed (device.c). */
#include "../../src/device.c"

#undef NDEBUG
#include <assert.h>

static char last_section[256];
static int  section_dummy;
static int  failures;

static const char *reads(void);

#define CHECK(when, want)                                                      \
    do {                                                                       \
        const char *got = reads();                                             \
        if (strcmp(got, want)) {                                               \
            printf("FAIL %s: settings of \"%s\", not \"%s\"\n", when, got, want); \
            failures++;                                                        \
        }                                                                      \
    } while (0)

/* The rest of the emulator, as far as adding a device reaches it. */
ini_t
config_get_ini(void)
{
    return NULL;
}

/* A section is its name. */
ini_section_t
ini_find_section(UNUSED(ini_t ini), const char *name)
{
    static char names[16][64];
    static int  next;
    char       *ret = names[next++ & 15];

    snprintf(ret, sizeof(names[0]), "%s", name);
    return ret;
}

int
ini_section_get_int(ini_section_t section, UNUSED(const char *name), int def)
{
    snprintf(last_section, sizeof(last_section), "%s", (const char *) section);
    return def;
}

/* device_set_context() looks for a renamed BIOS: these devices have none. */
ini_section_t
ini_find_or_create_section(ini_t ini, const char *name)
{
    return ini_find_section(ini, name);
}

char *
ini_section_get_string(UNUSED(ini_section_t section), UNUSED(const char *name), char *def)
{
    return def;
}

void
ini_section_set_string(UNUSED(ini_section_t section), UNUSED(const char *name), UNUSED(const char *val))
{
    abort();
}

void
pclog(UNUSED(const char *fmt), ...)
{
}

void
pclog_ex(UNUSED(const char *fmt), UNUSED(va_list ap))
{
}

void
warning(UNUSED(const char *fmt), ...)
{
    abort();
}

void
fatal(UNUSED(const char *fmt), ...)
{
    abort();
}

int
rom_present(UNUSED(const char *fn))
{
    return 1;
}

char *
plat_get_string(UNUSED(int id))
{
    return "";
}

int
ui_msgbox_header(UNUSED(int flags), UNUSED(char *header), UNUSED(char *message))
{
    return 0;
}

static const device_config_t option[] = {
    { .name = "option", .type = CONFIG_BINARY, .default_int = 1 },
    { .name = "", .type = CONFIG_END }
};

/* The section that "option" comes from for whoever asks now. */
static const char *
reads(void)
{
    last_section[0] = '\0';
    (void) device_get_config_int("option");
    return last_section;
}

static void *
fail_init(UNUSED(const device_t *info))
{
    assert(strstr(reads(), "Failing") == last_section);
    return NULL;
}

static void *
inner_init(UNUSED(const device_t *info))
{
    assert(!strcmp(reads(), "Inner"));
    return &section_dummy;
}

static const device_t failing = { .name = "Failing", .internal_name = "f", .init = fail_init, .config = option };
static const device_t inner   = { .name = "Inner", .internal_name = "i", .init = inner_init, .config = option };

static void *
middle_init(UNUSED(const device_t *info))
{
    assert(device_add(&inner) != NULL);
    CHECK("the middle one of three, after the inner one", "Middle");
    return &section_dummy;
}

static const device_t middle = { .name = "Middle", .internal_name = "m", .init = middle_init, .config = option };

static void *
with_failing_init(UNUSED(const device_t *info))
{
    assert(device_add(&failing) == NULL);
    CHECK("after one that failed", "Outer #2");
    return &section_dummy;
}

static void *
with_nested_init(UNUSED(const device_t *info))
{
    assert(device_add(&middle) != NULL);
    CHECK("after one that added another", "Outer");
    return &section_dummy;
}

static void *
with_bracket_init(UNUSED(const device_t *info))
{
    /* A board reads another device's setting, and adds a device meanwhile. */
    device_context(&middle);
    assert(!strcmp(reads(), "Middle"));
    assert(device_add(&inner) != NULL);
    CHECK("inside device_context(), after a device_add()", "Middle");
    device_context_restore();
    CHECK("after device_context_restore()", "Outer");
    return &section_dummy;
}

static const device_t outer_failing = { .name = "Outer", .internal_name = "o1", .init = with_failing_init, .config = option };
static const device_t outer_nested  = { .name = "Outer", .internal_name = "o2", .init = with_nested_init, .config = option };
static const device_t outer_bracket = { .name = "Outer", .internal_name = "o3", .init = with_bracket_init, .config = option };

int
main(void)
{
    device_init();

    assert(device_add_inst(&outer_failing, 2) != NULL);
    CHECK("no device being added, after a failure inside one", "");
    assert(device_add(&outer_nested) != NULL);
    CHECK("no device being added, after three deep", "");
    device_close_all();
    assert(device_add(&outer_bracket) != NULL);
    device_close_all();

    /* A card that failed by itself, then the next one. */
    assert(device_add_inst(&failing, 3) == NULL);
    CHECK("no device being added, after one failed", "");
    if (device_get_instance() != 0) {
        printf("FAIL after a failure: instance %i, not 0\n", device_get_instance());
        failures++;
    }
    assert(device_add(&inner) != NULL);
    device_close_all();

    printf("%i failures\n", failures);
    return !!failures;
}
