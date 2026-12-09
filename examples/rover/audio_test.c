/* audio_test.c: exercises WAV decode, stream restart and teardown on SDL's dummy output. */

#include <stdlib.h>

#include "nn3d/audio.h"

/* argc/argv and int result are required by the hosted C entry point. */
int main(int argc, char **argv)
{
    if (argc != 2)
        return EXIT_FAILURE;
    audio_sound_t *sound = NULL;
    if (audio_sound_create(&sound, argv[1]) != AUDIO_OK)
        return EXIT_FAILURE;
    audio_status_t first = audio_play(sound);
    audio_status_t replay = audio_play(sound);
    audio_sound_destroy(sound);
    return first == AUDIO_OK && replay == AUDIO_OK ? EXIT_SUCCESS : EXIT_FAILURE;
}
