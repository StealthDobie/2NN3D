/* asset_pack.c: validates a bounded index and reads individual payloads by key. */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nn3d/asset_pack.h"

enum {
    PACK_MAGIC_BYTES = 8,
    PACK_U32_BYTES = 4,
    PACK_HEADER_BYTES = PACK_MAGIC_BYTES + PACK_U32_BYTES,
    PACK_RECORD_BYTES = ASSET_PACK_KEY_BYTES + PACK_U32_BYTES + PACK_U32_BYTES,
    PACK_SHIFT = 8
};

typedef struct {
    char key[ASSET_PACK_KEY_BYTES];
    uint32_t offset;
    uint32_t size;
} pack_entry_t;

struct asset_pack {
    FILE *file;
    size_t count;
    pack_entry_t entries[ASSET_PACK_MAX_ENTRIES];
};

static const char PACK_MAGIC[] = "NN3DPK01";

/* Read and validate a fully contiguous index before any payload is accessed. */
static asset_pack_status_t pack_index(asset_pack_t *pack);

/* Read the header, then report the exact file size and entry count. */
static asset_pack_status_t pack_header(asset_pack_t *pack, uint32_t *file_size);

/* Read a validated index record, requiring a sorted key and in-file extent. */
static asset_pack_status_t pack_record(asset_pack_t *pack, size_t index,
                                       uint32_t offset, uint32_t file_size);

/* Decode four borrowed bytes as little-endian. */
static uint32_t pack_u32(const uint8_t *bytes);

/* True for non-empty ASCII keys with a terminator and zero padding. */
static bool pack_key_valid(const char *key);

/* Binary search for an exact borrowed key. */
static const pack_entry_t *pack_find(const asset_pack_t *pack, const char *key);

asset_pack_status_t asset_pack_create(asset_pack_t **out, const char *path)
{
    if (out == NULL)
        return ASSET_PACK_ERR_ARG;
    *out = NULL;
    if (path == NULL || path[0] == '\0')
        return ASSET_PACK_ERR_ARG;
    asset_pack_t *pack = calloc(1, sizeof(*pack));
    if (pack == NULL)
        return ASSET_PACK_ERR_ALLOC;
    pack->file = fopen(path, "rb");
    if (pack->file == NULL) {
        free(pack);
        return ASSET_PACK_ERR_IO;
    }
    asset_pack_status_t status = pack_index(pack);
    if (status != ASSET_PACK_OK) {
        asset_pack_destroy(pack);
        return status;
    }
    *out = pack;
    return ASSET_PACK_OK;
}

asset_pack_status_t asset_pack_size(const asset_pack_t *pack, size_t *size, const char *key)
{
    if (size == NULL)
        return ASSET_PACK_ERR_ARG;
    *size = 0;
    if (pack == NULL || key == NULL || key[0] == '\0')
        return ASSET_PACK_ERR_ARG;
    const pack_entry_t *entry = pack_find(pack, key);
    if (entry == NULL)
        return ASSET_PACK_ERR_MISSING;
    *size = entry->size;
    return ASSET_PACK_OK;
}

asset_pack_status_t asset_pack_read(asset_pack_t *pack, void *out, size_t capacity,
                                    const char *key)
{
    if (pack == NULL || out == NULL || key == NULL || key[0] == '\0')
        return ASSET_PACK_ERR_ARG;
    const pack_entry_t *entry = pack_find(pack, key);
    if (entry == NULL)
        return ASSET_PACK_ERR_MISSING;
    if (capacity < entry->size)
        return ASSET_PACK_ERR_LIMIT;
    if (fseek(pack->file, (long)entry->offset, SEEK_SET) != 0)
        return ASSET_PACK_ERR_IO;
    if (fread(out, 1, entry->size, pack->file) != entry->size)
        return ASSET_PACK_ERR_IO;
    return ASSET_PACK_OK;
}

void asset_pack_destroy(asset_pack_t *pack)
{
    if (pack == NULL)
        return;
    fclose(pack->file);
    free(pack);
}

static asset_pack_status_t pack_index(asset_pack_t *pack)
{
    assert(pack && pack->file);
    uint32_t file_size = 0;
    asset_pack_status_t status = pack_header(pack, &file_size);
    if (status != ASSET_PACK_OK)
        return status;
    uint32_t offset = PACK_HEADER_BYTES + (uint32_t)pack->count * PACK_RECORD_BYTES;
    if (offset > file_size)
        return ASSET_PACK_ERR_FORMAT;
    for (size_t index = 0; index < pack->count; index++) {
        status = pack_record(pack, index, offset, file_size);
        if (status != ASSET_PACK_OK)
            return status;
        offset += pack->entries[index].size;
    }
    return offset == file_size ? ASSET_PACK_OK : ASSET_PACK_ERR_FORMAT;
}

static asset_pack_status_t pack_header(asset_pack_t *pack, uint32_t *file_size)
{
    assert(pack && pack->file && file_size);
    if (fseek(pack->file, 0, SEEK_END) != 0)
        return ASSET_PACK_ERR_IO;
    long length = ftell(pack->file);
    if (length < 0 || fseek(pack->file, 0, SEEK_SET) != 0)
        return ASSET_PACK_ERR_IO;
    if (length > ASSET_PACK_MAX_BYTES)
        return ASSET_PACK_ERR_LIMIT;
    uint8_t header[PACK_HEADER_BYTES] = {0};
    if (fread(header, 1, sizeof(header), pack->file) != sizeof(header))
        return ferror(pack->file) ? ASSET_PACK_ERR_IO : ASSET_PACK_ERR_FORMAT;
    if (memcmp(header, PACK_MAGIC, PACK_MAGIC_BYTES) != 0)
        return ASSET_PACK_ERR_FORMAT;
    uint32_t count = pack_u32(&header[PACK_MAGIC_BYTES]);
    if (count == 0 || count > ASSET_PACK_MAX_ENTRIES)
        return ASSET_PACK_ERR_LIMIT;
    pack->count = count;
    *file_size = (uint32_t)length;
    return ASSET_PACK_OK;
}

static asset_pack_status_t pack_record(asset_pack_t *pack, size_t index,
                                       uint32_t offset, uint32_t file_size)
{
    assert(pack && pack->file && index < pack->count && offset <= file_size);
    uint8_t record[PACK_RECORD_BYTES] = {0};
    if (fread(record, 1, sizeof(record), pack->file) != sizeof(record))
        return ferror(pack->file) ? ASSET_PACK_ERR_IO : ASSET_PACK_ERR_FORMAT;
    pack_entry_t *entry = &pack->entries[index];
    memcpy(entry->key, record, sizeof(entry->key));
    if (!pack_key_valid(entry->key))
        return ASSET_PACK_ERR_FORMAT;
    if (index > 0 && strcmp(pack->entries[index - 1].key, entry->key) >= 0)
        return ASSET_PACK_ERR_FORMAT;
    entry->offset = pack_u32(&record[ASSET_PACK_KEY_BYTES]);
    entry->size = pack_u32(&record[ASSET_PACK_KEY_BYTES + PACK_U32_BYTES]);
    if (entry->size == 0 || entry->size > ASSET_PACK_MAX_ENTRY_BYTES)
        return ASSET_PACK_ERR_LIMIT;
    return entry->offset == offset && entry->size <= file_size - offset
        ? ASSET_PACK_OK : ASSET_PACK_ERR_FORMAT;
}

static uint32_t pack_u32(const uint8_t *bytes)
{
    assert(bytes);
    uint32_t value = 0;
    for (size_t i = 0; i < PACK_U32_BYTES; i++)
        value |= (uint32_t)bytes[i] << (i * PACK_SHIFT);
    return value;
}

static bool pack_key_valid(const char *key)
{
    assert(key);
    if (key[0] == '\0')
        return false;
    bool ended = false;
    for (size_t i = 0; i < ASSET_PACK_KEY_BYTES; i++) {
        unsigned char c = (unsigned char)key[i];
        if (c == '\0') {
            ended = true;
            continue;
        }
        if (ended || c <= ' ' || c > '~')
            return false;
    }
    return ended;
}

static const pack_entry_t *pack_find(const asset_pack_t *pack, const char *key)
{
    assert(pack && key);
    size_t first = 0;
    size_t last = pack->count;
    while (first < last) {
        size_t index = first + (last - first) / 2;
        const pack_entry_t *entry = &pack->entries[index];
        int32_t order = strcmp(key, entry->key);
        if (order == 0)
            return entry;
        if (order < 0)
            last = index;
        else
            first = index + 1;
    }
    return NULL;
}
