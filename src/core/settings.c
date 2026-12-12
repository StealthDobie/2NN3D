/* Versioned settings in caller storage. Validate the whole file before applying it. */
#include <string.h>

#include "nn3d/settings.h"

#define SETTINGS_HEADER "version=1"
#define SETTINGS_KEYS "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"
enum { FIRST_PRINTABLE = 32, DELETE_BYTE = 127, SEPARATORS = 2 };
enum { CONTINUATION_MIN = 0x80, CONTINUATION_MAX = 0xbf };

/* Both passes start from the same borrowed text. Each advances its own copy. */
typedef struct {
    const char *text;
    size_t size;
} settings_input_t;

/* Accept a non-empty unreserved key with portable spelling. */
static bool settings_key(const char *key);
/* Reject invalid field descriptions and ambiguous duplicate destinations. */
static bool settings_schema_valid(settings_schema_t schema);
/* Require well-formed UTF-8 without ASCII controls before passing text to a validator. */
static bool settings_printable(const char *value);
/* Validate one terminated line, or commit it after an earlier validation pass. */
static settings_status_t settings_line(settings_schema_t schema, char *line, bool header,
                                       bool commit);
/* Split a bounded input into complete lines. Report the first failure. */
static settings_status_t settings_scan(settings_schema_t schema, settings_input_t input,
                                       size_t *line, bool commit);

static bool settings_key(const char *key)
{
    return key && *key && strcmp(key, "version") != 0 && key[strspn(key, SETTINGS_KEYS)] == 0;
}

static bool settings_schema_valid(settings_schema_t schema)
{
    const settings_field_t *fields = schema.fields;
    if (!fields && schema.count)
        return false;
    for (size_t i = 0; i < schema.count; ++i) {
        if (!settings_key(fields[i].key) || !fields[i].value || !fields[i].capacity ||
            strlen(fields[i].key) >= SETTINGS_LINE_MAX)
            return false;
        for (size_t j = 0; j < i; ++j)
            if (strcmp(fields[i].key, fields[j].key) == 0)
                return false;
    }
    return true;
}

static bool settings_printable(const char *value)
{
    /* Restricted second bytes exclude overlong encodings, surrogates and values
     * above U+10FFFF. Every continuation check also stops at a premature NUL. */
    static const struct {
        unsigned char first_min, first_max, second_min, second_max, remaining;
    } ranges[] = {
        {0xc2, 0xdf, 0x80, 0xbf, 0},
        {0xe0, 0xe0, 0xa0, 0xbf, 1},
        {0xe1, 0xec, 0x80, 0xbf, 1},
        {0xed, 0xed, 0x80, 0x9f, 1},
        {0xee, 0xef, 0x80, 0xbf, 1},
        {0xf0, 0xf0, 0x90, 0xbf, 2},
        {0xf1, 0xf3, 0x80, 0xbf, 2},
        {0xf4, 0xf4, 0x80, 0x8f, 2}
    };
    const size_t count = sizeof(ranges) / sizeof(ranges[0]);
    const unsigned char *p = (const unsigned char *)value;
    while (*p) {
        unsigned char first = *p++;
        if (first < FIRST_PRINTABLE || first == DELETE_BYTE)
            return false;
        if (first < CONTINUATION_MIN)
            continue;
        size_t i = 0;
        while (i < count && first > ranges[i].first_max)
            ++i;
        if (i == count || first < ranges[i].first_min ||
            *p < ranges[i].second_min || *p > ranges[i].second_max)
            return false;
        ++p;
        for (unsigned n = 0; n < ranges[i].remaining; ++n) {
            if (*p < CONTINUATION_MIN || *p > CONTINUATION_MAX)
                return false;
            ++p;
        }
    }
    return true;
}

static settings_status_t settings_line(settings_schema_t schema, char *line, bool header,
                                       bool commit)
{
    if (header && strcmp(line, SETTINGS_HEADER) == 0)
        return SETTINGS_OK;
    char *value = strchr(line, '=');
    if (!value)
        return SETTINGS_ERR_LINE;
    *value++ = 0;
    if (header) {
        if (strcmp(line, "version") != 0 || !*value || value[strspn(value, "0123456789")])
            return SETTINGS_ERR_LINE;
        return SETTINGS_ERR_VERSION;
    }
    if (!settings_key(line) || !settings_printable(value))
        return SETTINGS_ERR_LINE;
    for (size_t i = 0; i < schema.count; ++i) {
        const settings_field_t *field = schema.fields + i;
        if (strcmp(field->key, line) != 0)
            continue;
        size_t bytes = strlen(value) + 1;
        if (bytes > field->capacity)
            return SETTINGS_ERR_LIMIT;
        if (commit)
            memcpy(field->value, value, bytes);
        else if (field->accept && !field->accept(value))
            return SETTINGS_ERR_VALUE;
        break;
    }
    return SETTINGS_OK;
}

static settings_status_t settings_scan(settings_schema_t schema, settings_input_t input,
                                       size_t *line, bool commit)
{
    size_t number = 0;
    while (input.size) {
        *line = ++number;
        size_t n = 0;
        while (n < input.size && n <= SETTINGS_LINE_MAX && input.text[n] != '\n')
            ++n;
        bool newline = n < input.size && input.text[n] == '\n';
        size_t consumed = n + (newline ? 1u : 0u);
        if (newline && n && input.text[n - 1] == '\r')
            --n;
        if (n > SETTINGS_LINE_MAX)
            return SETTINGS_ERR_LIMIT;
        if (memchr(input.text, 0, n))
            return SETTINGS_ERR_LINE;
        char scratch[SETTINGS_LINE_MAX + 1];
        memcpy(scratch, input.text, n);
        scratch[n] = 0;
        settings_status_t result = settings_line(schema, scratch, number == 1, commit);
        if (result != SETTINGS_OK)
            return result;
        input.text += consumed;
        input.size -= consumed;
    }
    *line = 0;
    return SETTINGS_OK;
}

settings_status_t settings_parse(settings_schema_t schema, const char *text, size_t size,
                                 size_t *line)
{
    if (!line)
        return SETTINGS_ERR_ARG;
    *line = 0;
    if ((!text && size) || !settings_schema_valid(schema))
        return SETTINGS_ERR_ARG;
    settings_input_t input = {text, size};
    settings_status_t result = settings_scan(schema, input, line, false);
    if (result != SETTINGS_OK)
        return result;
    return settings_scan(schema, input, line, true);
}

settings_status_t settings_format(settings_schema_t schema, char *out, size_t capacity,
                                  size_t *written)
{
    if (!out || !written || !settings_schema_valid(schema))
        return SETTINGS_ERR_ARG;
    const settings_field_t *fields = schema.fields;
    /* The header's terminating zero takes the place of the first newline here. */
    size_t used = sizeof(SETTINGS_HEADER);
    if (used >= capacity)
        return SETTINGS_ERR_LIMIT;
    for (size_t i = 0; i < schema.count; ++i) {
        const settings_field_t *f = fields + i;
        if (!memchr(f->value, 0, f->capacity))
            return SETTINGS_ERR_LIMIT;
        size_t key = strlen(f->key), value = strlen(f->value);
        if (value > SETTINGS_LINE_MAX - key - 1)
            return SETTINGS_ERR_LIMIT;
        if (!settings_printable(f->value) || (f->accept && !f->accept(f->value)))
            return SETTINGS_ERR_VALUE;
        size_t bytes = key + value + SEPARATORS;
        if (bytes >= capacity - used)
            return SETTINGS_ERR_LIMIT;
        used += bytes;
    }
    memcpy(out, SETTINGS_HEADER "\n", sizeof(SETTINGS_HEADER));
    size_t offset = sizeof(SETTINGS_HEADER);
    for (size_t i = 0; i < schema.count; ++i) {
        size_t key = strlen(fields[i].key), value = strlen(fields[i].value);
        memcpy(out + offset, fields[i].key, key);
        offset += key;
        out[offset++] = '=';
        memcpy(out + offset, fields[i].value, value);
        offset += value;
        out[offset++] = '\n';
    }
    out[offset] = 0;
    *written = offset;
    return SETTINGS_OK;
}
