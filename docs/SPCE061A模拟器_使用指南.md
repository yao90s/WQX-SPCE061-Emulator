# SPCE061A 模拟器使用指南

## 1. 选择运行方式

在仓库根目录执行命令。Windows 可用 PowerShell 和 MinGW-w64 GCC。固件、升级镜像和外部 Demo 需要自行准备。编译各播放器的完整命令见 [README](../README.md)。

| 目的 | 入口 | 需要的输入 |
|---|---|---|
| 验证 CPU 外设与 DAC | `python test/verify.py` | GCC、Python 3 |
| 只解 A1600 到 8 kHz PCM | [内核播放器](../README.md#a1600-内核解码) | 仓库样本 `testdata/t09_a.a16` |
| 验证串口、定时器和音频 | `python test/verify.py --rom rom/061.dat` | 283D 固件，预期 23 项协议自检通过 |
| 反汇编和核对格式 | `python tools/codec_audit.py --cc gcc` | [固件与可选样本](061-codecs.md#复现) |
| 比较 S720 原播放和每次取 40 点的效果 | [S720 实验](S720-playback.md#4-复现与试听) | 固件、外部 S48 / S72 样本 |
| 导出乐谱或单词 | [MS01](../README.md#ms01-音乐) / [S600](../README.md#s600-单词发音) | 固件和相应原始数据 |

## 2. 先识别输入

文件扩展名不足以选择解码器。下面的头部和容器对应已检查的样本。协议字节以十六进制表示。

- **S200** 用 `99 10`。一般品质教材样本的 `.vnt` 以小端 32 位长度和 16 位档号 `08 00` 开始。发送时保留头部，位流从偏移 6 开始。11 档的组长和输出点数见[档位表](061-codecs.md)。
- **A1600** 用 `99 40`。高品质教材样本以 `07 80` 开始，对应 16 kbit/s。只需该内核时可按 [a1600.h](../emu/a1600.h) 接入，编译 `unsp.c`、`a1600.c` 和 `a1600_image.c` 即可。
- **S480 和 S720** 都用 `99 20`。先按容器剥离头尾，再逐帧检查 18 字节对齐和首字节高四位。S480 为 1，S720 为 2。S720 每帧合成 160 点，但两版固件播放层按 240 点取数。要听内核有效样本，可用格式验证脚本生成的 `celp_3.S72.wav`。
- **S600** 的 `celp_data` 可以提取为 18 字节连续帧。`99 21` 配合 TTS 头、记录和语音数据。单词工具模式 27 使用一条记录。`99 22` 直接读帧。自命名为 `word.vnt` 的原始帧文件没有 S200 教材头。
- **MS01** 用 `99 00`。原机乐谱使用 `.mid` 扩展名，标准 MIDI 需要先转换。
- **录音** 的 `99 80` 至 `99 85` 进入 DVR1600 编码分支。已用确定性 PCM 验证六个档位，未测试麦克风采集。

## 3. 接入自己的主机

将 [CPU](../emu/unsp.c)、[外设](../emu/spce061a.c)、[主机接口](../host/nc3000_dsp.c) 与固件数组编入程序。生成数组需要 Node.js。

```powershell
New-Item -ItemType Directory -Force build | Out-Null
node tools/mk_fw_c.js rom/061.dat build/fw.c
```

以下最小程序从复位向量启动并握手。`0x823E` 是这两版的等待地址，换其他固件时需重新核对。保存为 `build/link.c`。

```c
#include <string.h>
#include "nc3000_dsp.h"
extern const uint16_t firmware_061[];
static spce_t dsp;
static nc3000_link_t bus;

int main(void)
{
    spce_init(&dsp, firmware_061, 0x8200, 0x10000);
    memcpy(dsp.cpu.vec_area, firmware_061 + (0xFC00 - 0x8200),
           sizeof dsp.cpu.vec_area);
    dsp.cpu.vec_loaded = 1;
    dsp.cpu.r[7] = dsp.cpu.vec_area[2];
    n3_init(&bus, &dsp, 200);
    for (unsigned i = 0; i < 4000000 && dsp.cpu.r[7] != 0x823E; ++i)
        n3_run_steps(&bus, 1);
    if (dsp.cpu.r[7] != 0x823E) return 1;
    return n3_link(&bus) ? 0 : 2;
}
```

```powershell
gcc -std=c99 -O2 -Iemu -Ihost build/link.c build/fw.c host/nc3000_dsp.c emu/spce061a.c emu/unsp.c -o build/link.exe
.\build\link.exe
$LASTEXITCODE
```

返回 0 表示握手成功，1 表示没有到达等待地址，2 表示未收到预期应答。复位时重新执行初始化。使用可选 JIT 时，重新初始化前调用 `n3_jit_reset()`。在整机中，主机应按自身固件时序发出握手，避免桥接代码重复发送。

## 4. 发送和取音频

1. 将主机串口数据、READY、反向流控和 `/RESET` 接到相应接口。复位后自检与睡眠后重新握手的区别见[协议详解](SPCE061A与主机通讯协议.md)。
2. 完成握手后设置音量和速度，例如 `n3_volume(&bus, 8)` 和 `n3_speed(&bus, 2)`。检查各函数返回值。速度索引 2 在线上对应 `55 0C`。
3. 用 `n3_start()` 选择模式。等 READY 低并确认接收环初始化完毕。`99 20` 的初始配额为 280 字，参见 [s720_trace.c](../host/s720_trace.c)。
4. `n3_stream2()` 每包发 15 字节，`n3_stream1()` 发 `22`、长度与数据，建议每包载荷不超过 15 字节。语音帧可跨包。S720 探针每包送 14 字节，短流送完用 `n3_end()` 发 `AA 02`。长流要在播放中按 READY 和剩余配额续包。
5. 持续调用 `n3_run_steps()`，默认 `fire_every = 0` 由定时器驱动。按 `spce_audio_avail(&dsp)` 逐点调用 `spce_audio_get(&dsp, &sample)`，其中 `sample` 类型为 `int16_t`。也可安装 `audio_sink` 回调，避免环缓冲溢出。完整例子见 [nc3000_conformance.c](../host/nc3000_conformance.c)。
6. `n3_end_ack()` 只有在播放结束状态才收到应答。主动停止用 `n3_stop_ack()`，休眠后重新握手。

## 5. 采样率与移植

默认 `fosc` 为 49.152 MHz。导出 WAV 时按播放中的 `spce_dac_sample_rate()` 写入采样率。默认设置下观测到 A1600、S200、S480/S720 为 31,958 Hz，S600 单词为 36,790 Hz，MS01 为 63,833 Hz。内核 PCM 和 DAC 锁存输出的采样率不同。

NC3000 单声道取 DAC2（`0x7016`）的高 10 位。`io_trace` 记录原始写入，`audio_sink` 接收锁存后的 PCM。两者的数量和精度都可能不同。移植 [STM32 入口](../emu/main_stm32.c) 需要自己的 HAL、板级引脚和 I2S 配置。桌面测试覆盖 I2S 调度，未验证硬件实时性能。更多细节见[代码解析](SPCE061A模拟器_代码解析.md)。
