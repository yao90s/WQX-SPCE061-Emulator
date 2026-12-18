#ifndef SPCE_I2S_H
#define SPCE_I2S_H

#include "spce061a.h"

/* Host-paced Timer A for fixed-rate I2S. Use the latest DAC2 latch at each
 * output frame. An edge may emit held PCM before the firmware ISR runs, so
 * queue occupancy must never decide whether the CPU gets to run. */
typedef struct {
    uint32_t phase;
    int16_t held;
} spce_i2s_t;

static inline uint32_t spce_i2s_frame(spce_i2s_t *s, spce_t *m,
        uint32_t rate, uint32_t out_rate, uint32_t budget,
        void (*run)(uint32_t steps), int16_t *out)
{
    s->phase = rate ? s->phase + rate : 0;
    uint32_t edges = s->phase / out_rate;
    s->phase %= out_rate;
    if (!edges) run(budget);
    for (uint32_t n = edges; n; --n) {
        uint32_t steps = budget / n;
        spce_timer_fire_audio(m);
        run(steps);
        budget -= steps;
    }
    while (spce_audio_avail(m)) spce_audio_get(m, &s->held);
    if ((m->dac_ctrl & 2) || !m->dar2_valid) s->held = 0;
    *out = s->held;
    return edges;
}
#endif
