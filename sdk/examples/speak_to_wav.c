/*
 * Minimal C client: synthesizes a sentence with the shared TTS service and writes a WAV file.
 *
 *   speak_to_wav "Hello from C." out.wav [voice]
 *
 * Plain C11, no dependency besides utts.h and the utts_client library.
 */
#define _CRT_SECURE_NO_WARNINGS /* fopen is fine here */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "utts.h"

typedef struct recording {
    int16_t * samples;
    size_t count;
    size_t capacity;
    int32_t sample_rate;
    int failed;
} recording;

static void UTTS_CALL on_start(void * user, int32_t sample_rate, int32_t channels) {
    recording * rec = (recording *)user;
    (void)channels; /* always mono */
    rec->sample_rate = sample_rate;
}

static void UTTS_CALL on_segment(void * user, const utts_segment * segment) {
    (void)user;
    printf("  segment %u/%u: %s\n", (unsigned)segment->index + 1u, (unsigned)segment->count, segment->text);
}

static int32_t UTTS_CALL on_audio(void * user, const int16_t * samples, size_t count) {
    recording * rec = (recording *)user;
    if (rec->count + count > rec->capacity) {
        size_t capacity = rec->capacity ? rec->capacity * 2 : 65536;
        int16_t * grown;
        while (capacity < rec->count + count) capacity *= 2;
        grown = (int16_t *)realloc(rec->samples, capacity * sizeof(int16_t));
        if (!grown) {
            rec->failed = 1;
            return 1; /* cancel */
        }
        rec->samples = grown;
        rec->capacity = capacity;
    }
    memcpy(rec->samples + rec->count, samples, count * sizeof(int16_t));
    rec->count += count;
    return 0;
}

static void put_u32(unsigned char * at, uint32_t value) {
    at[0] = (unsigned char)(value & 0xFF);
    at[1] = (unsigned char)((value >> 8) & 0xFF);
    at[2] = (unsigned char)((value >> 16) & 0xFF);
    at[3] = (unsigned char)((value >> 24) & 0xFF);
}

static void put_u16(unsigned char * at, uint16_t value) {
    at[0] = (unsigned char)(value & 0xFF);
    at[1] = (unsigned char)((value >> 8) & 0xFF);
}

/* 16-bit mono PCM. The samples are written as they are in memory, which is little-endian on
 * every platform this project supports. */
static int write_wav(const char * path, const recording * rec) {
    unsigned char header[44];
    const uint32_t data_bytes = (uint32_t)(rec->count * sizeof(int16_t));
    FILE * file = fopen(path, "wb");
    if (!file) return 0;
    memcpy(header, "RIFF", 4);
    put_u32(header + 4, 36u + data_bytes);
    memcpy(header + 8, "WAVEfmt ", 8);
    put_u32(header + 16, 16);
    put_u16(header + 20, 1);
    put_u16(header + 22, 1);
    put_u32(header + 24, (uint32_t)rec->sample_rate);
    put_u32(header + 28, (uint32_t)rec->sample_rate * 2u);
    put_u16(header + 32, 2);
    put_u16(header + 34, 16);
    memcpy(header + 36, "data", 4);
    put_u32(header + 40, data_bytes);
    if (fwrite(header, 1, sizeof(header), file) != sizeof(header) ||
        fwrite(rec->samples, sizeof(int16_t), rec->count, file) != rec->count) {
        fclose(file);
        return 0;
    }
    return fclose(file) == 0;
}

int main(int argc, char ** argv) {
    const char * text = argc > 1 ? argv[1] : "Hello from the C SDK.";
    const char * path = argc > 2 ? argv[2] : "speech.wav";
    const char * voice = argc > 3 ? argv[3] : NULL;
    utts_client * client = NULL;
    utts_connect_options connect;
    utts_speak_options speak;
    utts_callbacks callbacks;
    utts_stats stats;
    recording rec;
    utts_status status;
    int exit_code = 1;

    memset(&rec, 0, sizeof(rec));

    /* Starts the service if it is not running yet, then connects. */
    utts_connect_options_init(&connect);
    connect.client_name = "c-example";
    status = utts_connect(&connect, &client);
    if (status != UTTS_OK) {
        fprintf(stderr, "cannot connect (%s): %s\n", utts_status_string(status), utts_last_error(NULL));
        return 1;
    }
    printf("connected to service %s (SDK %s)\n", utts_service_version(client), utts_version());

    utts_speak_options_init(&speak);
    speak.text = text;
    speak.voice = voice;
    speak.priority = UTTS_PRIORITY_INTERACTIVE;

    memset(&callbacks, 0, sizeof(callbacks));
    callbacks.user = &rec;
    callbacks.on_start = on_start;
    callbacks.on_segment = on_segment;
    callbacks.on_audio = on_audio;

    memset(&stats, 0, sizeof(stats));
    stats.struct_size = (uint32_t)sizeof(stats);

    status = utts_speak(client, &speak, &callbacks, &stats);
    if (status != UTTS_OK) {
        fprintf(stderr, "synthesis failed (%s): %s\n", utts_status_string(status), utts_last_error(client));
    } else if (rec.failed) {
        fprintf(stderr, "out of memory\n");
    } else if (!write_wav(path, &rec)) {
        fprintf(stderr, "cannot write %s\n", path);
    } else {
        printf("%s: %.2f s of audio, voice %s (%s), first audio after %.0f ms, RTF %.3f\n", path, stats.audio_ms / 1000.0,
               stats.voice, stats.model, stats.first_audio_ms, stats.rtf);
        exit_code = 0;
    }

    free(rec.samples);
    utts_disconnect(client);
    return exit_code;
}
