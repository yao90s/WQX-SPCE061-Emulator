/* From the project root:
 * gcc -std=c99 -O2 -Werror=array-bounds -Iemu -Ihost test/volume.c \
 *     host/nc3000_dsp.c emu/spce061a.c emu/unsp.c -o out/volume.exe
 * out/volume.exe
 */
#include <assert.h>
#include <string.h>
#include "nc3000_dsp.h"

int main(void)
{
    static spce_t m;
    nc3000_link_t link;
    for (unsigned level = 0; level <= UINT8_MAX; ++level) {
        memset(&m, 0, sizeof m);
        /* Masking the host address into DSP RAM would give a bogus cap. */
        m.cpu.ram[0x0A98 & 0x7FF] = 1;
        n3_init(&link, &m, 0);
        link.gap = 0; /* Inspect both UART bytes before the DSP runs. */
        assert(n3_volume(&link, (uint8_t)level));
        assert(m.uart_rx_head == 2);
        assert(m.uart_rx_fifo[0] == 0x44);
        assert(m.uart_rx_fifo[1] == (level < 16 ? level : 15));
    }
    assert(!n3_stream2(&link, NULL));
    assert(!n3_stream1(&link, 256, (const uint8_t *)""));
    assert(!n3_stream1(&link, 1, NULL));
    assert(m.uart_rx_head == 2);
    /* With the playback gate open, the override replaces natural edges. */
    spce_init(&m, 0, 0, 0);
    n3_init(&link, &m, 0);
    m.cpu.ram[0] = 0x1000;
    m.cpu.r[7] = 0x100;
    unsp_write(&m.cpu, 0x702a, 0xa8);
    unsp_write(&m.cpu, 0x700b, 0x30);
    unsp_write(&m.cpu, 0x700a, 0xfffc);
    unsp_write(&m.cpu, 0x7016, 0x8000);
    n3_run_steps(&link, 16);
    assert(spce_audio_avail(&m) == 2);
    link.fire_every = 4;
    link.no_hold = 1;
    n3_run_steps(&link, 16);
    assert(spce_audio_avail(&m) == 6);
    return 0;
}
