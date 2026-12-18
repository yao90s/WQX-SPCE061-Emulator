#ifndef PCM_WAV_H
#define PCM_WAV_H

#include <stdint.h>
#include <string.h>

/* Mono, signed 16-bit PCM. Like the sample data, fields are little-endian. */
static inline void pcm_wav_header(uint8_t h[44], uint32_t rate, uint32_t samples)
{
    uint32_t data = samples * 2, riff = 36 + data, bytes_per_sec = rate * 2;
    memset(h, 0, 44);
    memcpy(h, "RIFF", 4);
    memcpy(h + 4, &riff, 4);
    memcpy(h + 8, "WAVEfmt ", 8);
    h[16] = 16;
    h[20] = 1;
    h[22] = 1;
    memcpy(h + 24, &rate, 4);
    memcpy(h + 28, &bytes_per_sec, 4);
    h[32] = 2;
    h[34] = 16;
    memcpy(h + 36, "data", 4);
    memcpy(h + 40, &data, 4);
}
#endif
