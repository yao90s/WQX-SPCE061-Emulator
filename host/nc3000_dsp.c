/* nc3000_dsp.c - host-side model of the NC3000's SPCE061A link (see .h). */
#include <string.h>
#include "nc3000_dsp.h"

/* ---- chip -> host ------------------------------------------------------ */
static void rx_cb(void *ctx, uint8_t byte)
{
    nc3000_link_t *l = (nc3000_link_t *)ctx;
    if ((uint32_t)(l->rx_head - l->rx_tail) >= N3_RXQ) {
        l->rx_overrun++;
        return;
    }
    l->rx[l->rx_head++ % N3_RXQ] = byte;
}

void n3_init(nc3000_link_t *l, spce_t *m, uint32_t gap)
{
    memset(l, 0, sizeof *l);
    l->m = m;
    l->gap = gap ? gap : 40;
    l->fire_every = 1538;               /* instructions per output sample */
    m->uart_tx = rx_cb;
    m->uart_tx_ctx = l;
}

void n3_flush_rx(nc3000_link_t *l)
{
    l->rx_tail = l->rx_head;
}

/* ---- execution with the audio clock the real host provides ------------- */
static void audio_pace(nc3000_link_t *l)
{
    spce_t *m = l->m;

    /* The host owns the DAC clock (NC3000 emulator: see audio_off in the .h). */
    if (l->audio_off)
        return;
    /* The chip only opens the audio gate (bit12 of [0x0000]) once a stream is
     * running; until then TimerA must not fire, exactly like the real board
     * where the decoder has not armed it yet. */
    if (!(m->cpu.ram[0x0000] & 0x1000u))
        return;
    if (++l->fire_count < l->fire_every)
        return;
    if (l->no_hold) {                    /* data-driven: fire unconditionally */
        l->fire_count = 0;
        spce_timer_fire_audio(m);
        return;
    }
    /* Do not let the FIQ run past the end of the output half it is playing. */
    {
        uint16_t rp = m->cpu.ram[0x04C1], len = m->cpu.ram[0x04CD];
        if ((uint16_t)(rp - 0x019Fu) < len) {
            l->fire_count = 0;
            spce_timer_fire_audio(m);
        } else {
            l->fire_count = l->fire_every;   /* retry soon */
            l->fires_held++;
        }
    }
}

void n3_run_steps(nc3000_link_t *l, uint32_t steps)
{
    uint32_t i;
    for (i = 0; i < steps; i++) {
        spce_poll_irq(l->m);
        unsp_step(&l->m->cpu);
        if (l->tick_div <= 1 || (l->steps % l->tick_div) == 0)
            spce_tick(l->m, 1);
        audio_pace(l);
        l->steps++;
    }
}

void n3_run(nc3000_link_t *l, uint32_t steps)
{
    n3_run_steps(l, steps);
}

/* ---- BIOS primitives --------------------------------------------------- */

/* $FABE: the firmware polls IO 0x0E bit4 and gives up after ~0xFF*0xFF tries.
 * That pin is wired to the 061's ready output (port B bit14). */
int n3_ready(nc3000_link_t *l)
{
    uint32_t i;
    for (i = 0; i < 512; i++) {
        if (!n3_busy(l))
            return 1;
        n3_run_steps(l, 64);
    }
    l->timeouts++;
    return 0;
}

/* $FB1C: poll the UART's TxRDY (P_IOX side is instant here) then hand the
 * byte to the chip's receive FIFO. */
int n3_send(nc3000_link_t *l, uint8_t b)
{
    l->hist[3] = l->hist[2]; l->hist[2] = l->hist[1];
    l->hist[1] = l->hist[0]; l->hist[0] = b;
    spce_uart_rx(l->m, b);
    l->sent++;
    n3_run_steps(l, l->gap);
    return 1;
}

/* $FB49: poll for a byte from the chip.  The firmware's loop counters
 * (X=0xFF, Y=0xFF) bound the wait; we translate that into instructions. */
int n3_recv(nc3000_link_t *l, uint8_t *b)
{
    uint32_t tries;
    for (tries = 0; tries < 512; tries++) {
        if (l->rx_head != l->rx_tail) {
            *b = l->rx[l->rx_tail++ % N3_RXQ];
            l->recvd++;
            return 1;
        }
        n3_run_steps(l, 128);
    }
    l->timeouts++;
    return 0;
}

/* ---- command wrappers -------------------------------------------------- */

static int send2(nc3000_link_t *l, uint8_t a, uint8_t b)
{
    if (!n3_ready(l)) return 0;
    if (!n3_send(l, a)) return 0;
    if (!n3_send(l, b)) return 0;
    return 1;
}

/* $F9E9: 0xBB 0x0A -> expect 0xBB 0xFA.  The firmware retries the whole
 * handshake up to 0x0A times, and waits for the ready line before it. */
int n3_link(nc3000_link_t *l)
{
    int attempt;
    for (attempt = 0; attempt < 10; attempt++) {
        uint8_t a = 0, b = 0;
        n3_flush_rx(l);
        if (!send2(l, 0xBB, 0x0A)) continue;
        n3_run_steps(l, l->gap * 4);
        if (!n3_recv(l, &a) || a != 0xBB) continue;
        if (!n3_recv(l, &b) || b != 0xFA) continue;
        return 1;
    }
    return 0;
}

/* $FA44 / $FCF3: 0xAA 0x00 is the *stop with ack* command; the chip answers
 * 0xAA 0x00 (CE80 handler) once it is not in the direct-play state. */
int n3_stop_ack(nc3000_link_t *l)
{
    int tries;
    uint8_t a = 0, b = 0;
    n3_flush_rx(l);
    if (!send2(l, 0xAA, 0x00)) return 0;
    for (tries = 0; tries < 64; tries++) {
        n3_run_steps(l, 256);
        while (l->rx_head != l->rx_tail) {
            uint8_t x = l->rx[l->rx_tail++ % N3_RXQ];
            if (a == 0) a = x; else { b = x; }
            if (a == 0xAA && b == 0x00) return 1;
            if (a != 0xAA) { a = 0; b = 0; }
        }
    }
    l->timeouts++;
    return 0;
}

/* $FA71: 0xAA 0x01 - sleep, no ack. */
int n3_sleep(nc3000_link_t *l)
{
    return send2(l, 0xAA, 0x01);
}

/* $FA83: 0xAA 0x02 - end, no ack (opens the decode gate in stream mode). */
int n3_end(nc3000_link_t *l)
{
    if (!send2(l, 0xAA, 0x02)) return 0;
    n3_run_steps(l, l->gap * 8);
    return 1;
}

/* $FA98: 0xAA 0x03 is "end with ack"; the chip answers 0xAA 0x00 when its
 * status word still has bit10 set, otherwise the host's wait times out (the
 * real firmware treats that as a soft error and goes to its error path). */
int n3_end_ack(nc3000_link_t *l)
{
    int tries;
    uint8_t a = 0, b = 0;
    n3_flush_rx(l);
    if (!send2(l, 0xAA, 0x03)) return 0;
    for (tries = 0; tries < 64; tries++) {
        n3_run_steps(l, 256);
        while (l->rx_head != l->rx_tail) {
            uint8_t x = l->rx[l->rx_tail++ % N3_RXQ];
            if (a == 0) a = x; else b = x;
            if (a == 0xAA && b == 0x00) return 1;
            if (a != 0xAA) { a = 0; b = 0; }
        }
    }
    l->timeouts++;
    return 0;
}

/* $FAE3: 0x99 <param> - decoder start. */
int n3_start(nc3000_link_t *l, uint8_t param)
{
    return send2(l, 0x99, param);
}

/* $FAEE: 0x44 <min(level, RAM[0x0A98])>. */
int n3_volume(nc3000_link_t *l, uint8_t level)
{
    uint16_t max = l->m->cpu.ram[0x0A98];
    if (max && level > max)
        level = (uint8_t)max;
    return send2(l, 0x44, level);
}

/* $FB01: 0x55 is the speed command; the firmware maps the index through a
 * five-entry table at 0xFB16 and clamps the index to 4. */
int n3_speed(nc3000_link_t *l, uint8_t idx)
{
    static const uint8_t tbl[5] = { 0x06, 0x09, 0x0C, 0x0F, 0x12 };
    if (idx > 4) idx = 4;
    return send2(l, 0x55, tbl[idx]);
}

/* bank0B $9AFA..$9B0F: 0x11 0x01 <count> */
int n3_tts_header(nc3000_link_t *l, uint8_t count)
{
    if (!n3_ready(l)) return 0;
    if (!n3_send(l, 0x11) || !n3_send(l, 0x01) || !n3_send(l, count)) return 0;
    n3_run_steps(l, l->gap * 2);
    return 1;
}

/* bank0B $9B27..$9B63: 0x11 0x03 <r3> <cnt> <r4> for one syllable record. */
int n3_tts_record(nc3000_link_t *l, uint8_t r3, uint8_t cnt, uint8_t r4)
{
    if (!n3_ready(l)) return 0;
    if (!n3_send(l, 0x11) || !n3_send(l, 0x03)) return 0;
    if (!n3_send(l, r3) || !n3_send(l, cnt) || !n3_send(l, r4)) return 0;
    n3_run_steps(l, l->gap * 2);
    return 1;
}

/* $FC7D: 0x33 + 15 payload bytes (STREAM_CMD2). */
int n3_stream2(nc3000_link_t *l, const uint8_t *blk15)
{
    int i;
    if (!n3_ready(l)) return 0;
    if (!n3_send(l, 0x33)) return 0;
    for (i = 0; i < 15; i++)
        if (!n3_send(l, blk15[i])) return 0;
    n3_run_steps(l, l->gap * 2);
    return 1;
}

/* $FCB6: 0x22 + length byte + payload (STREAM_CMD1). */
int n3_stream1(nc3000_link_t *l, uint16_t len, const uint8_t *payload)
{
    uint16_t i;
    if (!n3_ready(l)) return 0;
    if (!n3_send(l, 0x22) || !n3_send(l, (uint8_t)len)) return 0;
    for (i = 0; i < len; i++)
        if (!n3_send(l, payload[i])) return 0;
    n3_run_steps(l, l->gap * 2);
    return 1;
}
