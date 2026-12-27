# Changelog

This file documents notable changes to this project.

The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [0.3.0] - 2026-12-27

### Added

- Multi-language Scarletbook text parsing across Master TOC `SACDText` sectors `1..8` and multiple Area TOC `SACDTTxt` blocks with per-channel character-set decoding, per-field fallback across channels, and a **Text language** setting (`Default (Disc channel 1)`, `System locale`, or ISO 639-1 language code).
- Configurable ultrasonic low-pass filter (**Ultrasonic filter**: `Off`, `50 kHz`, `40 kHz`, `30 kHz`), including 1:1 352.8 kHz filtering via `libswresample`.
- Selectable 64-bit float PCM output (**Output format**: `32-bit float` / `64-bit float`).
- **Restore Defaults** button in the **SACD ISO Settings** dialog.
- Area TOC `sample_frequency` validation rejecting unsupported non-DSD64 sample frequency codes with a warning instead of mis-decoding them as DSD64.
- Regression test coverage for multi-language text selection and per-field fallback, `sample_frequency` validation, ultrasonic LPF, 64-bit float PCM output, `readAudio()`/`takeWarnings()`/`abortToken()`, and metabase synchronization/caching.

### Changed

- Upgraded `SacdDecoder` to the fooyin `0.16` `AudioDecoder` API (`readAudio()`, `takeWarnings()`, and cooperative cancellation via `abortToken()`).
- Synchronized XML metabase file operations per path, cached parsed XML per `SacdReader` instance, and deduplicated subsong resolution via `resolveSacdSubsong()`.
- Wired Scarletbook `area.copyright` as a fallback for `COPYRIGHT` and appended track `extraMessage` to track comments.

### Fixed

- Eliminated XML metabase sidecar migration and concurrent read-modify-write races by serializing file operations per normalized path.
- Emitted empty XML tombstones when clearing `comment` sourced from `extraMessage` or `COPYRIGHT` sourced from `area.copyright` so deleted TOC values stay cleared on reload.
- Extracted the full language subtag before `_` in `resolvedSacdTextLanguage()` so 3-letter ISO 639-2 system locales fall back to disc default instead of truncating to 2 characters.

## [0.2.0] - 2026-12-13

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

### Fixed

- Bypassed manual `SacdGainDb` during `AudioDecoder::NoSeeking` offline scans (ReplayGain, Dynamic Range, waveform, and spectrogram analysis) even when **Apply gain when ReplayGain is present** is enabled, leaving playback and audio conversion unchanged.
- Stopped `SACD_IGL` ISRC extraction at the first NUL byte so NUL-padded malformed entries contain no embedded NUL characters.
- Aligned Edited Master track durations in `SacdReader::readTrack()` with `SacdDecoder::init()` by preferring `SACDTRL2` start timecodes on track boundaries instead of falling back to the first timecode in shared boundary sectors.
- Stored fooyin `0.0..1.0` ratings in XML metabase `fmps_rating` fields instead of `rating` so foobar2000's 1..5 `rating` column stays intact, while reading both `fmps_rating` and `rating` (`fmps_rating` takes precedence) and removing stale `rating` entries on write or clear.

### Removed

- Removed stale `docs/PULL_REQUEST.md`.

[Unreleased]: https://github.com/husubtw/fooyin-sacdiso/compare/v0.3.0...HEAD
[0.3.0]: https://github.com/husubtw/fooyin-sacdiso/compare/v0.2.0...v0.3.0
[0.2.0]: https://github.com/husubtw/fooyin-sacdiso/releases/tag/v0.2.0
