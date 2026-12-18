# SPCE061A 模拟器代码解析

[使用指南](SPCE061A模拟器_使用指南.md)说明如何启动模拟器。本文按数据流介绍实现，固件地址默认使用 283D 的十六进制字地址。

1. [主机接口](../host/nc3000_dsp.c) 通过 UART 发送命令和数据，按 READY 信号控制发送节奏。
2. [外设](../emu/spce061a.c) 请求中断，[µ’nSP 解释器](../emu/unsp.c) 执行固件。UART 接收程序组包，主循环派发命令、调用内核并填充 PCM 缓冲。
3. 音频 FIQ 按固件的播放路径取数、滤波并写 DAR。定时器或直接模式决定 DAC 锁存时刻，宿主从回调或环形缓冲区取得输出。

## 1. 地址空间（`unsp_read` / `unsp_write`）

| 地址 | 内容 | 说明 |
|---|---|---|
| `0x0000-0x07FF` | **RAM**（2048 字，4096 字节） | 固件的工作区；`unsp_t.ram[0x800]` |
| `0x1000-0x67FF` | **可选 RAM 窗口**（`cpu.win`） | 给"内核在 ROM、码流在 RAM"的省内存布局用；`a1600_init_split()`、`s200_kern.c` 用它把码流放进 RAM |
| `0x7000-0x7FFF` | **I/O**（`struct unsp_io`） | 接到 `spce061a.c` 的 `io_read/io_write` |
| `0x8200-0xFFFF` | **ROM**（`cpu.rom`） | `build/fw.c` 中的数组，`rom_base=0x8200`、`rom_end=0x10000` |
| `0xFFF5-0xFFFF` | 中断向量表 | 使用 `0xFC00` 的副本，见 §4 |
| `0xFFFF` | `shadow_ffff` | SACM 内核把它当暂存/分段寄存器用（不能当普通 ROM 读） |

`rom_end` 使用 32 位，避免 `0x10000` 截断成零。读写先查片内 RAM 和可选窗口，再查 I/O、`0xFFFF` 影子字和 ROM。宿主配置窗口时应避开 I/O。

## 2. CPU 核心

### 2.1 数据结构

[unsp.h](../emu/unsp.h) 定义 `unsp_t`。`r[0..7]` 依次对应 SP、R1–R4、BP、SR、PC。SR 中 N、Z、S、C 分别为 `0200`、`0100`、`0080`、`0040`。四位移位缓冲 `sb` 单独保存。`enable_fiq` 与 `enable_irq` 独立控制两种中断。

### 2.2 取指与译码

`unsp_step()` 从当前 PC 取指，PC 加一后调用 `execute()`。含扩展字的指令再读取下一字。

`execute()` 把 16 位操作码按位域切开（这是 µ'nSP 的"四种格式"）：

```
op0 = op >> 12   (4 bit, 操作类型)
opa = (op >> 9) & 7    (目标寄存器)
op1 = (op >> 6) & 7    (寻址方式)
opn = (op >> 3) & 7    (子操作/位数)
opb = op & 7           (源寄存器)
```

常规 ALU 指令中，`op0==0xD` 表示存数。
`op1` 决定第二个操作数怎么来（`0`=`[BP+imm6]`、`1`=立即数、`3`=间接/自增自减、`4`=寄存器/立即数16/`[imm16]`/移位族、
`5`=LSL/LSR、`6`=ROL/ROR、`7`=直接6位地址）。

| 编码或匹配值 | 指令 | 操作 |
|---|---|---|
| `9A90` | RETF | 弹出 SR、PC |
| `9A98` | RETI | 弹出 SR、PC，恢复中断现场 |
| `F040` | CALL imm16 | 压入返回地址和 SR，目标在扩展字中 |
| `FE80` | GOTO imm16 | 跳到扩展字给出的地址 |
| `FEC0` | GOTO MR | 取寄存器目标 |

条件跳转由 `jump_condition()` 判定。以取指后 PC 为基准，`op1 == 0` 加上 `op & 0x3F`，`op1 == 1` 减去该偏移。

### 2.3 移位与 SB

多条移位指令通过 SB 传递移出的位。S200 的 LPC 运算依赖这个状态。中断中的 `MULS` 会清 SB，模拟器用 `int_sb[]` 记录各级中断入口处的值，返回时还原。

### 2.4 MUL 与 MULS

`do_mul()` 将结果高字写入 R4，低字写入 R3。`do_muls()` 计算 n 项内积，n 编码为 0 时表示 16 项。两种指令都区分 `us` 与 `ss` 的操作数符号。内积使用 64 位累加器，超出有符号 32 位的次数记在 `unsp_muls_ovf`。完成后更新指针并清 SB，`fir_mov` 置位时还要搬移输入窗口。

### 2.5 调用与栈

栈向低地址增长。`push` 先写入再递减 SP，`pop` 先递增 SP 再读取。`CALL` 先压 PC 再压 SR。直接调用子程序时可在栈上布置哨兵返回地址，见 [codec_probe.c](../host/codec_probe.c)。

### 2.6 中断

- `vec_area` 包含 11 个向量，调用方只应使用 0–10 的有效索引。`index & 15` 无法检查上界。
- FIQ 可抢占 IRQ，FIQ 内不能再次进入 FIQ。`int_is_fiq[]`、`int_sp[]` 和 `int_sb[]` 维护各级现场。
- `RETI` 释放一级中断。`RETF` 根据 SP 是否回到进入中断前的高度判断是否退出中断，避免 ISR 内部子程序返回时提前解除中断锁。

### 2.7 周期与钩子

`unsp_step` 返回本条指令的周期数并累加 `cicount`。
周期数只是**相对权重**（用于节拍/预算），不是精确时序。两个钩子：

| 钩子 | 用途 |
|---|---|
| `cpu.trace(ctx, pc, op)` | 每条指令后回调（指令级追踪，`nc3000_word.c` 的 `tr_cb`） |
| `cpu.wr_trace(ctx, addr, value)` | 每次**数据写**回调（抓 DAC、抓环指针、抓内核输出） |

---

## 3. 外设 `emu/spce061a.c`（只建模固件真正用到的寄存器）

### 3.1 端口（`io_read` / `io_write`）

| 寄存器 | 语义 |
|---|---|
| `0x7000/0x7001/0x7002/0x7003` | P_IOA 数据/缓冲/方向/属性 |
| `0x7005/0x7006/0x7007/0x7008` | P_IOB 数据/缓冲/方向/属性 |
| `0x7009` | 反馈寄存器，模型保存读写值 |

**读 `P_IOx_Data` 返回的是引脚电平**：`(latch & dir) | (ext & ~dir)` ——
输出脚回读锁存，输入脚回读外部电平。
宿主用 `spce_set_io_a/b()` 驱动外部电平（按键、握手线）。

### 3.2 中断控制器

| 寄存器 | 处理 |
|---|---|
| `0x7010` | `P_INT_Ctrl`：只记掩码。**注意**：这里**不改** `cpu.enable_irq` —— INT ON/OFF 归 CPU 核，UART 中断是由 `P_UART_Command1` 使能的 |
| `0x7011` | `P_INT_Clear`：写 1 清对应 `int_flags`；清了以后把 `fiq_pending/irq_pending` 归零 |
| `0x702D` | `P_INT_Mask` |

位含义：`b13 FIQ_TMA`、`b12 IRQ1_TMA`、`b11 FIQ_TMB`、`b10 IRQ2_TMB`、
`b8/b9 IRQ3_EXT1/2`、`b7 IRQ3_KEY`、`b4 IRQ4_1KHz` …。

### 3.3 Timer A / Timer B

`src_a`、`src_b`、`src_c` 给出时钟源，模型用定点累加推进。Timer A 控制字 `0030` 选择 A 源 `Fosc/2` 和 B 源透传，Timer B 使用 C 源。计数器向上计数至溢出，然后重装。Timer A 可请求 FIQ 或 IRQ1，Timer B 可请求 FIQ 或 IRQ2，具体由中断控制寄存器决定。

### 3.4 UART

| 寄存器 | 语义 |
|---|---|
| `0x7021` | `P_UART_Command1`：`b7` = RxIntEn、`b6` = TxIntEn（**UART 中断由它使能**） |
| `0x7022` | `P_UART_Command2` 读：`b7` RxRDY、`b6` TxRDY（发送瞬时完成，所以 TxRDY 恒 1） |
| `0x7023` | `P_UART_Data`：写=发送（回调 `uart_tx`），读=取接收 FIFO |
| `0x7024/0x7025` | 波特率分频（`spce_uart_baud()`：≥30 MHz 用 `Fosc/4/scale`，否则 `Fosc/2/scale`），变化时回调 `uart_baud` 让宿主重设真实串口 |

接收侧：64 字节 FIFO（`uart_rx_fifo[64]`），满了**静默丢弃**并计 `uart_rx_drops`；
`spce_uart_rx()`投递字节。**UART 中断是电平触发的**
—— 只要 FIFO 非空且 RxIntEn 且 INT ON，就一直请求 `_IRQ7`，
所以宿主必须在指令循环里调 `spce_poll_irq()`，
这也解释了"固件先初始化 UART、后开中断，字节不会丢"。

### 3.5 DAC 与音频环

* `0x7016` 和 `0x7017` 分别对应 DAR2 和 DAR1，回读值只保留高 10 位。`0x702A` 的位 8–7 和 6–5 分别选择 DAC1 和 DAC2 的更新方式。位 1 置位时关闭输出。
* 直接模式写入即生效。定时模式在 Timer A、Timer B 或任一计时器溢出时锁存，再处理相应中断。两个计时器同时溢出时，同一通道只锁存一次。
* NC3000 的单声道只取 DAC2，输出为 `(value & 0xFFC0) - 32768`。有效的零码对应负峰值。关闭后重新启用时，等待新数据再输出，以免播放上次关机时残留的零码。
* 默认使用 4096 点音频环，写满时丢最旧的数据并计入 `audio_overruns`。用 `spce_audio_avail()` 和 `spce_audio_get()` 取样。设置 `audio_sink` 后，PCM 直接交给回调。`io_trace` 仍记录未量化的寄存器写入。

### 3.6 采样率

`spce_init()` 默认 `fosc = 49,152,000`。固件使用 Timer A 的 `Fosc/2` 时，`spce_dac_sample_rate()` 以 `Fosc/2 / (0x10000 - P_TimerA_Data)` 估算采样率。`FCFF` 对应 31,958 Hz，`FD64` 对应 36,790 Hz。请用播放期间的重装值。

### 3.7 音频时钟

`n3_init()` 默认设置 `fire_every = 0`。`spce_tick()` 推进定时器，锁存时机由固件的配置决定。
诊断时可以把 `fire_every` 设为正数。播放门打开时，`spce_tick_external_a()` 继续推进其他时钟，`audio_pace()` 按指定指令间隔触发 Timer A。
`spce_timer_fire_audio()` 会重装计数器、锁存 DAC 并请求 FIQ。

STM32 入口以 I2S 输出帧为单位分配 CPU 预算。一个输出帧可能包含多个 DAC 更新，`spce_i2s_frame()` 在更新之间执行指令并保留最后一个样本。没有新更新时沿用前值，DAC 禁用时输出静音。

### 3.8 DSP 握手的两个引脚

| 位 | 方向 | 含义 |
|---|---|---|
| `P_IOB bit14` | 061→主控（输出） | 本机接收环还能不能收：拿完一包清低（`0xCCE9`），重装环时抬高（`0xCD02`）。宿主用 `spce_dsp_busy()` 读；**只有它为低才能发下一个包** |
| `P_IOB bit2` | 主控→061（输入） | "主机还能收数据"，061 发字节前轮询（`0xCFE0`）；宿主用 `spce_set_host_ready()` 控制 |

除了这两根 port 线，**主控还有一根芯片级的 `/RESET` 接在 061 上**，不在 `P_IOB` 里、
也不在串口协议里：主控端口是 **`IO 0x0E` bit3（输出，低有效）**，bit4 才是上面那根
ready 线的输入。

主机释放复位时应重新初始化芯片，详见[复位与握手](SPCE061A与主机通讯协议.md)。

## 4. 固件映像与向量

[转换脚本](../tools/mk_fw_c.js) 从镜像开头读取 32,256 个小端字。`spce_init()` 映射到 `0x8200–0xFFFF`。把 `0xFC00` 起的 11 个字复制到 `vec_area` 并设置 `vec_loaded`，顺序为 BREAK、FIQ、RESET、IRQ0–IRQ7。PC 从 `vec_area[2]` 取值。完整初始化代码见[使用指南](SPCE061A模拟器_使用指南.md)。

## 5. 格式分发与内核

283D 在 `CE3F` 处理 `99`，`C574` 保存索引，`C8C6` 负责播放初始化分发，`C94F` 负责逐帧分发。两版对照见[格式复核](061-codecs.md)。

| 字节 | 283D 路径 | 调试要点 |
|---|---|---|
| `99 00` | AADD → AB0E | MS01 乐谱合成 |
| `99 10` | 8254 → 826F → 82C6 | S200 解析流头、查配置表、按位读入 |
| `99 20` | 9EA3 → 9ED6 | S480 / S720 合成长度看 `[037E]`，复制长度看 `[04CC]` |
| `99 21` | 9EA3 → D225 → A694 | S600 按 TTS 记录处理 |
| `99 22` | 9EA3 → A694 | S600 连续帧 |
| `99 40` | B5D6 → B5E6 | A1600 播放 |
| `99 80–85` | B5CB → B5D0 | DVR1600 编码，与 A1600 同为索引 1，分支不同 |

## 6. 主控协议模型 `host/nc3000_dsp.c`

这个文件是"**主控固件的 C 版**"：每个函数都标注了对应的 6502 地址。

| 函数 | 主控例程 | 行为 |
|---|---|---|
| `n3_ready()` | `$FABE` | 循环等 `IOB14` 变低，超时 512×64 步 |
| `n3_send()` | `$FB1C` | `spce_uart_rx()` 投一个字节 + 跑 `gap` 条指令 |
| `n3_recv()` | `$FB49` | 从 `link.rx[]` 取字节，超时折算成指令数 |
| `n3_link()` | `$F9E9` | `0xBB 0x0A` → 等 `0xBB 0xFA`，最多重试 10 次 |
| `n3_stop_ack()` | `$FA44/$FCF3` | `0xAA 0x00` → 等 `0xAA 0x00` |
| `n3_end_ack()` | `$FA98` | `0xAA 0x03` → 条件应答（`[0x0000]` bit10） |
| `n3_start()` | `$FAE3` | `0x99 <参数>` |
| `n3_volume()` | `$FAEE` | `0x44 <level>`，按 283D 固件音量表限制在 0–15，0x0A98 属于 6502 主机 |
| `n3_speed()` | `$FB01` | `0x55 <表[idx]>`，表 `{06,09,0C,0F,12}` |
| `n3_tts_header/record()` | bank0B `$9AFA/$9B27` | `0x11 0x01 n` / `0x11 0x03 r3 cnt r4` |
| `n3_stream2/1()` | `$FC7D/$FCB6` | `0x33`+15B 定长块 / `0x22`+长度+负载 |

`n3_run_steps()` 在每条指令前检查 UART 中断，在指令后通过 `step_post()` 推进时钟和指令计数。解释器与可选的 JIT 使用同一套回调。时钟选择见第 3.7 节。

`rx_cb`挂在 `spce_t.uart_tx` 上，把 061 发出的字节收进 `link.rx[]`（256 深，溢出计 `rx_overrun`）。

---

## 7. 调试与边界

- [自动回归](../test/verify.py) 检查 DAC、音量、I2S、协议与参考波形。`rd_trace` 的值来自 RAM 近似读取，检查 ROM 要用 `unsp_read()` 或直接分析镜像。
- [反汇编器](../tools/unspdis.py) 适合查看单个入口。用 [codec_audit.py](../tools/codec_audit.py) 生成有控制流依据的清单，未识别的区域保留为数据字。
- [S720 实验](S720-playback.md) 将内核写入、播放复制、FIQ 输入、寄存器写入与 DAC 锁存分别核对。实验替换只作用于测试进程的私有副本。
- 模型忽略 ROM 写入，不能用来验证 Flash 编程。编码内核测试使用已知 PCM，未覆盖真实 ADC、麦克风或电气时序。CPU 指令周期只用于模拟调度，不能据此保证在开发板上的实时性能。
