/* Reads and writes version 1 fixed-step replay files using explicit binary32 encodings. */

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "replay_internal.h"

enum {
    REPLAY_WORD_BYTES = 4,
    REPLAY_BYTE_BITS = 8,
    REPLAY_MAGIC = 0x50524e4e, /* "NNRP" in file order. */
    REPLAY_VERSION = 1,
    REPLAY_HEADER_MAGIC = 0,
    REPLAY_HEADER_VERSION,
    REPLAY_HEADER_STEP,
    REPLAY_HEADER_ACTIONS,
    REPLAY_HEADER_COUNT,
    REPLAY_HEADER_WORDS,
    REPLAY_ROW_PRESSES = 0,
    REPLAY_ROW_YAW,
    REPLAY_ROW_PITCH,
    REPLAY_ROW_AXES,
    REPLAY_ROW_BYTES = (REPLAY_ROW_AXES + INPUT_MAX_ACTIONS) * REPLAY_WORD_BYTES
};

/* A file streams one row at a time. A memory source borrows the remaining input bytes. */
typedef struct {
    FILE *file;
    const uint8_t *bytes;
    size_t remaining;
} replay_source_t;

/* Writes the header and each committed step to a borrowed open stream. */
static replay_status_t replay_write(const replay_t *replay, FILE *file);

/* Checks the header, then decodes rows into scratch storage. Commits only at clean EOF. */
static replay_status_t replay_read(replay_t *replay, replay_source_t *source);

/* Encodes one validated step into a row large enough for actions axes. */
static void replay_encode(uint8_t *row, const replay_step_t *step, uint32_t actions);

/* Decodes one complete row. Rejects nonfinite input or press bits outside the layout. */
static replay_status_t replay_decode(replay_step_t *step, const uint8_t *row, uint32_t actions);

/* Reads exactly size bytes, distinguishing malformed short files from I/O failures. */
static replay_status_t replay_read_bytes(replay_source_t *source, uint8_t *out, size_t size);

/* Stores a 32-bit word at the given word index in a valid header or row. */
static void replay_put_word(uint8_t *bytes, size_t index, uint32_t word);

/* Returns the little-endian word at index from a complete header or row. */
static uint32_t replay_get_word(const uint8_t *bytes, size_t index);

/* Reinterprets a complete binary32 field as a float. */
static float replay_get_float(const uint8_t *bytes, size_t index);

replay_status_t replay_save(const replay_t *replay, const char *path)
{
    if (!replay_is_ready(replay) || path == NULL)
        return REPLAY_ERR_ARG;
    for (size_t i = 0; i < replay->count; i++) {
        if (!replay_is_valid_step(&replay->steps[i], replay->config.actions))
            return REPLAY_ERR_ARG;
    }
    FILE *file = fopen(path, "wb");
    if (file == NULL)
        return REPLAY_ERR_FILE;
    replay_status_t status = replay_write(replay, file);
    if (fclose(file) != 0)
        return REPLAY_ERR_FILE;
    return status;
}

replay_status_t replay_load(replay_t *replay, const char *path)
{
    if (!replay_is_ready(replay) || path == NULL)
        return REPLAY_ERR_ARG;
    replay->count = 0;
    replay->pending_presses = 0;
    FILE *file = fopen(path, "rb");
    if (file == NULL)
        return REPLAY_ERR_FILE;
    replay_source_t source = { .file = file };
    replay_status_t status = replay_read(replay, &source);
    if (fclose(file) != 0) {
        replay->count = 0;
        return REPLAY_ERR_FILE;
    }
    return status;
}

replay_status_t replay_load_buffer(replay_t *replay, const uint8_t *bytes, size_t size)
{
    if (!replay_is_ready(replay) || (bytes == NULL && size != 0))
        return REPLAY_ERR_ARG;
    replay->count = 0;
    replay->pending_presses = 0;
    replay_source_t source = { .bytes = bytes, .remaining = size };
    return replay_read(replay, &source);
}

static replay_status_t replay_write(const replay_t *replay, FILE *file)
{
    assert(replay_is_ready(replay) && file != NULL);
    uint8_t header[REPLAY_HEADER_WORDS * REPLAY_WORD_BYTES];
    replay_put_word(header, REPLAY_HEADER_MAGIC, REPLAY_MAGIC);
    replay_put_word(header, REPLAY_HEADER_VERSION, REPLAY_VERSION);
    replay_put_word(header, REPLAY_HEADER_STEP, replay_float_bits(replay->config.step_s));
    replay_put_word(header, REPLAY_HEADER_ACTIONS, replay->config.actions);
    replay_put_word(header, REPLAY_HEADER_COUNT, (uint32_t)replay->count);
    if (fwrite(header, 1, sizeof(header), file) != sizeof(header))
        return REPLAY_ERR_FILE;
    size_t size = (REPLAY_ROW_AXES + replay->config.actions) * REPLAY_WORD_BYTES;
    for (size_t i = 0; i < replay->count; i++) {
        uint8_t row[REPLAY_ROW_BYTES];
        replay_encode(row, &replay->steps[i], replay->config.actions);
        if (fwrite(row, 1, size, file) != size)
            return REPLAY_ERR_FILE;
    }
    return REPLAY_OK;
}

static replay_status_t replay_read(replay_t *replay, replay_source_t *source)
{
    assert(replay_is_ready(replay) && source != NULL && replay->count == 0);
    uint8_t header[REPLAY_HEADER_WORDS * REPLAY_WORD_BYTES];
    replay_status_t status = replay_read_bytes(source, header, sizeof(header));
    if (status != REPLAY_OK)
        return status;
    if (replay_get_word(header, REPLAY_HEADER_MAGIC) != REPLAY_MAGIC ||
        replay_get_word(header, REPLAY_HEADER_VERSION) != REPLAY_VERSION ||
        replay_get_word(header, REPLAY_HEADER_STEP) != replay_float_bits(replay->config.step_s) ||
        replay_get_word(header, REPLAY_HEADER_ACTIONS) != replay->config.actions)
        return REPLAY_ERR_FORMAT;
    size_t count = replay_get_word(header, REPLAY_HEADER_COUNT);
    if (count > replay->capacity)
        return REPLAY_ERR_CAPACITY;
    size_t size = (REPLAY_ROW_AXES + replay->config.actions) * REPLAY_WORD_BYTES;
    for (size_t i = 0; i < count; i++) {
        uint8_t row[REPLAY_ROW_BYTES];
        status = replay_read_bytes(source, row, size);
        if (status != REPLAY_OK)
            return status;
        status = replay_decode(&replay->steps[i], row, replay->config.actions);
        if (status != REPLAY_OK)
            return status;
    }
    if (source->remaining != 0 || (source->file != NULL && fgetc(source->file) != EOF))
        return REPLAY_ERR_FORMAT;
    if (source->file != NULL && ferror(source->file))
        return REPLAY_ERR_FILE;
    replay->count = count;
    return REPLAY_OK;
}

static void replay_encode(uint8_t *row, const replay_step_t *step, uint32_t actions)
{
    assert(row != NULL && replay_is_valid_step(step, actions));
    replay_put_word(row, REPLAY_ROW_PRESSES, step->pressed);
    replay_put_word(row, REPLAY_ROW_YAW, replay_float_bits(step->look.yaw_rad));
    replay_put_word(row, REPLAY_ROW_PITCH, replay_float_bits(step->look.pitch_rad));
    for (uint32_t i = 0; i < actions; i++)
        replay_put_word(row, REPLAY_ROW_AXES + i, replay_float_bits(step->axes[i]));
}

static replay_status_t replay_decode(replay_step_t *step, const uint8_t *row, uint32_t actions)
{
    assert(step != NULL && row != NULL && actions <= INPUT_MAX_ACTIONS);
    *step = (replay_step_t){ .pressed = replay_get_word(row, REPLAY_ROW_PRESSES),
                             .look = { .yaw_rad = replay_get_float(row, REPLAY_ROW_YAW),
                                       .pitch_rad = replay_get_float(row, REPLAY_ROW_PITCH) } };
    for (uint32_t i = 0; i < actions; i++)
        step->axes[i] = replay_get_float(row, REPLAY_ROW_AXES + i);
    return replay_is_valid_step(step, actions) ? REPLAY_OK : REPLAY_ERR_FORMAT;
}

static replay_status_t replay_read_bytes(replay_source_t *source, uint8_t *out, size_t size)
{
    assert(source != NULL && out != NULL && size > 0);
    if (source->file != NULL) {
        if (fread(out, 1, size, source->file) == size)
            return REPLAY_OK;
        return ferror(source->file) ? REPLAY_ERR_FILE : REPLAY_ERR_FORMAT;
    }
    if (size > source->remaining)
        return REPLAY_ERR_FORMAT;
    memcpy(out, source->bytes, size);
    source->bytes += size;
    source->remaining -= size;
    return REPLAY_OK;
}

static void replay_put_word(uint8_t *bytes, size_t index, uint32_t word)
{
    assert(bytes != NULL);
    for (size_t i = 0; i < REPLAY_WORD_BYTES; i++) {
        bytes[index * REPLAY_WORD_BYTES + i] = (uint8_t)word;
        word >>= REPLAY_BYTE_BITS;
    }
}

static uint32_t replay_get_word(const uint8_t *bytes, size_t index)
{
    assert(bytes != NULL);
    uint32_t word = 0;
    for (size_t i = 0; i < REPLAY_WORD_BYTES; i++)
        word |= (uint32_t)bytes[index * REPLAY_WORD_BYTES + i] << (i * REPLAY_BYTE_BITS);
    return word;
}

static float replay_get_float(const uint8_t *bytes, size_t index)
{
    uint32_t bits = replay_get_word(bytes, index);
    float value = 0;
    memcpy(&value, &bits, sizeof(value));
    return value;
}
