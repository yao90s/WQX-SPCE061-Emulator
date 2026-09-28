# SPCE061A 模拟器 + 播放器（并入 NC3000 固件研究项目）

这个目录把两件工作接在一起：

1. **SPCE061A 模拟器/播放器**（原 `Documents\Codex\2026-09-21\ce` 那条线的成果）——
   `emu/` 里的 µ'nSP 核心 + 外设模型 + 061.dat 固件、A1600/MS01 播放器、STM32F407 Keil 工程。
2. **NC3000 主控侧协议**（本仓库 `info/NC3KSYSNOR.nor` 的反汇编成果）——
   `host/` 里按主控固件逐条复刻的驱动 + 一致性自检。

两者合起来才有了**"主控怎么跟 061 说话"**的完整证据链：以前只有上位机头文件
`V6100_061.h` 的命令表，现在有主控固件里的真实时序、握手和状态判断。

## 目录

```
emu/    µ'nSP CPU 核心 + SPCE061A 外设模型 + 各平台宿主程序
        unsp.c/.h          CPU 核心（MAME 语义 + MULS），C99
        spce061a.c/.h      外设（TimerA/B FIQ、UART IRQ7、端口、DAC/ADC）
        unspemu.py         同语义的 Python 解释器
        firmware_061.c     061.dat 映像（0x8200-0xFFFF）
        a1600*.c/.h        A1600 解码内核与播放器
        main_linux_ms01.c  MS01 音乐播放器（跑 061.dat 真机固件 + 主控协议；
                           旧版那种"链接 SDK 示例 MS01.S37 映像"的做法已删除）
        main_*.c           各平台 main（Linux/STM32）
rom/    061.dat（原始 64KB 映像）
host/   NC3000 侧：nc3000_dsp.[ch]、nc3000_conformance.c、diag_start.c
testdata/ t09_a.a16 + 上一线程的参考 WAV
build/  本地编译产物（TCC）
docs/   NC3000-061 协议对照报告、线程原始导出
```

## 构建与自检（本机用 TCC，已验证）

```powershell
$tcc = "C:\Users\YYGSM\Documents\work\WQX_NC3K_SYS\toolchain\tcc\tcc.exe"

# 1) NC3000 ↔ 061 协议一致性自检（22 项）+ 音频回归
& $tcc -O2 -I emu -o build\nc3000_conformance.exe host\nc3000_dsp.c `
       host\nc3000_conformance.c emu\spce061a.c emu\unsp.c emu\firmware_061.c
.\build\nc3000_conformance.exe testdata\t09_a.a16 build\nc3000_t09a.wav

# 2) 整机模拟器（跑固件 + 用主控同样的流协议放 A1600）
& $tcc -O2 -I emu -o build\fwstream.exe emu\main_linux_fwstream.c `
       emu\spce061a.c emu\unsp.c emu\firmware_061.c

# 3) A1600 命令行播放器（黑盒跑 a1600 映像）
& $tcc -O2 -I emu -o build\a1600play.exe emu\main_linux.c emu\unsp.c emu\a1600.c emu\a1600_image.c

# 4) MS01 音乐播放器：模拟器加载真机 061 固件 + 主控协议（不再用 SDK 示例映像）
& $tcc -O2 -I emu -I host -o build\ms01play.exe emu\main_linux_ms01.c `
       host\nc3000_dsp.c emu\spce061a.c emu\unsp.c emu\firmware_061.c host\firmware_061_nand.c
.\build\ms01play.exe 1 out\音乐1.wav                    # 原机第 1 首，整曲
.\build\ms01play.exe 1 out\音乐1_8s.wav -t 8            # 只取前 8 秒
.\build\ms01play.exe 1 out\音乐1_nand.wav -fw nand      # 换 NAND 里的 升级061.bin
.\build\ms01play.exe "..\out\midi_orig\NC3000原机的midi\音乐1.mid" out.wav
```

Keil（STM32F407VGT6）工程在原来的 `test_061` 里，两个 Target（整机模拟器 / A1600 播放器）
文件清单相同、靠宏区分；本次新增的 `host/` 只用于 PC 侧自检，不影响板子工程。

## 已验证的结论（摘要）

- 链路握手 `0xBB 0x0A` → `0xBB 0xFA`、停止 `0xAA 0x00` → `0xAA 0x00`、
  `0xAA 0x03` 按状态应答、`0xAA 0x01/0x02` 无应答——**主控与 061 两侧对得上**。
- 主控的**单词发音**走 `0x99 0x21`（S600）＋ `0x11 len payload` 包；
  **音乐**走 `0x99 0x00`（MS01）；音量 `0x44`（0..15）、速度 `0x55`（表 06/09/0C/0F/12）。
- A1600 端到端流式回归：解码输出与上一线程的参考 WAV **相关系数 1.0000**。
- **MS01 音乐走真机固件**：`ms01play` 让模拟器跑 `061.dat`（或 NAND 里的 `升级061.bin`），
  按主控时序把原机 `/midi/音乐N.mid` 喂进去，引擎自己合成——整曲 28.21 s 等结果与
  之前用 SDK 示例映像得到的输出逐样本一致（md5 `f236ff1d08f5`）。

细节见 `docs/NC3000-061协议对照.md`；主控固件本身的 BANK/INT 结构见
`../docs/NC3KSYSNOR_结构分析.md`。

**使用与代码讲解**（2026-09-26 新增，给"拿它当文曲星模拟器声音模块"的人看）：

* `../docs/SPCE061A模拟器_使用指南.md` —— 怎么用：现成工具、编译命令、
  接进模拟器的两条路线（整体仿真 / 只要声音）、必须遵守的时序规则、性能与移植。
* `../docs/SPCE061A模拟器_代码解析.md` —— 看懂代码：内存模型、`unsp.c` 的指令与中断语义、
  `spce061a.c` 的外设与音频节拍、固件映像与向量表、各解码内核入口、调试手法与关键常量来历。
* `../docs/NC3000_MS01音乐复现_20260926.md` —— **音乐**：原机 `/midi/音乐N.mid` 的格式、
  固件 MS01 的主机命令序列（`0x99 0x00` → `0x33`/`0x22` 推乐谱）、短乐谱必须补齐
  （DSP 的 560 字节判据）、DAC2 + 63833 Hz 的取音方式，以及 MS01 引擎在固件里的完整地址地图。

## 语音数据的来源（NAND 文件系统）

单词发音数据在主控的 NAND 闪存里，`../docs/NC3000_NAND_文件系统分析.md` 记录了
NGFFS 结构、sysdir 的完整文件清单，以及四个 CELP 语音库：
`celp_data`(5.0MB)、`ahd_celp`(256KB)、`wqx_celp`(320KB)、`cb_celp`(256KB)；
同目录里还有 **`升级061.bin`（64KB）= SPCE061A 固件镜像**（与上一线程用的 `061.dat`
同族但不同版本）。解析/抽取工具在 `../tools/nand_*.js`。
