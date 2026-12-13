/* Verify exact bounded reads and rejection before an invalid extent can be used. */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "nn3d/asset_pack.h"
#include "nn3d/path.h"
#include "test.h"

enum {
    PACK_TEST_HEADER_BYTES = 12,
    PACK_TEST_RECORD_BYTES = 72,
    PACK_TEST_TABLE_END = PACK_TEST_HEADER_BYTES + 2 * PACK_TEST_RECORD_BYTES,
    PACK_TEST_FIRST_OFFSET = PACK_TEST_HEADER_BYTES + ASSET_PACK_KEY_BYTES,
    PACK_TEST_SECOND_OFFSET = PACK_TEST_FIRST_OFFSET + PACK_TEST_RECORD_BYTES
};

/* Write the borrowed fixture exactly. */
static bool test_pack_write(const char *path, const uint8_t *bytes, size_t size);

/* Compare only the selected entry, then check missing and short requests. */
static void test_pack_read(asset_pack_t *pack);

void test_asset_pack_run(const char *dir)
{
    uint8_t bytes[PACK_TEST_TABLE_END + 5] = {
        'N', 'N', '3', 'D', 'P', 'K', '0', '1', 2,
        [PACK_TEST_HEADER_BYTES] = 'a',
        [PACK_TEST_FIRST_OFFSET] = PACK_TEST_TABLE_END, 0, 0, 0, 2,
        [PACK_TEST_HEADER_BYTES + PACK_TEST_RECORD_BYTES] = 'b',
        [PACK_TEST_SECOND_OFFSET] = PACK_TEST_TABLE_END + 2, 0, 0, 0, 3,
        [PACK_TEST_TABLE_END] = 'h', 'i', 'b', 'y', 'e'
    };
    char path[PATH_BYTES] = {0};
    if (path_join(path, sizeof(path), dir, "shard.pack") != PATH_OK)
        return;
    if (!test_pack_write(path, bytes, sizeof(bytes)))
        return;
    asset_pack_t *pack = NULL;
    asset_pack_status_t opened = asset_pack_create(&pack, path);
    test_check(opened == ASSET_PACK_OK && pack != NULL, "open a two-entry asset shard");
    if (opened == ASSET_PACK_OK)
        test_pack_read(pack);
    asset_pack_destroy(pack);
    bytes[PACK_TEST_SECOND_OFFSET] = PACK_TEST_TABLE_END;
    if (test_pack_write(path, bytes, sizeof(bytes))) {
        opened = asset_pack_create(&pack, path);
        test_check(opened == ASSET_PACK_ERR_FORMAT && pack == NULL, "reject overlapping entries");
        asset_pack_destroy(pack);
    }
    bytes[PACK_TEST_SECOND_OFFSET] = PACK_TEST_TABLE_END + 2;
    if (test_pack_write(path, bytes, sizeof(bytes) - 1)) {
        opened = asset_pack_create(&pack, path);
        test_check(opened == ASSET_PACK_ERR_FORMAT && pack == NULL, "reject truncated payload");
        asset_pack_destroy(pack);
    }
    test_check(remove(path) == 0, "remove shard fixture");
}

static bool test_pack_write(const char *path, const uint8_t *bytes, size_t size)
{
    FILE *file = fopen(path, "wb");
    if (file == NULL) {
        test_check(false, "create shard fixture");
        return false;
    }
    bool written = fwrite(bytes, 1, size, file) == size;
    bool closed = fclose(file) == 0;
    test_check(written && closed, "write shard fixture");
    return written && closed;
}

static void test_pack_read(asset_pack_t *pack)
{
    size_t size = 0;
    uint8_t out[4] = { 'x', 'x', 'x', 'x' };
    test_check(asset_pack_size(pack, &size, "b") == ASSET_PACK_OK && size == 3,
               "report encoded entry length");
    test_check(asset_pack_read(pack, out, size - 1, "b") == ASSET_PACK_ERR_LIMIT &&
               memcmp(out, "xxxx", sizeof(out)) == 0, "short buffer remains unchanged");
    test_check(asset_pack_read(pack, out, sizeof(out), "b") == ASSET_PACK_OK &&
               memcmp(out, "byex", sizeof(out)) == 0, "read just the selected payload");
    test_check(asset_pack_read(pack, out, sizeof(out), "a") == ASSET_PACK_OK &&
               memcmp(out, "hiex", sizeof(out)) == 0, "seek backward to another payload");
    test_check(asset_pack_size(pack, &size, "missing") == ASSET_PACK_ERR_MISSING && size == 0,
               "missing entry returns zero size");
}
