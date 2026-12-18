# WQX SPCE061A 模拟器

用 C99 模拟凌阳 SPCE061A 的 µ’nSP CPU、定时器、中断、串口、端口和音频输出。在电脑上运行从文曲星 NC3000 提取的 `061.dat`，可以用主机协议驱动固件解码语音、合成音乐，也可以把模拟器接到自己的 6502 主机上。

本仓库提供独立核心、命令行工具和测试。需要液晶、键盘、系统菜单和完整整机体验，请前往 [NC2000 的 nc3000 分支](https://github.com/yao90s/NC2000/tree/nc3000)。两个仓库各自维护源码。

## 选择入口

| 想做的事 | 从这里开始 | 所需文件 |
|---|---|---|
| 验证 CPU 外设和音量边界 | [基础测试](#基础测试) | 无需固件 |
| 先听一段语音 | [A1600 内核解码](#a1600-内核解码) | 仓库内的 `testdata/t09_a.a16` |
| 验证主机协议、DAC 和 WAV | [运行固件自检](#运行固件自检) | 自备 283D 版 `061.dat` |
| 查固件支持的格式、生成反汇编和试听文件 | [283D 与 284F 音频格式复核](docs/061-codecs.md) | `061.dat`，可选 NAND 固件和凌阳 Demo |
| 导出原机歌曲 | [MS01 音乐](#ms01-音乐) | `061.dat` 和原机 MS01 乐谱 |
| 调试单词发音、研究串口通信 | [主机接入与诊断](#主机接入与诊断) | 固件和相应语音数据或协议记录 |

## 环境准备

示例在仓库根目录执行。Windows 可使用 PowerShell 和 MinGW-w64 GCC。Linux 下使用 GCC，将命令中的路径分隔符改为 `/`，去掉可执行文件的 `.exe` 后缀并用 `./` 运行。自动测试脚本可直接在两种系统上使用。

```powershell
git clone https://github.com/yao90s/WQX-SPCE061-Emulator.git
Set-Location WQX-SPCE061-Emulator
New-Item -ItemType Directory -Force build, rom | Out-Null
gcc --version
```

编译 C 程序需要 GCC。运行自动测试需要 Python 3，转换固件需要 Node.js。仓库不提供完整的 `061.dat`、NAND 升级镜像和原机乐谱。请使用自己设备提取的文件。

### 基础测试

```powershell
python test/verify.py
```

该脚本在临时目录编译测试程序，检查 C 和 Python 模型的 65,536 种 DAC 输入、两个输出通道、定时锁存、禁用与重启、所有 256 种音量字节、串口包长度和 I2S 调度。可以用 `--cc` 指定 GCC 路径。

### A1600 内核解码

```powershell
gcc -std=c99 -O2 -DNO_ALSA -Iemu emu/main_linux.c emu/unsp.c emu/a1600.c emu/a1600_image.c -o build/a1600play.exe
.\build\a1600play.exe -o build\voice.wav testdata\t09_a.a16
```

打开 `build/voice.wav` 即可试听。此工具运行仓库内置的解码内核，直接导出 8 kHz PCM。验证串口协议、定时器和 DAC 时，请运行下面的固件自检。

## 运行固件自检

把 64 KiB 的 `061.dat` 放到 `rom/`。转换脚本从镜像起始位置读取 32,256 个小端字，映射到 `0x8200–0xFFFF`。先用一条命令运行完整回归，脚本会自行生成临时固件数组。

```powershell
python test/verify.py --rom rom/061.dat
```

这套回归以 283D 固件为基准，核对 ROM 标识、协议应答、音频变化、10 位量化、WAV 字节率和单词探针的输入边界。其他版本的地址、时序或参考波形可能不同。

要保留自检程序和 WAV，可手动生成数组并编译。更换固件后请重新转换和编译。

```powershell
node tools/mk_fw_c.js rom/061.dat build/fw.c
gcc -std=c99 -O2 -Iemu -Ihost host/nc3000_conformance.c host/nc3000_dsp.c emu/spce061a.c emu/unsp.c build/fw.c -o build/check.exe
.\build\check.exe testdata\t09_a.a16 build\check.wav
```

使用 283D 和仓库样本时，预期看到 `23 passed, 0 failed`。本次测试导出 78,167 个单声道采样点，采样率 31,958 Hz。统计中的 `timeouts` 包含协议等待无应答的次数，自检结果以各项断言及程序退出码为准。

### 对比历史参考音频

```powershell
gcc -std=c99 -O2 -Iemu emu/main_linux_fwstream.c emu/spce061a.c emu/unsp.c build/fw.c -o build/fwstream.exe
.\build\fwstream.exe testdata\t09_a.a16 build\stream.wav 120000000
```

`fwstream` 和协议自检采用不同的主机发送流程。历史文件 [reference_fwstream_t09a.wav](testdata/reference_fwstream_t09a.wav) 记录了原始写入值。`test/verify.py` 先对齐新输出开头的 85 个静音采样点，再把参考值量化为 10 位。此次在 76,700 个采样点中有 76,632 个完全相同，其余 68 个相差一个量化级。保留历史文件便于复查。

## MS01 音乐

准备好上一节的 `build/fw.c`，把原机 `/midi/` 目录中第一首歌曲复制为 `build/song.mid`。这里的 `.mid` 是 NC3000 使用的 MS01 乐谱，普通标准 MIDI 文件需要另行转换。

```powershell
gcc -std=c99 -O2 -DMS01_061_ONLY -Iemu -Ihost emu/main_linux_ms01.c host/nc3000_dsp.c emu/spce061a.c emu/unsp.c build/fw.c -o build/ms01.exe
.\build\ms01.exe build\song.mid build\preview.wav -t 8 -v 11 -s 2
.\build\ms01.exe build\song.mid build\song.wav
```

| 参数 | 含义 |
|---|---|
| `-t 8` | 最多导出 8 秒。省略后等待固件停止写入 DAC2，默认指令预算约 50 秒 |
| `-v 11` | 音量档位 0–15，工具默认 8 |
| `-s 2` | 速度索引 0–4，默认 2 |
| `-fw nand` | 使用下方双固件构建中包含的升级镜像 |

本次使用 283D 和原机第一首歌，完整发送 1,067 字节乐谱，得到 1,801,163 个采样点，约 28.22 秒，采样率 63,833 Hz。播放期间没有新写入时 DAC 保持上一输出。导出工具通过固件实际写入判断结束，并去掉等待结束确认产生的尾音。

如需对比 NAND 版，请先将已去交织的升级镜像放到 `build/upgrade.bin`，再编译双固件版本。

```powershell
node tools/mk_fw_c.js build/upgrade.bin build/fw_nand.c firmware_061_nand
gcc -std=c99 -O2 -Iemu -Ihost emu/main_linux_ms01.c host/nc3000_dsp.c emu/spce061a.c emu/unsp.c build/fw.c build/fw_nand.c -o build/ms01-both.exe
.\build\ms01-both.exe build\song.mid build\nand.wav -fw nand -t 2
```

## 固件支持的格式

283D 和 284F 的 `99` 命令分派一致。下表是串口字节，数字均为十六进制。

| 命令 | 格式 | 如何识别 |
|---|---|---|
| `99 00` | MS01 | NC3000 乐谱 |
| `99 10` | S200 | 流头选择 11 档之一，800–3360 bit/s |
| `99 20` | S480 / S720 | 共用 S4872 内核，18 字节帧的首字节高四位分别为 1、2 |
| `99 21` / `99 22` | S600 | 前者按 TTS 记录拼接，后者读取连续帧 |
| `99 40` | A1600 | 由码流头选择档位 |
| `99 80` 至 `99 85` | DVR1600 录音 | 已验证 10、12、14、16、20、24 kbit/s 编码内核 |

**S720 能解码，但原固件播放有缺陷。** 两版固件都只合成 40 点，却按 60 点复制，导致每个子帧混入 20 个未更新的 RAM 字。模拟器保留原行为。详见 [S720 对照实验](docs/S720-playback.md) 和 [格式与反汇编复核](docs/061-codecs.md)。

自备 `rom/061.dat` 后，运行 `python tools/codec_audit.py --cc gcc` 即可生成 283D 反汇编、扫描全部 256 个启动参数并验证 S200 等内核。双版本和外部样本的准备方法见上面的复核文档。

## S600 单词发音

如果手上有从 `celp_data` 提取的连续 S600 原始帧，可以用模式 27 走固件的串口解码路径。每帧 18 字节。模式 27 用 `99 21` 加一条 TTS 记录，按串口包分块发送。将样本放在 `build/word.vnt`，下面的命令最多取 200 帧。模式 27 从流文件读取数据，公共入口仍需一个记录数为零的两字节文件。

```powershell
gcc -std=c99 -O2 -Iemu -Ihost host/nc3000_word.c host/nc3000_dsp.c emu/spce061a.c emu/unsp.c build/fw.c -o build/word.exe
[System.IO.File]::WriteAllBytes((Join-Path $PWD 'build/empty.bin'), [byte[]](0, 0))
.\build\word.exe build\empty.bin build\word.wav 27 build\word.vnt 0x21 200 0
```

使用本地 200 帧测试数据时，日志显示 `fed=3600/3600`，导出 195,264 个采样点，约 5.31 秒。工具保留语音内部的停顿，去掉最后一次有效锁存之后的等待时间。

## 主机接入与诊断

[host/nc3000_conformance.c](host/nc3000_conformance.c) 展示了固件映射、向量表、启动、握手、送数和停止的完整顺序。[host/nc3000_dsp.h](host/nc3000_dsp.h) 列出了主机接口。

| 操作 | 协议或接口 |
|---|---|
| 建立连接 | `n3_link()` 发送 `BB 0A`，期望收到 `BB FA` |
| 设置音量和速度 | `n3_volume()` 发送 `44` 与档位，`n3_speed()` 将索引映射到 `06/09/0C/0F/12` |
| 选择解码器 | `n3_start()` 发送 `99`，参数 `00` 为 MS01，`21` 为 S600，`40` 为 A1600 |
| 发送数据 | 等待 `n3_busy()` 返回假。`n3_stream2()` 发送 15 字节，`n3_stream1()` 使用一字节长度，建议每包载荷不超过 15 字节 |
| 停止与休眠 | `n3_stop_ack()` 等待 `AA 00` 应答，`n3_sleep()` 发送 `AA 01` |

**地址边界**　061 内部 RAM 只有 `0x0000–0x07FF` 共 2,048 个字。`0x0A98` 属于 6502 主机，独立版按照 283D 的 16 项音量表限制档位。读取 `0x8200` 和 `0x8204` 等映射地址请使用 `unsp_read()`。

**音频输出**　`0x7016` 对应 DAC2，`0x7017` 对应 DAC1。两路分别保存高 10 位，`0x702A` 选择直接更新、Timer A、Timer B 或任一定时器触发。NC3000 单声道取 DAC2，PCM 为 `(value & 0xFFC0) - 32768`，有效范围为 −32768 到 32704。有效播放时写零代表负峰值，关闭输出后会抑制残留零码。

- 默认用 `spce_audio_avail()` 和 `spce_audio_get()` 读取环形缓冲区。设置 `audio_sink` 后，锁存后的 PCM 直接交给回调。`io_trace` 用于观察原始寄存器写入。
- 默认 `fire_every = 0`，按固件配置推进 Timer A。诊断用的手动节拍会在播放期间接管 Timer A，避免重复计时。
- [nc3000_word.c](host/nc3000_word.c) 用于 S600 单词诊断。实验模式 10 一次可写 1–31 个完整帧。模式 12 检查连续 18 个 RAM 字，模式 13 和 14 分别限制载荷与前导字节，模式 22 需要至少一个完整帧。
- [s200_probe.c](host/s200_probe.c) 可跟踪解码环与音量寄存器。[wire_replay.c](host/wire_replay.c) 可回放主机发送记录。直接采集解码器内部 RAM 的实验模式会保留原始精度。
- [STM32 入口](emu/main_stm32.c) 需要板级 HAL 工程和 `main.h`。本次在电脑上验证了 I2S 调度逻辑，尚未在 STM32 开发板上测量实时性能或模拟输出电平。

## 源码与资料

| 目录 | 内容 |
|---|---|
| [emu](emu) | CPU、SPCE061A 外设、Python 模型、命令行与 STM32 入口 |
| [host](host) | 主机协议、自检、语音和串口探针 |
| [test](test) · [testdata](testdata) | 自动测试、A1600 样本和历史参考波形 |
| [tools](tools) | 固件转换、ROM 辅助工具和反汇编器 |
| [docs](docs) | [使用指南](docs/SPCE061A模拟器_使用指南.md)、[代码解析](docs/SPCE061A模拟器_代码解析.md)、[协议对照](docs/NC3000-061协议对照.md)、[通讯协议详解](docs/SPCE061A与主机通讯协议.md) |
| 固件研究 | [格式与入口](docs/061-codecs.md)、[S720 播放问题](docs/S720-playback.md) |

## 许可

µ’nSP CPU 核心移植自 MAME 的 SunPlus µ’nSP 实现，原作者包括 Segher Boessenkool、Ryan Holtz 和 David Haywood。参考源码见 [ref/mame_unsp](ref/mame_unsp)。本项目按 [GPL-2.0-or-later](LICENSE) 发布。
