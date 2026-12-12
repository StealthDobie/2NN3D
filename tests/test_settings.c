/* Exercises versioning, caller limits and all-or-defaults parsing without I/O. */
#include <string.h>

#include "nn3d/settings.h"
#include "test.h"

/* Validate a game-defined toggle without accepting numeric prefixes. */
static bool test_toggle(const char *value);
/* Exercise both sides of the encoded-line limit, including a CRLF ending. */
static void test_settings_limits(void);
/* Exercise legal scalar boundaries and broken encodings on both read and write. */
static void test_settings_utf8(void);

static bool test_toggle(const char *value)
{
    return strcmp(value, "on") == 0 || strcmp(value, "off") == 0;
}

void test_settings_run(void)
{
    char comfort[4] = "on", action[16] = "Pad A=B", text[128];
    settings_field_t fields[] = {
        {"comfort", comfort, sizeof(comfort), test_toggle},
        {"bind.jump", action, sizeof(action), NULL}
    };
    settings_schema_t schema = {fields, sizeof(fields) / sizeof(fields[0])};
    const char encoded[] = "version=1\ncomfort=on\nbind.jump=Pad A=B\n";
    size_t bytes = 0, line = 0;
    if (!test_check(settings_format(schema, text, sizeof(encoded), &bytes) == SETTINGS_OK &&
                    bytes == sizeof(encoded) - 1 && !memcmp(text, encoded, sizeof(encoded)),
                    "format exactly fills output with a terminator"))
        return;
    memcpy(comfort, "off", sizeof("off"));
    action[0] = 0;
    test_check(settings_parse(schema, text, bytes, &line) == SETTINGS_OK && !line &&
               !strcmp(comfort, "on") && !strcmp(action, "Pad A=B"), "settings round trip");

    text[0] = '!';
    test_check(settings_format(schema, text, bytes, &bytes) == SETTINGS_ERR_LIMIT &&
               text[0] == '!', "short output remains untouched");
    const char mixed[] = "version=1\r\nunknown=ignored\r\ncomfort=on\r\ncomfort=off";
    test_check(settings_parse(schema, mixed, sizeof(mixed) - 1, &line) == SETTINGS_OK &&
               !strcmp(comfort, "off") && !strcmp(action, "Pad A=B"),
               "unknown ignored, last duplicate wins, no trailing newline needed");
    test_check(settings_parse(schema, NULL, 0, &line) == SETTINGS_OK && !line &&
               !strcmp(comfort, "off") && !strcmp(action, "Pad A=B"), "empty keeps defaults");

    static const struct {
        const char *text;
        settings_status_t status;
        size_t line;
    } failures[] = {
        {"version=2\ncomfort=on", SETTINGS_ERR_VERSION, 1},
        {"version=one\n", SETTINGS_ERR_LINE, 1},
        {"comfort=on", SETTINGS_ERR_LINE, 1},
        {"version=1\ncomfort=on\ninvalid", SETTINGS_ERR_LINE, 3},
        {"version=1\n=empty-key", SETTINGS_ERR_LINE, 2},
        {"version=1\nbind.jump=A\ncomfort=bad", SETTINGS_ERR_VALUE, 3},
        {"version=1\ncomfort=long", SETTINGS_ERR_LIMIT, 2},
        {"version=1\nversion=2", SETTINGS_ERR_LINE, 2},
        {"version=1\ncomfort=on\r", SETTINGS_ERR_LINE, 2}
    };
    for (size_t i = 0; i < sizeof(failures) / sizeof(failures[0]); ++i) {
        const char *input = failures[i].text;
        settings_status_t status = settings_parse(schema, input, strlen(input), &line);
        test_check(status == failures[i].status && line == failures[i].line &&
                   !strcmp(comfort, "off") && !strcmp(action, "Pad A=B"),
                   "bad field reports its line and rolls back earlier fields");
    }
    const char nul[] = "version=1\ncomfort=on\0trailing";
    test_check(settings_parse(schema, nul, sizeof(nul) - 1, &line) == SETTINGS_ERR_LINE &&
               line == 2 && !strcmp(comfort, "off"), "embedded NUL rejected");
    action[0] = '\n';
    test_check(settings_format(schema, text, sizeof(text), &bytes) == SETTINGS_ERR_VALUE,
               "a value cannot inject another line");
    memset(action, 'x', sizeof(action));
    test_check(settings_format(schema, text, sizeof(text), &bytes) == SETTINGS_ERR_LIMIT,
               "unterminated caller value has bounded scan");
    fields[1].key = fields[0].key;
    test_check(settings_parse(schema, NULL, 0, &line) == SETTINGS_ERR_ARG && !line,
               "ambiguous schema rejected");
    settings_schema_t missing = {NULL, 1};
    text[0] = '!';
    test_check(settings_parse(missing, mixed, sizeof(mixed) - 1, &line) == SETTINGS_ERR_ARG &&
               line == 0, "a nonempty schema requires a field table");
    test_check(settings_format(missing, text, sizeof(text), &bytes) == SETTINGS_ERR_ARG &&
               text[0] == '!', "a missing field table leaves the output untouched");
    settings_schema_t empty = {0};
    test_check(settings_parse(empty, mixed, sizeof(mixed) - 1, &line) == SETTINGS_OK &&
               settings_format(empty, text, sizeof(text), &bytes) == SETTINGS_OK &&
               !strcmp(text, "version=1\n"), "an empty schema writes just the header");
    test_settings_limits();
    test_settings_utf8();
}

static void test_settings_utf8(void)
{
    static const char valid[] = "\xc2\x80\xdf\xbf\xe0\xa0\x80\xed\x9f\xbf"
                                "\xee\x80\x80\xf0\x90\x80\x80\xf4\x8f\xbf\xbf";
    char value[sizeof(valid)], text[64];
    settings_field_t field = {"key", value, sizeof(value), NULL};
    settings_schema_t schema = {&field, 1};
    size_t bytes = 0, line = 0;
    memcpy(value, valid, sizeof(valid));
    if (!test_check(settings_format(schema, text, sizeof(text), &bytes) == SETTINGS_OK,
                    "encode legal UTF-8 boundaries"))
        return;
    value[0] = 0;
    test_check(settings_parse(schema, text, bytes, &line) == SETTINGS_OK &&
               !memcmp(value, valid, sizeof(valid)), "preserve UTF-8 bytes");

    static const char prefix[] = "version=1\nkey=";
    static const char *const invalid[] = {
        "\x80", "\xc0\xaf", "\xc2", "\xe0\x9f\xbf", "\xed\xa0\x80", "\xee\x80",
        "\xf0\x8f\xbf\xbf", "\xf0\x90\x80", "\xf4\x90\x80\x80", "\xf5\x80\x80\x80"
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        size_t length = strlen(invalid[i]);
        memcpy(value, invalid[i], length + 1);
        text[0] = '!';
        test_check(settings_format(schema, text, sizeof(text), &bytes) == SETTINGS_ERR_VALUE &&
                   text[0] == '!', "invalid UTF-8 leaves output unchanged");
        memcpy(text, prefix, sizeof(prefix) - 1);
        memcpy(text + sizeof(prefix) - 1, invalid[i], length);
        memcpy(value, valid, sizeof(valid));
        bytes = sizeof(prefix) - 1 + length;
        test_check(settings_parse(schema, text, bytes, &line) == SETTINGS_ERR_LINE &&
                   line == 2 && !memcmp(value, valid, sizeof(valid)),
                   "invalid UTF-8 reports the damaged line and preserves defaults");
    }
}

static void test_settings_limits(void)
{
    static const char prefix[] = "version=1\nk=";
    char input[sizeof(prefix) + SETTINGS_LINE_MAX];
    memcpy(input, prefix, sizeof(prefix) - 1);
    size_t size = sizeof(prefix) - 1;
    memset(input + size, 'x', SETTINGS_LINE_MAX - 2);
    size += SETTINGS_LINE_MAX - 2;
    input[size++] = '\r';
    input[size++] = '\n';
    char value[SETTINGS_LINE_MAX] = {0};
    settings_field_t field = {"k", value, sizeof(value), NULL};
    settings_schema_t schema = {&field, 1};
    size_t line = 0;
    test_check(settings_parse(schema, input, size, &line) == SETTINGS_OK &&
               strlen(value) == SETTINGS_LINE_MAX - 2, "longest legal CRLF line");
    input[size - 2] = 'y';
    value[0] = 0;
    test_check(settings_parse(schema, input, size, &line) == SETTINGS_ERR_LIMIT &&
               line == 2 && !value[0], "overlong line leaves destination untouched");
}
