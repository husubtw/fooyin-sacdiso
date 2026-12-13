# Changelog

This file documents notable changes to this project.

The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added

- Standalone CMake SDK build for fooyin `0.16.0+`, `.fyplugin` bundle packaging via `create_fooyin_plugin_bundle` (`FILES README.md`, `LICENSE_FILES LICENSE`), and 8 CTest targets using synthetic SACD ISO fixtures under `tools/`.
- 2064-byte raw PSN sector framing support (12-byte header and 4-byte EDC) alongside 2048-byte LSN images, with Master TOC MD5 hashing (`LSN 510..519`, 20,480 bytes).
- Raw `AV_SAMPLE_FMT_DSD` single-resampler decode path on `libavutil >= 61.7.100`, with float PCM fallback on `FFmpeg >= 5.1`.
- Scarletbook `loudspeaker_config` (`0..6`) channel layout mapping (mono, stereo, 3.0, quad, 3.1, 5.0, 5.1) and 32-bit float PCM output at 44.1, 48.0, 88.2, 96.0, 176.4, 192.0, 352.8, and 384.0 kHz.
- Three-section **SACD ISO Settings** dialog covering PCM sample rate, manual gain (`-24.0` to `+24.0 dB`), ReplayGain gain-override toggle, LFE adjustment (`-10 / 0 / +10 dB`), rate-limited overload logging (up to 16 warnings per track), area selection, Edited Master playback, and XML metabase options.
- `foo_input_sacd`-compatible external XML metabase (`v1.2`) supporting tag edits, ReplayGain, ratings, play counts, cover art (`Front`, `Back`, `Artist`, `Other`), atomic `QSaveFile` writes, one-way **Store tags with ISO** migration, **Linked 2CH/MCH tags**, and foreign/multi-store XML write guards.
- Per-track `SACD_IGL` genre and ISRC parsing, Master TOC genres, multi-sector `SACDTTxt` parsing, and `SACD_AREA` tag export.
- GitHub Actions CI (Ubuntu 24.04 SDK + `.fyplugin` bundle check, Arch Linux, Fedora 45), ABI-scoped `.fyplugin` release workflow with `SHA256SUMS.txt`, and GitHub bug report issue template.

### Changed

- Updated `plugin/sacdiso.json.in` metadata to pull `Version` from `${PROJECT_VERSION}` and set maintainer `Author`, `Copyright`, and repository `Url`.
- Updated `scripts/build-native.sh` to prefer installed `Fooyin >= 0.16.0` CMake packages before falling back to in-tree builds, and updated `scripts/build-flatpak.sh` for KDE SDK runtime matching and conditional `taglib 1.13.1` builds.

### Removed

- Removed stale `docs/PULL_REQUEST.md`.

[Unreleased]: https://github.com/husubtw/fooyin-sacdiso/commits/main
