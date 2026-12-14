/* Verify bounded index validation and exact keyed reads. */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "nn3d/asset_pack.h"
#include "nn3d/path.h"
#include "test.h"

enum {
    PACK_TEST_COUNT = 8,
    PACK_TEST_HEADER_BYTES = 12,
    PACK_TEST_RECORD_BYTES = 72,
    PACK_TEST_TABLE_END = PACK_TEST_HEADER_BYTES + 2 * PACK_TEST_RECORD_BYTES,
    PACK_TEST_FIRST_KEY = PACK_TEST_HEADER_BYTES,
    PACK_TEST_SECOND_KEY = PACK_TEST_FIRST_KEY + PACK_TEST_RECORD_BYTES,
    PACK_TEST_FIRST_OFFSET = PACK_TEST_FIRST_KEY + ASSET_PACK_KEY_BYTES,
    PACK_TEST_SECOND_OFFSET = PACK_TEST_SECOND_KEY + ASSET_PACK_KEY_BYTES,
    PACK_TEST_FIRST_SIZE = PACK_TEST_FIRST_OFFSET + 4,
    PACK_TEST_SECOND_SIZE = PACK_TEST_SECOND_OFFSET + 4
};

typedef struct {
    size_t position;
    uint8_t value;
    size_t count;
} test_pack_patch_t;

typedef struct {
    const char *name;
    asset_pack_status_t expected;
    size_t file_size;
    test_pack_patch_t patches[2];
} test_pack_case_t;

static const uint8_t PACK_TEST_VALID[PACK_TEST_TABLE_END + 5] = {
    'N', 'N', '3', 'D', 'P', 'K', '0', '1', 2,
    [PACK_TEST_FIRST_KEY] = 'a',
    [PACK_TEST_FIRST_OFFSET] = PACK_TEST_TABLE_END, 0, 0, 0, 2,
    [PACK_TEST_SECOND_KEY] = 'b',
    [PACK_TEST_SECOND_OFFSET] = PACK_TEST_TABLE_END + 2, 0, 0, 0, 3,
    [PACK_TEST_TABLE_END] = 'h', 'i', 'b', 'y', 'e'
};

static const test_pack_case_t PACK_TEST_REJECTS[] = {
    { "reject wrong pack magic", ASSET_PACK_ERR_FORMAT, 0, {{ 0, 'X', 1 }} },
    { "reject unknown pack version", ASSET_PACK_ERR_FORMAT, 0, {{ 7, '2', 1 }} },
    { "reject truncated pack header", ASSET_PACK_ERR_FORMAT, PACK_TEST_HEADER_BYTES - 1, {{0}} },
    { "reject zero pack entries", ASSET_PACK_ERR_LIMIT, 0, {{ PACK_TEST_COUNT, 0, 1 }} },
    { "reject 257 pack entries", ASSET_PACK_ERR_LIMIT, 0, {{ PACK_TEST_COUNT, 1, 2 }} },
    { "reject empty pack entries", ASSET_PACK_ERR_LIMIT, 0, {{ PACK_TEST_FIRST_SIZE, 0, 1 }} },
    { "reject pack entry size above 16 MiB", ASSET_PACK_ERR_LIMIT, 0,
      {{ PACK_TEST_FIRST_SIZE + 3, 1, 1 }} },
    { "reject pack file size above 64 MiB", ASSET_PACK_ERR_LIMIT, ASSET_PACK_MAX_BYTES + 1, {{0}} },
    /* A zero-length record would produce ERR_LIMIT if the index check read it. */
    { "reject pack index past end of file", ASSET_PACK_ERR_FORMAT, 0,
      {{ PACK_TEST_COUNT, 3, 1 }, { PACK_TEST_FIRST_SIZE, 0, 1 }} },
    { "reject empty pack keys", ASSET_PACK_ERR_FORMAT, 0, {{ PACK_TEST_FIRST_KEY, 0, 1 }} },
    { "reject unterminated pack keys", ASSET_PACK_ERR_FORMAT, 0,
      {{ PACK_TEST_FIRST_KEY, 'a', ASSET_PACK_KEY_BYTES }} },
    { "reject spaces in pack keys", ASSET_PACK_ERR_FORMAT, 0, {{ PACK_TEST_FIRST_KEY, ' ', 1 }} },
    { "reject non-printable pack keys", ASSET_PACK_ERR_FORMAT, 0,
      {{ PACK_TEST_SECOND_KEY, 0x7f, 1 }} },
    { "reject badly padded pack keys", ASSET_PACK_ERR_FORMAT, 0,
      {{ PACK_TEST_FIRST_KEY + 2, 'x', 1 }} },
    { "reject unsorted pack keys", ASSET_PACK_ERR_FORMAT, 0, {{ PACK_TEST_SECOND_KEY, 'A', 1 }} },
    { "reject duplicate pack keys", ASSET_PACK_ERR_FORMAT, 0, {{ PACK_TEST_SECOND_KEY, 'a', 1 }} },
    { "reject overlapping pack entries", ASSET_PACK_ERR_FORMAT, 0,
      {{ PACK_TEST_SECOND_OFFSET, PACK_TEST_TABLE_END, 1 }} },
    { "reject gaps between pack entries", ASSET_PACK_ERR_FORMAT, 0,
      {{ PACK_TEST_SECOND_OFFSET, PACK_TEST_TABLE_END + 3, 1 }} },
    { "reject truncated pack payload", ASSET_PACK_ERR_FORMAT, sizeof(PACK_TEST_VALID) - 1, {{0}} },
    /* Reject the first extent before attempting to validate the second record. */
    { "reject pack payload extent outside file", ASSET_PACK_ERR_FORMAT, 0,
      {{ PACK_TEST_FIRST_SIZE, 6, 1 }, { PACK_TEST_SECOND_SIZE, 0, 1 }} },
    { "reject trailing pack bytes", ASSET_PACK_ERR_FORMAT, sizeof(PACK_TEST_VALID) + 1, {{0}} }
};

/* Write the fixture at the requested length. Larger fixtures use sparse padding. */
static bool test_pack_write(const char *path, const uint8_t *fixture, size_t file_size);

/* Verify that the fixtures reject each invalid pack with its expected status. */
static void test_pack_rejects(const char *path);

/* Verify that failed creation clears a nonempty output. */
static void test_pack_create_reject(asset_pack_t *pack);

/* Verify size lookup for present and missing keys. */
static void test_pack_sizes(const asset_pack_t *pack);

/* Verify that reads copy only the requested entry. */
static void test_pack_reads(asset_pack_t *pack);

/* Verify that invalid reads leave the destination intact. */
static void test_pack_read_rejects(asset_pack_t *pack);

void test_asset_pack_run(const char *dir)
{
    char path[PATH_BYTES] = {0};
    if (!test_check(test_path(path, dir, "shard.pack"), "join asset shard fixture path"))
        return;
    if (test_pack_write(path, PACK_TEST_VALID, sizeof(PACK_TEST_VALID))) {
        asset_pack_t *pack = NULL;
        asset_pack_status_t opened = asset_pack_create(&pack, path);
        if (test_check(opened == ASSET_PACK_OK && pack != NULL, "open a two-entry asset shard")) {
            test_pack_create_reject(pack);
            test_pack_sizes(pack);
            test_pack_reads(pack);
            test_pack_read_rejects(pack);
        }
        asset_pack_destroy(pack);
    }
    test_pack_rejects(path);
    test_check(remove(path) == 0, "remove shard fixture");
}

static bool test_pack_write(const char *path, const uint8_t *fixture, size_t file_size)
{
    FILE *file = fopen(path, "wb");
    if (!test_check(file != NULL, "create shard fixture"))
        return false;
    size_t initial = file_size;
    if (initial > sizeof(PACK_TEST_VALID))
        initial = sizeof(PACK_TEST_VALID);
    bool written = fwrite(fixture, 1, initial, file) == initial;
    if (written && file_size > initial)
        written = fseek(file, (long)file_size - 1, SEEK_SET) == 0 && fputc(0, file) != EOF;
    bool closed = fclose(file) == 0;
    return test_check(written && closed, "write shard fixture");
}

static void test_pack_rejects(const char *path)
{
    for (size_t i = 0; i < sizeof(PACK_TEST_REJECTS) / sizeof(PACK_TEST_REJECTS[0]); i++) {
        const test_pack_case_t *rejected = &PACK_TEST_REJECTS[i];
        uint8_t fixture[sizeof(PACK_TEST_VALID)];
        memcpy(fixture, PACK_TEST_VALID, sizeof(fixture));
        for (size_t j = 0; j < sizeof(rejected->patches) / sizeof(rejected->patches[0]); j++) {
            const test_pack_patch_t *patch = &rejected->patches[j];
            memset(fixture + patch->position, patch->value, patch->count);
        }
        size_t length = rejected->file_size;
        if (length == 0)
            length = sizeof(fixture);
        if (!test_pack_write(path, fixture, length))
            continue;
        asset_pack_t *pack = NULL;
        asset_pack_status_t status = asset_pack_create(&pack, path);
        test_check(status == rejected->expected && pack == NULL, rejected->name);
        asset_pack_destroy(pack);
    }
}

static void test_pack_create_reject(asset_pack_t *pack)
{
    asset_pack_t *failed = pack;
    test_check(asset_pack_create(&failed, "") == ASSET_PACK_ERR_ARG && failed == NULL,
               "clear output after rejecting an empty path");
}

static void test_pack_sizes(const asset_pack_t *pack)
{
    size_t size = 0;
    test_check(asset_pack_size(pack, &size, "b") == ASSET_PACK_OK && size == 3,
               "report encoded entry length");
    test_check(asset_pack_size(pack, &size, "missing") == ASSET_PACK_ERR_MISSING && size == 0,
               "missing entry returns zero size");
    size = 3;
    test_check(asset_pack_size(pack, &size, "") == ASSET_PACK_ERR_ARG && size == 0,
               "invalid size lookups return zero");
}

static void test_pack_reads(asset_pack_t *pack)
{
    uint8_t out[4] = { 'x', 'x', 'x', 'x' };
    test_check(asset_pack_read(pack, out, 3, "b") == ASSET_PACK_OK &&
               memcmp(out, "byex", sizeof(out)) == 0, "read exact capacity of selected payload");
    test_check(asset_pack_read(pack, out, sizeof(out), "a") == ASSET_PACK_OK &&
               memcmp(out, "hiex", sizeof(out)) == 0, "seek backward to another payload");
}

static void test_pack_read_rejects(asset_pack_t *pack)
{
    uint8_t out[4] = { 'x', 'x', 'x', 'x' };
    test_check(asset_pack_read(pack, out, 2, "b") == ASSET_PACK_ERR_LIMIT &&
               memcmp(out, "xxxx", sizeof(out)) == 0, "short buffer remains unchanged");
    test_check(asset_pack_read(pack, out, sizeof(out), "") == ASSET_PACK_ERR_ARG &&
               memcmp(out, "xxxx", sizeof(out)) == 0, "reject empty read key");
    test_check(asset_pack_read(pack, out, sizeof(out), "missing") == ASSET_PACK_ERR_MISSING &&
               memcmp(out, "xxxx", sizeof(out)) == 0, "reject unknown read key");
}
