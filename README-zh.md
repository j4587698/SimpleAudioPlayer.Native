# SimpleAudioPlayer Native Library

[English Version](README.md)

## 简介
本仓库是为 [SimpleAudioPlayer](https://github.com/j4587698/SimpleAudioPlayer) 项目提供支持的Native库。基于miniaudio框架和FFmpeg多媒体解码库构建，提供跨平台音频解码与播放能力。

## 主要特性
- 基于FFmpeg的音频解码，支持常见格式
- 通过miniaudio实现跨平台音频后端
- 支持流式播放和音频重采样
- 支持 PCM、WAV、AAC、M4A 的 Native 录音输出
- 简洁的C/C++ API接口

## Version 2.3.3
Version 2.3.3 修复播放控制和录音问题：加载后的曲目要调用 `audio_play` 才会开始；播放结束后再播放会从头重播；进度查询和 `audio_stop` 不再等待缓慢的读回调；FFmpeg 解码器不再在每次加载时泄漏一个数据包；`AudioLengthCallback` 能收到传入的 `userdata`；WAV 文件头写入失败会被报告；录音上下文的重复初始化被拒绝时不再改动当前输出。详见[播放与录音行为](#播放与录音行为)。

## Version 2.3.1
Version 2.3.1 恢复 Linux 和 Android 上的 ARM/ARM64 NEON 汇编优化，通过添加 `-Wl,-Bsymbolic` 解决 ELF PIC 重定位错误（`R_AARCH64_ADR_PREL_PG_HI21`）。macOS 和 Windows 的 x86_64 nasm SIMD 保持启用；Linux/Android x86_64 因 `R_X86_64_PC32` 与 ELF PIC 不兼容仍然禁用。

## Version 2.3
Version 2.3 启用 FFmpeg 汇编优化：x86_64 在可用时使用 nasm 驱动的 SIMD（SSE/AVX），ARM/ARM64 使用编译器内置 NEON，32 位 x86 安全关闭 x86asm 以避免 PIC 和 Android TEXTREL 问题。同时修复了文件尾部残留数据被误报为解码错误而非自然 EOF 的问题。

Version 2.2 增加可配置的输出设备 API，并将播放用途和内容类型映射到各平台支持的音频后端。

请将 SimpleAudioPlayer.Native 2.3.1 与 SimpleAudioPlayer 2.3.1 配套使用。旧版 Native 包不包含新增的输出设备入口。

## 输出设备配置

`audio_init_device_ex` 接受带版本和结构大小的 `AudioDeviceConfig`，支持配置采样率、声道、缓冲周期、性能模式、共享模式以及跨平台播放用途。Android 下会映射到 AAudio `usage`/`contentType` 和 OpenSL ES 流类型；旧的 `audio_init_device` 保留并维持原有默认行为。

## 播放与录音行为

- `audio_init_decoder` 会先停止输出再替换解码器。新曲目会预缓冲，但要调用 `audio_play` 才开始播放。换曲会等待正在执行的读回调返回，因此加载新音源前，请先唤醒阻塞中的读回调。
- 曲目播放结束后调用 `audio_play`，若音源可定位则从头重播，定位失败时返回定位错误；否则返回 `MA_AT_END`，解码失败时返回解码错误。
- `audio_stop`、`get_time`、`get_duration` 和 `get_length_in_pcm_frames` 不会等待阻塞中的读回调。`seek_to_time` 仍需读取音源，因此会等待。
- `AudioLengthCallback` 收到的是传给 `audio_init_decoder` 的 `userdata`；该值为 `NULL` 时，仍和以前一样收到 `ma_decoder*`。
- `AudioStopCallback` 在音频设备线程上调用，不要在其中调用 `audio_stop`。
- 以流方式录制 WAV 时，会返回第一次写入或定位错误，包括停止录音时文件头更新失败。对已初始化的录音上下文再次初始化会被拒绝，且不会改动当前输出。

## 依赖项
- [FFmpeg](https://ffmpeg.org/) (版本 >= 6.1)
- [miniaudio](https://miniaud.io/) (版本 >= 0.11)
- C++17兼容编译器

## 构建说明
参见 GitHub Actions CI.yml

## 测试
`Native/tests/native_tests.c` 是 C API 的运行时回归测试。CI 会用 Windows x64、Linux x64 和 macOS arm64 的构建产物编译并运行它，测试通过后才会发布。miniaudio 在没有声卡时会回退到 null 后端，因此不需要音频设备。本地运行时，将测试链接到已构建的库；若库包含 FFmpeg，请设置 `SAP_TEST_REQUIRE_FFMPEG=1`，避免跳过依赖 FFmpeg 的检查。

## 发布说明
NuGet 发布使用[可信发布](https://learn.microsoft.com/en-us/nuget/nuget-org/trusted-publishing)，无需保存长期 API key。发布前，包所有者须在 nuget.org 创建可信发布策略：仓库所有者为 `j4587698`，仓库为 `SimpleAudioPlayer.Native`，工作流文件为 `CI.yml`。环境留空，并将策略范围限制为发布 `SimpleAudioPlayer.Native` 的新版本。

工作流默认使用 nuget.org 用户名 `j4587698`；若包所有者的用户名不同，请设置 GitHub Actions 变量 `NUGET_USER`。仅 `main` 上的构建和测试全部成功后才会发布。

## 协议说明
本项目采用LGPL-3.0协议授权，关键要求：

1. 动态链接允许闭源使用
2. 修改代码必须开源
3. 必须保留原始版权声明

## 引用声明
本项目基于以下优秀库实现：

- FFmpeg (LGPL-2.1+/GPLv2+) https://ffmpeg.org/
- miniaudio (Public Domain/DMIT) https://miniaud.io/
- miniaudio-ffmpeg-decoder (Public Domain/DMIT) https://github.com/Mr-Ojii/miniaudio-ffmpeg-decoder

## LICENSE
![license](https://img.shields.io/github/license/j4587698/SimpleAudioPlayer.Native)
