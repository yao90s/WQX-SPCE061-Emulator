/* gcc -std=c99 -O2 -Iemu -Ihost test/dac.c emu/spce061a.c emu/unsp.c -o out/dac_test.exe */
#include <assert.h>
#include "spce061a.h"

static spce_t m;

static void capture(void *ctx, int16_t pcm)
{
    assert(pcm == -64);
    ++*(unsigned *)ctx;
}

static void sample(int expected)
{
    int16_t pcm;
    assert(spce_audio_avail(&m) == 1);
    spce_audio_get(&m, &pcm);
    assert(pcm == expected);
}

int main(void)
{
    unsp_t *cpu = &m.cpu;
    spce_init(&m, 0, 0, 0);
    /* Direct mode: all 65536 inputs map to 1024 left-aligned codes.
     * Zero is a valid negative peak. Only DAC2 feeds the speaker. */
    for (unsigned v = 0; v <= UINT16_MAX; ++v) {
        unsp_write(cpu, 0x7017, v);
        unsp_write(cpu, 0x7016, v);
        assert(unsp_read(cpu, 0x7016) == (v & 0xffc0));
        assert(unsp_read(cpu, 0x7017) == (v & 0xffc0));
        sample((int)(v & 0xffc0) - 32768);
    }
    /* Timer A latches both DARs even with interrupts masked. */
    unsp_write(cpu, 0x702a, 0x00a8);
    unsp_write(cpu, 0x700b, 0x30);
    unsp_write(cpu, 0x700a, 0xfffc);
    unsp_write(cpu, 0x7017, 0x1234);
    unsp_write(cpu, 0x7016, 0);
    unsp_write(cpu, 0x7016, 0x8020);
    spce_tick(&m, 7);
    assert(m.dac2 == 0xffc0 && unsp_read(cpu, 0x7016) == 0x8000);
    assert(!spce_audio_avail(&m));
    spce_tick(&m, 1);
    assert(m.dac1 == 0x1200 && m.dac2 == 0x8000);
    sample(0);
    spce_tick(&m, 8);
    sample(0); /* no new write: hold the old code for another period */

    /* DAC2 selects Timer B. Timer A cannot consume its pending code. */
    unsp_write(cpu, 0x702a, 0x40);
    unsp_write(cpu, 0x7016, 0xffff);
    spce_tick(&m, 8);
    assert(!spce_audio_avail(&m));
    unsp_write(cpu, 0x700c, 0xfffe);
    spce_tick(&m, 4);
    sample(32704);
    unsp_write(cpu, 0x702a, 0x60);
    spce_tick(&m, 4);
    sample(32704);
    spce_tick(&m, 4);
    sample(32704);
    /* Firmware shutdown: zero written before disable must not be heard. */
    unsp_write(cpu, 0x7016, 0);
    unsp_write(cpu, 0x702a, 2);
    spce_tick(&m, 8);
    unsp_write(cpu, 0x702a, 0xa8);
    spce_tick(&m, 8);
    assert(!spce_audio_avail(&m));
    unsp_write(cpu, 0x7016, 0x0020);
    spce_tick(&m, 8);
    sample(-32768);
    unsp_write(cpu, 0x702a, 2);
    unsp_write(cpu, 0x7016, 0x7fff);
    assert(!spce_audio_avail(&m));
    unsp_write(cpu, 0x702a, 0xa8);
    spce_timer_fire_audio(&m);
    sample(-64);
    unsigned calls = 0;
    m.audio_sink = capture;
    m.audio_sink_ctx = &calls;
    spce_tick_external_a(&m, 16);
    assert(calls == 0);
    spce_timer_fire_audio(&m);
    spce_tick(&m, 16);
    assert(calls == 3 && !spce_audio_avail(&m));
    return 0;
}
