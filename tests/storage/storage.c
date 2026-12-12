/* Two native processes share the fixture. A web test runs both phases in one session. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host_internal.h"
#include "nn3d/path.h"
#include "nn3d/settings.h"

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            fprintf(stderr, "storage:%d: %s\n", __LINE__, #expr);                                  \
            exit(EXIT_FAILURE);                                                                    \
        }                                                                                          \
    } while (0)

static const unsigned char original[] = {0, 13, 10, 26, 255, 0};
static const unsigned char replacement[] = {3, 2, 1};
static const char storage_name[] = "storage-\xc3\xa9.bin";
static char staged_path[PATH_BYTES];

/* Verify the exact length and binary contents of an existing file. */
static void check_file(const char *path, const unsigned char *expected, size_t size);

/* Observe both files after close, then simulate failure immediately before rename. */
static bool interrupt_write(const char *temporary, const char *path);

/* Read the previous process's settings and check rollback on a corrupt replacement. */
static void check_settings(const char *directory, bool write_first, bool session);

static void check_file(const char *path, const unsigned char *expected, size_t size)
{
    unsigned char buffer[sizeof(original)] = {0};
    size_t bytes = 1;
    CHECK(size <= sizeof(buffer));
    CHECK(host_read_file(path, buffer, size, &bytes) == HOST_OK);
    CHECK(bytes == size && !memcmp(buffer, expected, size));
}

static bool interrupt_write(const char *temporary, const char *path)
{
    /* A valid destination may already fill the filesystem's path or name limit. */
    size_t directory = strlen(path) - (sizeof(storage_name) - 1);
    CHECK(!strncmp(temporary, path, directory) && strlen(temporary) <= strlen(path));
    check_file(temporary, replacement, sizeof(replacement));
    check_file(path, original, sizeof(original));
    CHECK(strlen(temporary) < sizeof(staged_path));
    memcpy(staged_path, temporary, strlen(temporary) + 1);
    return false;
}

static void check_settings(const char *directory, bool write_first, bool session)
{
    char path[PATH_BYTES], text[128], comfort[4] = "off", action[16] = "Cl\xc3\xa9=A";
    settings_field_t fields[] = {
        {"comfort", comfort, sizeof(comfort), NULL},
        {"bind.jump", action, sizeof(action), NULL}
    };
    settings_schema_t schema = {fields, sizeof(fields) / sizeof(fields[0])};
    size_t bytes, line;
    CHECK(path_join(path, sizeof(path), directory, "settings.txt") == PATH_OK);
    if (session || write_first) {
        CHECK(settings_format(schema, text, sizeof(text), &bytes) == SETTINGS_OK);
        CHECK(host_write_file(path, text, bytes) == HOST_OK);
    }
    if (write_first)
        return;
    memcpy(comfort, "on", sizeof("on"));
    memcpy(action, "A", sizeof("A"));
    CHECK(host_read_file(path, text, sizeof(text), &bytes) == HOST_OK);
    CHECK(settings_parse(schema, text, bytes, &line) == SETTINGS_OK);
    CHECK(!strcmp(comfort, "off") && !strcmp(action, "Cl\xc3\xa9=A"));

    const char corrupt[] = "version=1\ncomfort=on\nbind.jump=\xff\n";
    CHECK(host_write_file(path, corrupt, sizeof(corrupt) - 1) == HOST_OK);
    CHECK(host_read_file(path, text, sizeof(text), &bytes) == HOST_OK);
    CHECK(settings_parse(schema, text, bytes, &line) == SETTINGS_ERR_LINE && line == 3);
    CHECK(!strcmp(comfort, "off") && !strcmp(action, "Cl\xc3\xa9=A"));
    puts("Loaded UTF-8 settings and rejected corrupt data without partial updates");
}

int main(int argc, char **argv)
{
    CHECK(argc == 2 || argc == 3);
    bool session = strcmp(argv[1], "session") == 0;
    bool write_first = strcmp(argv[1], "write") == 0;
    CHECK(session || write_first || !strcmp(argv[1], "read"));
    CHECK(host_storage_persistent() != session);

    char root[PATH_BYTES], path[PATH_BYTES], missing[PATH_BYTES];
    CHECK(host_user_path(root, sizeof(root), "..", "Storage") == HOST_ERR_ARG);
    CHECK(host_user_path(root, sizeof(root), "NN3D", "a/b") == HOST_ERR_ARG);
    const char *directory = root;
    if (argc == 3) {
        directory = argv[2];
    } else {
        root[0] = '!';
        CHECK(host_user_path(root, 1, "NN3D", "Storage Test") == HOST_ERR_LIMIT);
        CHECK(root[0] == '!');
        CHECK(host_user_path(root, sizeof(root), "NN3D", "Storage Test") == HOST_OK);
        size_t n = strlen(root);
        CHECK(n && (root[n - 1] == '/' || root[n - 1] == '\\'));
    }
    CHECK(path_join(path, sizeof(path), directory, storage_name) == PATH_OK);
    CHECK(path_join(missing, sizeof(missing), directory, "never-written.bin") == PATH_OK);
    unsigned char tiny[] = {1, 2};
    size_t bytes = 1;
    CHECK(host_read_file(missing, tiny, sizeof(tiny), &bytes) == HOST_OK && bytes == 0);
    CHECK(host_write_file(path, NULL, 1) == HOST_ERR_ARG);

    if (session || write_first) {
        CHECK(host_write_file(path, original, sizeof(original)) == HOST_OK);
        check_file(path, original, sizeof(original));
        puts("Wrote and read binary data");
    }
    if (!write_first) {
        check_file(path, original, sizeof(original));
        CHECK(host_read_file(path, tiny, 1, &bytes) == HOST_ERR_LIMIT);
        CHECK(bytes == 0 && tiny[1] == 2);
        CHECK(host_write_staged(path, replacement, sizeof(replacement), interrupt_write) ==
              HOST_ERR_IO);
        CHECK(staged_path[0] && host_read_file(staged_path, tiny, sizeof(tiny), &bytes) == HOST_OK);
        CHECK(bytes == 0);
        check_file(path, original, sizeof(original));
        CHECK(host_write_file(path, replacement, sizeof(replacement)) == HOST_OK);
        check_file(path, replacement, sizeof(replacement));
        CHECK(host_write_file(path, NULL, 0) == HOST_OK);
        check_file(path, replacement, 0);
        puts("Read previous data, preserved it on interruption, replaced and emptied the file");
    }
    check_settings(directory, write_first, session);
    puts(session ? "Session-only storage" : "Native filesystem storage");
    return EXIT_SUCCESS;
}
