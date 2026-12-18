/* Kernel and UART probes for the two NC3000 images. Little-endian host.
 * Run from tools/codec_audit.py. Addresses are u'nSP words.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "unsp.h"
#include "nc3000_dsp.h"

static unsp_t cpu;
static FILE *pcm;
static int update;
static unsigned dispatch;
static uint16_t rom[0x7e00], stream[0x5000];
#define RAM cpu.ram
#define PC cpu.r[7]
#define INPUT 0x1000
#define RETURN_PC 0x7000

static void check(int ok, const char *reason)
{
    if (!ok) {
        fprintf(stderr, "%s (pc=%04X)\n", reason, PC);
        exit(1);
    }
}

static void invoke(unsigned entry)
{
    cpu.r[0] = 0x7fd;
    RAM[0x7ff] = RETURN_PC;
    RAM[0x7fe] = cpu.r[6];
    PC = entry;
    unsp_run_until(&cpu, RETURN_PC, 2000000);
    check(PC == RETURN_PC && cpu.r[0] == 0x7ff, "call failed");
}

/* Enter after the UART command word has been split, stop before play/record. */
static unsigned select_codec(unsigned param)
{
    unsigned play = update ? 0xc41e : 0xc437;
    unsigned record = update ? 0xc4e1 : 0xc4ef;
    unsigned i;
    unsp_reset(&cpu);
    cpu.r[0] = 0x7ff;
    cpu.r[2] = param;
    PC = rom[(update ? 0xcb8d : 0xcb7b) - 0x8200];
    for (i = 0; i < 100 && PC != play && PC != record; ++i)
        unsp_step(&cpu);
    check(PC == play || PC == record, "selector failed");
    return PC;
}

static void init(unsigned param)
{
    select_codec(param);
    RAM[1] = 0x8000;
    RAM[2] = 12;
    RAM[3] = RAM[4] = RAM[5] = 2;
    RAM[0x4c0] = INPUT;
    RAM[0x4c2] = 0x19f;
    if (param == 0x10) invoke(0x8254);
    if (param == 0x21) {
        RAM[0x72a] = 1;             /* one untrimmed 8-frame segment */
        RAM[0x72c] = 8;
        invoke(update ? 0xd1f0 : 0xd1bf);
    }
    invoke(update ? 0xc6eb : 0xc8c6);
}

static void output(unsigned start, unsigned count)
{
    check(start + count <= 0x800, "PCM buffer");
    check(fwrite(RAM + start, 2, count, pcm) == count, "PCM write");
}

/* Independently boot the ROM, send 14 frames over UART, and count actual
 * synthesis writes before the playback layer loads its refill length. */
static unsigned writes, refills, width_expected;
static void trace_pcm(void *ctx, uint16_t pc, uint16_t op)
{
    unsp_t *c = ctx;
    (void)op;
    if (refills >= 8) return;
    if (pc == 0xa387) ++writes;
    if (pc == (update ? 0xc0f2 : 0xc10b)) {
        check(writes == width_expected && c->r[1] == 60, "UART refill");
        writes = 0;
        ++refills;
    }
}

static void uart(unsigned width)
{
    static spce_t m;
    nc3000_link_t link;
    unsigned i;
    spce_init(&m, rom, 0x8200, 0x10000);
    memcpy(m.cpu.vec_area, rom + (0xfc00-0x8200), sizeof m.cpu.vec_area);
    m.cpu.vec_loaded = 1;
    m.cpu.r[7] = m.cpu.vec_area[2];
    n3_init(&link, &m, 200);
    width_expected = width;
    m.cpu.trace = trace_pcm;
    m.cpu.trace_ctx = &m.cpu;
    for (i = 0; i < 4000000 && m.cpu.r[7] != 0x823e; ++i) n3_run_steps(&link, 1);
    check(n3_link(&link) && n3_start(&link, 0x20), "UART handshake");
    /* 284F spends ~197k instructions at C55C before arming the ring. */
    for (i = 0; i < 500 && m.cpu.ram[0x729] != 280; ++i) n3_run_steps(&link, 1024);
    check(m.cpu.ram[0x729] == 280, "UART ring not armed");
    for (i = 0; i < 252; i += 14) {
        if (!n3_stream1(&link, 14, (const uint8_t *)stream+i)) {
            fprintf(stderr, "UART send %u pc=%04X flags=%04X state=%04X pos=%04X\n",
                    i, m.cpu.r[7], m.cpu.ram[0], m.cpu.ram[0x714], m.cpu.ram[0x728]);
            exit(1);
        }
    }
    check(n3_end(&link), "UART end");
    for (i = 0; i < 2000 && refills < 8; ++i) n3_run_steps(&link, 4096);
    if (refills != 8) {
        fprintf(stderr, "UART pc=%04X state=%04X refills=%u\n", m.cpu.r[7], m.cpu.ram[0], refills);
        exit(1);
    }
    fprintf(stderr, " uart=%ux%u/60", refills, width);
}

static void celp(unsigned param, unsigned frames)
{
    unsigned f, k, n, width = 0;
    static const unsigned bytes[] = {9, 12, 15, 18};
    init(param);
    for (f = 0; f < frames; ++f) {
        for (k = 0; k < 4; ++k) {
            invoke(dispatch);
            n = RAM[0x37e];
            if (!width) width = n;
            check(n == width && (n == 40 || n == 60), "subframe length");
            if (param == 0x20) {
                check(RAM[0x37b] == (k == 3 ? 1 : 4 + k), "S4872 state");
                check(2*(RAM[0x4c0]-INPUT)-RAM[0x37f] == f*18+bytes[k], "S4872 cursor");
            } else {
                check(RAM[0x4c0] == INPUT + 9*(f+1), "S600 cursor");
            }
            output(0x11e, n);
        }
    }
    fprintf(stderr, "99%02X frames=%u bytes=%u samples/sub=%u 04CC=%u",
            param, frames, frames*18, width, RAM[0x4cc]);
    if (param == 0x20) {
        /* Force one refill via the stock speed-control routine. The marker
         * detects untouched samples that end up copied into the next buffer. */
        unsigned i, stale = 0;
        if (frames >= 14) uart(width);
        init(param);
        invoke(update ? 0xc00a : 0xc023);
        RAM[0x4c3] = frames*9;
        RAM[0x4d5] = 0x600;
        RAM[0x4d6] = 60;
        for (i = 0; i < 60; i++) RAM[0x11e + i] = 0x5a5a;
        invoke(update ? 0xc0e7 : 0xc100);
        for (i = 40; i < 60; i++) stale += RAM[0x600+i] == 0x5a5a;
        fprintf(stderr, " marker_in_tail=%u", stale);
    }
    fprintf(stderr, "\n");
}

static void s200(unsigned groups, unsigned len)
{
    unsigned i, j, times, bits = 0, size;
    init(0x10);
    times = RAM[0x4d3];
    size = RAM[0x4d4];
    for (j = 0x4da; j <= 0x4df; ++j) bits += RAM[j];
    check(groups*bits <= (len-6)*8, "short S200 stream");
    check(times == 1 || times == 2, "S200 repeat");
    for (i = 0; i < groups; ++i) {
        for (j = 0; j < times; ++j) {
            invoke(dispatch);
            check(RAM[0x4cd] == size, "S200 size");
            output(0x19f, size);
        }
        check((RAM[0x4c0]-INPUT-4)*16 + RAM[0x4e4] == (i+1)*bits, "S200 cursor");
    }
    fprintf(stderr, "9910 id=%02u groups=%u bits=%u samples=%ux%u\n",
            stream[2], groups, bits, times, size);
}

/* Feed deterministic PCM into each encoder and pass its output to playback. */
static void record(void)
{
    unsigned p, i, n;
    unsigned table = update ? 0xbb8a : 0xbba3;
    for (p = 0; p < 6; ++p) {
        select_codec(0x80+p);
        invoke(update ? 0xc710 : 0xc8eb);
        RAM[0x4c0] = INPUT;
        for (i = 0; i < 256; ++i) RAM[0x19f+i] = (i%32)*512-8192;
        for (i = 0; i < 4; ++i) {
            cpu.r[1] = 0x19f + (i%2)*128;
            invoke(update ? 0xb5b7 : 0xb5d0);
        }
        n = rom[table-0x8200+p];
        check(stream[0] == 0x8004+p && RAM[0x4c0] == INPUT+1+4*n, "encoder size");
        init(0x40);
        check(RAM[0x43c] == table+6+16*p, "decoder row");
        for (i = 0; i < 3; ++i) invoke(dispatch);
        check(RAM[0x4c0] == INPUT+2+3*n, "decoder cursor");
        printf("99%02X header=%04X words/128=%u row=%04X\n", 0x80+p, stream[0], n, RAM[0x43c]);
    }
}

int main(int argc, char **argv)
{
    FILE *fp;
    unsigned i, p, count, len;
    if (argc < 3) return 2;
    fp = fopen(argv[1], "rb");
    check(fp && fread(rom, 2, 0x7e00, fp) == 0x7e00, "ROM read");
    fclose(fp);
    cpu.rom = rom;
    cpu.rom_base = 0x8200;
    cpu.rom_end = 0x10000;
    cpu.win = stream;
    cpu.win_base = INPUT;
    cpu.win_end = INPUT + sizeof(stream)/2;
    cpu.ld_sets_flags = 1;
    update = rom[4] == 0x284f;
    check(rom[4] == 0x283d || update, "ROM version");
    dispatch = update ? 0xc757 : 0xc94b;
    if (!strcmp(argv[2], "scan")) {
        for (i = 0; i < 256; i++) {
            unsigned dest = select_codec(i);
            printf("%02X %u %04X\n", i, RAM[0x4ce], dest);
        }
        return 0;
    }
    if (!strcmp(argv[2], "record")) { record(); return 0; }
    if (argc != 6) return 2;
    p = strtoul(argv[2], NULL, 16);
    count = strtoul(argv[3], NULL, 10);
    fp = fopen(argv[4], "rb");
    check(fp != NULL, "sample read");
    len = fread(stream, 1, sizeof(stream), fp);
    fclose(fp);
    check(count && count <= sizeof(stream), "count");
    pcm = fopen(argv[5], "wb");
    check(pcm != NULL, "open PCM");
    if (p == 0x10) {
        check(len >= 8 && stream[2] >= 1 && stream[2] <= 11, "S200 header");
        s200(count, len);
    } else {
        check(p == 0x20 || p == 0x21 || p == 0x22, "mode");
        check(count*18 <= len && (p != 0x21 || count == 8), "frame count");
        celp(p, count);
    }
    check(fclose(pcm) == 0, "close PCM");
    return 0;
}
