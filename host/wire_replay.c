/* wire_replay.c - replay a captured 6502->061 byte stream *verbatim* on the
 * (independently verified) SPCE061A emulator and dump the DAC output.
 *
 * This is the "same bytes, two harnesses" test for the NC3000 word playback:
 * capture the wire with `nc3000_headless.exe --dsp-trace` + tools/parse_uart_log,
 * then let this program send exactly those bytes (waiting for the ready line
 * with no timeout, like the real 6502 does) and write a WAV.
 *
 *   usage: wire_replay <wire.bin> <out.wav> [sample_rate]
 */
#include <stdio.h>
#include "pcm_wav.h"
#include <stdlib.h>
#include <string.h>
#include "spce061a.h"
#include "unsp.h"
#include "nc3000_dsp.h"

#ifdef USE_061DAT
#define FW_SYM firmware_061
#else
#define FW_SYM firmware_061_nand
#endif
#define FW_BASE      0x8200u
#define FW_END       0x10000u
#define VECTOR_TABLE 0xFC00u

extern const uint16_t firmware_061_nand[];
extern const uint16_t firmware_061[];

static spce_t m;
static nc3000_link_t link;
static int16_t pcm[1 << 22];
static uint32_t pcm_n;

static void dac_cb(void *ctx, int16_t sample)
{
    (void)ctx;
    if (pcm_n < (uint32_t)(sizeof pcm / sizeof pcm[0]))
        pcm[pcm_n++] = sample;
}

static void write_wav(const char *path, uint32_t rate)
{
    FILE *f = fopen(path, "wb");
    uint32_t n = pcm_n;
    uint8_t h[44];
    if (!f) { printf("cannot write %s\n", path); return; }
    pcm_wav_header(h, rate, n);
    fwrite(h, 1, 44, f);
    if (n) fwrite(pcm, 2, n, f);
    fclose(f);
    printf("wrote %s: %u samples @ %u Hz (%.3f s)\n", path, (unsigned)n,
           (unsigned)rate, rate ? (double)n / rate : 0.0);
}

int main(int argc, char **argv)
{
    static uint8_t wire[1 << 20];
    const char *wf = argc > 1 ? argv[1] : "build/wire.bin";
    const char *out = argc > 2 ? argv[2] : "build/wire.wav";
    uint32_t rate = argc > 3 ? (uint32_t)strtoul(argv[3], 0, 0) : 36790;
    FILE *f = fopen(wf, "rb");
    uint32_t len, i, k;
    if (!f) { printf("cannot open %s\n", wf); return 1; }
    len = (uint32_t)fread(wire, 1, sizeof wire, f);
    fclose(f);
    printf("wire: %u bytes from %s\n", (unsigned)len, wf);

    spce_init(&m, FW_SYM, FW_BASE, FW_END);
    for (i = 0; i < 11; i++)
        m.cpu.vec_area[i] = FW_SYM[VECTOR_TABLE + i - FW_BASE];
    m.cpu.vec_loaded = 1;
    m.cpu.ld_sets_flags = 1;
    m.khz_on = 1;
    m.audio_sink = dac_cb;
    m.cpu.r[0] = 0x07FF;
    m.cpu.r[7] = m.cpu.vec_area[2];
    n3_init(&link, &m, 40);
    link.no_hold = 1;
    n3_run_steps(&link, 400000);
    printf("boot ok, pc=%04X\n", m.cpu.r[7]);

    for (i = 0; i < len; i++) {
        /* the real 6502 blocks on the ready line with no timeout */
        for (k = 0; k < 20000u && n3_busy(&link); k++)
            n3_run_steps(&link, 64);
        if (k >= 20000u) printf("  [warn] byte %u: ready line stayed busy (%u steps)\n",
                                (unsigned)i, (unsigned)link.steps);
        n3_send(&link, wire[i]);
        n3_run_steps(&link, 64);
        if ((i % 100) == 0)
            printf("  fed %u/%u bytes, steps=%u, pcm=%u, 04C0=%04X\n",
                   (unsigned)i, (unsigned)len, (unsigned)link.steps,
                   (unsigned)pcm_n, m.cpu.ram[0x04C0]);
    }
    /* drain so the firmware publishes everything it has */
    {
        uint32_t quiet = 0, last = m.dar2_writes;
        for (k = 0; k < 200000u; k++) {
            n3_run_steps(&link, 20000);
            if (m.dar2_writes == last) quiet += 20000; else { last = m.dar2_writes; quiet = 0; }
            if (quiet > 8000000u) break;      /* 8 M instructions without new samples */
        }
    }
    printf("dac samples=%u  04C0=%04X 04C8=%04X 0000=%04X\n",
           (unsigned)pcm_n, m.cpu.ram[0x04C0], m.cpu.ram[0x04C8], m.cpu.ram[0x0000]);
    write_wav(out, rate);
    return 0;
}
