# GPCE063 参考样本

下列文件来自凌阳 GPCE063 的 `demoCode`。样本用于检查码流或作为工具输入，061 固件的格式支持情况见[反汇编与验证](../../docs/061-codecs.md)。

| 文件 | 原始位置 | 用途 |
|---|---|---|
| [S200_f2_3360.bin](S200_f2_3360.bin) | `S200/voice/f2_3360.bin` | [格式验证脚本](../../tools/codec_audit.py) 的 S200 第 11 档样本 |
| [A1600_t09_a.a16](A1600_t09_a.a16) | `A1600/voice/t09_a.a16` | A1600 示例，自动测试使用 [testdata 版本](../../testdata/t09_a.a16) |
| [MS01_DRUM](MS01_DRUM) | `MS01/DRUM/` | 20 个 ADP 鼓点样本。使用 NC3000 固件[播放 MS01](../../README.md#ms01-音乐)无需另行打包这些样本 |
