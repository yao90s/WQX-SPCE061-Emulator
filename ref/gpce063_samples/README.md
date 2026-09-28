# 从 `gpce063\demoCode` 里挑出来的几个样本（2026-09-28）

早期工作区 `Documents\Codex\2026-09-21\ce\work\gpce063\demoCode`（Sunplus 官方 demo 包，
约 9.5 MB / 607 文件）已经随那次清理删掉了。这里只留**仓库文档实际引用到的**三样，共 30 KB：

| 文件 | 原路径 | 谁在引用 |
|---|---|---|
| `S200_f2_3360.bin`（3.8 KB） | `gpce063\demoCode\S200\voice\f2_3360.bin` | `docs\NC3000_VNT视听教材格式分析.md` §2（NC3000 的 VNT/CELP 头部和官方 S200 样本同构）、`docs\NC3000_LAVAX与语音播放协议.md` §10.1（"官方 S200 样本一样坏"）|
| `A1600_t09_a.a16`（4.5 KB） | `gpce063\demoCode\A1600\voice\t09_a.a16` | 生成 `spce061a\emu\demo_a16.c` 的输入（那个文件已经在仓库里）|
| `MS01_DRUM\*.ADP`（20 个 / 22 KB） | `gpce063\demoCode\MS01\DRUM\` | `docs\NC3000_MS01音乐复现_20260926.md` 的鼓点那条线；`docs\archive\early_061\tools\mk_ms01_drums.py` 的数据源（脚本里那个 `DRUM_DIR` 指的就是这里）|

其它目录（A1800/A3400Pro/DVR*/S480/S530/library/include…）没有文档引用，需要时可以从
Sunplus 的 demo 包里重新取。
