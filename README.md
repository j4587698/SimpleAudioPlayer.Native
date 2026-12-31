# SimpleAudioPlayer Native Library

[中文版本](README-zh.md)

## Introduction
This repository contains the native library for the [SimpleAudioPlayer](https://github.com/j4587698/SimpleAudioPlayer) project. Built on miniaudio framework and FFmpeg multimedia decoding library, it provides cross-platform audio decoding and playback capabilities.

## Key Features
- FFmpeg-based audio decoding with common format support
- Cross-platform audio backend via miniaudio
- Stream playback and audio resampling support
- Native recording support for PCM, WAV, AAC, and M4A outputs
- Decoder callback support for stream length and seek capability
- Propagates stream and decoder failures separately from normal EOF
- Clean C/C++ API interface

## Version 2.3.3
Version 2.3.3 fixes playback control and recording issues: a loaded track no longer starts before `audio_play`, playing a finished track restarts it, progress queries and `audio_stop` no longer wait for a slow read callback, the FFmpeg decoder no longer leaks a packet on every load, `AudioLengthCallback` receives its `userdata`, WAV header write failures are reported, and a rejected recorder re-initialization keeps the current output. See [Playback and Recording Behavior](#playback-and-recording-behavior).

## Version 2.3.1
Version 2.3.1 restores ARM/ARM64 NEON assembly on Linux and Android by adding `-Wl,-Bsymbolic` to resolve ELF PIC relocation errors (`R_AARCH64_ADR_PREL_PG_HI21`). x86_64 nasm-driven SIMD remains enabled on macOS and Windows; Linux/Android x86_64 stays disabled due to `R_X86_64_PC32` incompatibility with ELF PIC.

## Version 2.3
Version 2.3 enables FFmpeg assembly optimizations: x86_64 uses nasm-driven SIMD (SSE/AVX) when available, ARM/ARM64 uses compiler-built-in NEON, and 32-bit x86 safely disables x86asm to avoid PIC and Android TEXTREL issues. It also fixes tail-of-file residual data being reported as a decode error instead of natural EOF.

Version 2.2 adds configurable output-device APIs and maps playback usage and content type to supported platform audio backends.

Use SimpleAudioPlayer.Native 2.3.1 with SimpleAudioPlayer 2.3.1. Older native packages do not contain the extended output-device entry point.

## Output Device Configuration

`audio_init_device_ex` accepts a versioned, size-tagged `AudioDeviceConfig` for sample rate, channels, buffer periods, performance preference, sharing mode, and cross-platform playback intent. Android maps the intent to AAudio `usage`/`contentType` and the OpenSL ES stream type. The existing `audio_init_device` entry point remains available with its original defaults.

## Playback and Recording Behavior

- `audio_init_decoder` stops output before replacing the decoder. The new track is pre-buffered but starts only after `audio_play`. Loading waits for an in-flight read callback to return, so wake a blocked read callback before loading another source.
- `audio_play` on a finished track restarts it from the beginning when the source can seek, and returns the seek error if that fails. Otherwise it returns `MA_AT_END`, or the decode error if decoding failed.
- `audio_stop`, `get_time`, `get_duration`, and `get_length_in_pcm_frames` do not wait for a blocked read callback. `seek_to_time` still needs the source and waits for it.
- `AudioLengthCallback` receives the `userdata` passed to `audio_init_decoder`. When that value is `NULL`, it receives the `ma_decoder*` as before.
- `AudioStopCallback` runs on the audio device thread. Do not call `audio_stop` from it.
- Stream WAV recording reports the first write or seek error, including a failure to update the header when recording stops. Initializing an already initialized recorder is rejected without changing its current output.

## Dependencies
- [FFmpeg](https://ffmpeg.org/) (version >= 6.1)
- [miniaudio](https://miniaud.io/) (version >= 0.11)
- C++17 compatible compiler

## Building
Refer to GitHub Actions CI.yml

## Testing
`Native/tests/native_tests.c` contains runtime regression tests for the C API. CI builds them against the Windows x64, Linux x64, and macOS arm64 libraries and runs them before publishing. No audio device is required because miniaudio falls back to its null backend. To run them locally, link the test against a built library; set `SAP_TEST_REQUIRE_FFMPEG=1` for FFmpeg builds so FFmpeg-only checks cannot be skipped.

## Publishing
NuGet releases use [trusted publishing](https://learn.microsoft.com/en-us/nuget/nuget-org/trusted-publishing) instead of a stored API key. Before publishing, the package owner must add a nuget.org trusted publishing policy for repository owner `j4587698`, repository `SimpleAudioPlayer.Native`, and workflow file `CI.yml`. Leave the environment empty and scope the policy to publishing new versions of `SimpleAudioPlayer.Native`.

The workflow uses the nuget.org profile `j4587698` by default; set the GitHub Actions variable `NUGET_USER` if the package owner's profile differs. Only builds on `main` whose build and test jobs all succeed can publish.

## License Information
This project is licensed under LGPL-3.0. Key requirements:

1. Dynamic linking allows proprietary use
2. Modifications must be open-sourced
3. Original copyright notices must be preserved

## Acknowledgments
This project stands on the shoulders of:

- FFmpeg (LGPL-2.1+/GPLv2+) https://ffmpeg.org/
- miniaudio (Public Domain/DMIT) https://miniaud.io/
- miniaudio-ffmpeg-decoder (Public Domain/DMIT) https://github.com/Mr-Ojii/miniaudio-ffmpeg-decoder

## License 
![license](https://img.shields.io/github/license/j4587698/SimpleAudioPlayer.Native)
