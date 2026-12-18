/* Run from tools/check_s720.py. UART-only input, natural Timer A.
 * The optional change is made to this process's private ROM array only.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nc3000_dsp.h"

static spce_t m;
static nc3000_link_t link;
static uint16_t rom[0x7e00];
static unsigned active, len_writes, tail_writes, sub, width, stride, update;
static unsigned fir_pc, dac_pc, refill_pc, read_a, read_b;
static unsigned copied, produced, fir_n, dac_n, edges, rate;
static uint16_t synth[8192], copy[8192], fir[16384], dar[65536], audio[65536];

static void require(int ok, const char *msg)
{
    if (!ok) {
        fprintf(stderr, "%s: PC=%04X sub=%u fir=%u\n", msg, m.cpu.r[7], sub, fir_n);
        exit(1);
    }
}

static void on_write(void *ctx, uint16_t addr, uint16_t val)
{
    (void)ctx;
    if (!active) return;
    if (addr == 0x04cc) {
        ++len_writes;
        require(val == stride && m.cpu.r[7] == 0x9ed1, "unexpected length write");
    }
    if (addr >= 0x146 && addr < 0x15a) ++tail_writes;
}

static void on_step(void *ctx, uint16_t pc, uint16_t op)
{
    unsp_t *c = &m.cpu;
    (void)ctx; (void)op;
    if (pc == 0x9ea3) active = 1;
    if (!active) return;
    if (pc == 0xa387) {
        require(produced < 8192 && c->r[5] == 0x11f + produced%width, "synthesis ptr");
        synth[produced++] = c->r[3];
    } else if (pc == refill_pc) {
        require(c->r[1] == stride && c->ram[0x37e] == width, "refill");
        require(produced == (++sub)*width && copied == (sub-1)*stride, "subframe");
    } else if (pc == read_a || pc == read_b) {
        require(copied < 8192 && c->r[1] == 0x11f + copied%stride, "copy ptr");
        copy[copied++] = c->r[4];
    } else if (pc == fir_pc) {
        require(fir_n < 16384, "FIQ overrun");
        fir[fir_n++] = c->r[4];
    } else if (pc == dac_pc) {
        require(dac_n < 65536, "DAC overrun");
        dar[dac_n++] = m.dar2;
    }
}

static void on_audio(void *ctx, int16_t sample)
{
    (void)ctx;
    if (!active) return;
    require(edges < 65536, "audio overrun");
    audio[edges++] = (uint16_t)sample;
}

static void save(const char *name, const uint16_t *data, unsigned n)
{
    FILE *f = fopen(name, "wb");
    require(f && fwrite(data, 2, n, f) == n && fclose(f) == 0, "trace write");
}

int main(int argc, char **argv)
{
    uint8_t data[28*18];
    FILE *f;
    unsigned i;
    require(argc == 5, "usage: s720_trace rom raw stock|test40 tick_div");
    f = fopen(argv[1], "rb");
    require(f && fread(rom, 2, 0x7e00, f) == 0x7e00, "ROM");
    fclose(f);
    f = fopen(argv[2], "rb");
    require(f && fread(data, 1, sizeof data, f) == sizeof data, "28 raw frames");
    fclose(f);
    update = rom[4] == 0x284f;
    require(update || rom[4] == 0x283d, "version");
    width = (data[0] >> 4) == 2 ? 40 : 60;
    for (i = 0; i < sizeof data; i += 18)
        require((data[i] >> 4) == (width == 40 ? 2 : 1), "frame tag");
    stride = 60;
    require(rom[0x9ece - 0x8200] == 0x927c, "ROM instruction");
    if (!strcmp(argv[3], "test40")) {
        require(width == 40, "diagnostic only for S720");
        rom[0x9ece - 0x8200] = 0x9268;
        stride = 40;
    } else require(!strcmp(argv[3], "stock"), "variant");
    fir_pc = update ? 0xc85b : 0xc786;
    dac_pc = update ? 0xc84d : 0xc755;
    refill_pc = update ? 0xc0f2 : 0xc10b;
    read_a = update ? 0xc103 : 0xc11c;
    read_b = update ? 0xc11e : 0xc137;

    spce_init(&m, rom, 0x8200, 0x10000);
    memcpy(m.cpu.vec_area, rom + (0xfc00-0x8200), sizeof m.cpu.vec_area);
    m.cpu.vec_loaded = 1;
    m.cpu.r[7] = m.cpu.vec_area[2];
    n3_init(&link, &m, 200);
    m.cpu.trace = on_step;
    m.cpu.wr_trace = on_write;
    m.audio_sink = on_audio;
    for (i = 0; i < 4000000 && m.cpu.r[7] != 0x823e; ++i) n3_run_steps(&link, 1);
    require(n3_link(&link) && n3_start(&link, 0x20), "handshake");
    for (i = 0; i < 500 && m.cpu.ram[0x729] != 280; ++i) n3_run_steps(&link, 1024);
    require(m.cpu.ram[0x729] == 280, "ring");
    for (i = 0; i < sizeof data; i += 14)
        require(n3_stream1(&link, 14, data+i), "packet");
    require(n3_end(&link), "end");
    link.tick_div = atoi(argv[4]);
    require(link.tick_div == 1 || link.tick_div == 2, "timer divider");
    for (i = 0; i < 20000*link.tick_div && fir_n < 80*stride + 512; ++i)
        n3_run_steps(&link, 2048);
    rate = spce_dac_sample_rate(&m);
    printf("%04X %s width=%u stride=%u writes04cc=%u tail_writes=%u sub=%u "
           "nSynth=%u nCopy=%u nFIQ=%u nDAR=%u nDAC=%u rate=%u\n",
           rom[4], argv[3], width, stride, len_writes, tail_writes, sub,
           produced, copied, fir_n, dac_n, edges, rate);
    require(sub >= 80 && fir_n >= 80*stride + 512 &&
            len_writes == 1 && !m.uart_rx_drops, "incomplete");
    require(width == 60 || tail_writes == 0, "unexpected writes to S720 tail");
    save("synth.pcm", synth, produced);
    save("copy.pcm", copy, copied);
    save("fiq.pcm", fir, fir_n);
    save("dar.bin", dar, dac_n);
    save("dac.pcm", audio, edges);
    return 0;
}
