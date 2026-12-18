#include <assert.h>
#include "spce_i2s.h"

static spce_t m;
static unsigned steps, calls;

static void run(uint32_t n)
{
    steps += n;
    ++calls;
    unsp_write(&m.cpu, 0x7016, 0x8000 + calls * 64);
}

int main(void)
{
    spce_i2s_t clock = {0};
    int16_t out;
    spce_init(&m, 0, 0, 0);
    unsp_write(&m.cpu, 0x702a, 0xa8);
    unsp_write(&m.cpu, 0x7016, 0x8000);
    assert(spce_i2s_frame(&clock, &m, 32000, 8000, 17, run, &out) == 4);
    assert(steps == 17 && calls == 4 && out == 192 && !spce_audio_avail(&m));
    assert(spce_i2s_frame(&clock, &m, 4000, 8000, 17, run, &out) == 0);
    assert(steps == 34 && out == 192);
    assert(spce_i2s_frame(&clock, &m, 4000, 8000, 17, run, &out) == 1);
    assert(steps == 51 && out == 320);
    unsp_write(&m.cpu, 0x702a, 2);
    assert(!spce_i2s_frame(&clock, &m, 0, 8000, 17, run, &out));
    assert(steps == 68 && out == 0 && !spce_audio_avail(&m));
    return 0;
}
