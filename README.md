# fooyin-sacdiso

[![CI](https://github.com/husubtw/fooyin-sacdiso/actions/workflows/ci.yml/badge.svg)](https://github.com/husubtw/fooyin-sacdiso/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/husubtw/fooyin-sacdiso)](https://github.com/husubtw/fooyin-sacdiso/releases/latest)
[![Fooyin 0.16.x](https://img.shields.io/badge/Fooyin-0.16.x-blue.svg)](https://github.com/fooyin/fooyin)
[![License: GPL-3.0-or-later](https://img.shields.io/badge/License-GPL--3.0--or--later-blue.svg)](LICENSE)

Scarletbook Super Audio CD (`.iso`) input plugin for [fooyin](https://github.com/fooyin/fooyin) `0.16.x` with DSD64/DST decoding and a `foo_input_sacd`-compatible external XML metabase. fooyin's built-in FFmpeg input handles standalone `.dsf` and `.dff` files; this plugin handles `.iso` disc images.

## Features

- Reads 2048-byte LSN and 2064-byte raw PSN Scarletbook SACD `.iso` images, exposing stereo and multichannel areas (falling back to the available area on single-area discs) and rejecting non-DSD64 area sample frequency codes.
- Extracts disc and track metadata across Scarletbook language channels (`SACDText` sectors `1..8` and multiple `SACDTTxt` blocks) with per-channel charset decoding, configurable preferred language, and per-field fallback. Covers title, artist, performer, composer, `LYRICIST`, `ARRANGER`, comment (`message` and `extraMessage`), date, multi-disc numbers, `CATALOGNUMBER`, `LABEL`, `COPYRIGHT` (including Area TOC fallback), Master TOC and `SACD_IGL` genres, ISRC, and `SACD_AREA`.
- Decodes DSD64 (`2822400 Hz`, 1-bit) and DST-compressed areas through FFmpeg (`libavcodec`, `libavutil`, `libswresample`) using the fooyin 0.16 `readAudio()` / `takeWarnings()` / `abortToken()` decoder API, selecting the single-resampler `AV_SAMPLE_FMT_DSD` path on `libavutil >= 61.7.100` and falling back to float PCM decode on `FFmpeg >= 5.1`.
- Outputs 32-bit or 64-bit float PCM at 44.1, 48.0, 88.2, 96.0, 176.4, 192.0, 352.8, or 384.0 kHz (default `176.4 kHz`), with an optional ultrasonic low-pass filter (`Off`, `50`, `40`, or `30 kHz`) and Scarletbook `loudspeaker_config` (`0..6`) channel layouts (mono, stereo, 3.0, quad, 3.1, 5.0, 5.1).
- Supports timecode-based seeking, manual gain (`-24.0` to `+24.0 dB`) with ReplayGain and offline-scan bypass, LFE adjustment (`-10 / 0 / +10 dB`), rate-limited overload logging (up to 16 warnings per track), and Edited Master playback.
- Stores tag edits, ReplayGain, ratings, play counts, and cover art (`Front`, `Back`, `Artist`, `Other`) in `foo_input_sacd`-compatible XML metabase files (`v1.2`) with thread-safe access and per-reader XML caching without modifying `.iso` images, leaving empty covers to fall back to folder artwork.
- Exposes settings in **Settings → Plugins → SACD ISO → Configure** or **Settings → Playback → Decoding** (**Super Audio CD (SACD ISO)**, priority `100`).

## Compatibility & Requirements

- **Tested platforms:** Linux with fooyin `0.16.x` (Arch Linux, Fedora 45, Ubuntu 24.04 SDK).
- **Plugin ABI:** Native C++ binaries bind to the fooyin plugin IID (`org.fooyin.fooyin.plugin/2`), Qt 6 ABI, and FFmpeg SONAMEs. Rebuild or reinstall after fooyin upgrades.
- **Prebuilt releases:** GitHub Release `.fyplugin` bundles target Ubuntu 24.04 / Qt `6.4` (`x86_64`) using the fooyin `0.16.0` SDK (`org.fooyin.fooyin.plugin/2`) and work on fooyin `0.16.x`. Build from source on Arch Linux, Fedora, or Flatpak.
- **Build dependencies:** C++20 compiler (`g++` or `clang++`), `CMake >= 3.19`, `Ninja`, `pkg-config`, `Qt 6 >= 6.4` (`Qt6Core`, `Qt6Gui`, `Qt6Widgets`, plus `Qt6Network` for tests), fooyin `0.16.x` headers/SDK, `FFmpeg >= 5.1` (`libavcodec`, `libavutil`, `libswresample` with DSD and DST decoders), and `Python 3` when `BUILD_TESTING=ON`.

> [!WARNING]
> **Fedora `ffmpeg-free` caveat:** Fedora's default `libavcodec-free` omits the DST decoder, so DST-compressed SACD areas fail to decode (and `sacd_backend_full` fails). Install RPM Fusion's `ffmpeg` (and `ffmpeg-devel` to build from source), which shares the same SONAME as `ffmpeg-free`.

## Install

| Method / Platform | Instructions |
| --- | --- |
| Prebuilt `.fyplugin` (Ubuntu 24.04 x64) | [Prebuilt `.fyplugin` (Ubuntu 24.04 x64)](#prebuilt-fyplugin-ubuntu-2404-x64) |
| Arch Linux | [Arch Linux](#arch-linux) |
| Fedora 45+ | [Fedora 45+](#fedora-45) |
| Ubuntu 24.04 (fooyin SDK) | [Ubuntu 24.04 (fooyin SDK)](#ubuntu-2404-fooyin-sdk) |
| Native Build Script | [Native Build Script](#native-build-script) |
| Flatpak | [Flatpak](#flatpak) |
| `.fyplugin` Bundle | [Build a `.fyplugin` Bundle](#build-a-fyplugin-bundle) |

### Prebuilt `.fyplugin` (Ubuntu 24.04 x64)

> [!IMPORTANT]
> The `fooyin0.16.0` SDK `.fyplugin` bundle targets Ubuntu 24.04 / Qt `6.4` (`x86_64`) and works on fooyin `0.16.x` (`org.fooyin.fooyin.plugin/2`). It will not load on Arch Linux, Fedora, or Flatpak. Build from source on those systems.

1. Download `fooyin-sacdiso-<tag>-ubuntu24.04-fooyin0.16.0-qt6.4-x64.fyplugin` and `SHA256SUMS.txt` from [GitHub Releases](https://github.com/husubtw/fooyin-sacdiso/releases/latest).
2. Verify the checksum:

   ```sh
   sha256sum -c SHA256SUMS.txt
   ```

3. Install in fooyin via **Settings → Plugins → Install…** (or drag and drop the `.fyplugin` file onto the Plugins page) and restart fooyin.

### Arch Linux

Install dependencies, build, test, and install to `~/.local/lib/fooyin/plugins`:

```sh
sudo pacman -S --needed base-devel cmake ffmpeg fooyin git ninja pkgconf python qt6-base
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
install -Dm755 build/plugin/fyplugin_sacdiso.so ~/.local/lib/fooyin/plugins/fyplugin_sacdiso.so
```

### Fedora 45+

Enable RPM Fusion Free for full FFmpeg (including the DST decoder) and build the plugin. Fedora's `fooyin-devel` package sets `FOOYIN_PLUGIN_INSTALL_DIR` to `lib64/fooyin/plugins`, whereas fooyin loads per-user plugins from `~/.local/lib/fooyin/plugins`, so copy the `.so` with `install -Dm755`:

```sh
sudo dnf install "https://mirrors.rpmfusion.org/free/fedora/rpmfusion-free-release-$(rpm -E %fedora).noarch.rpm"
sudo dnf install --allowerasing cmake ffmpeg-devel fooyin-devel gcc-c++ git ninja-build pkgconf-pkg-config python3 qt6-qtbase-devel
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
install -Dm755 build/plugin/fyplugin_sacdiso.so ~/.local/lib/fooyin/plugins/fyplugin_sacdiso.so
```

### Ubuntu 24.04 (fooyin SDK)

Download and extract the fooyin `0.16.0` Linux x64 SDK tarball; builds against the `0.16.0` SDK (`org.fooyin.fooyin.plugin/2`) target fooyin `0.16.x`. Install build dependencies and pass `-DCMAKE_PREFIX_PATH` (requires installed fooyin `.deb` runtime libraries; see [.github/workflows/ci.yml](.github/workflows/ci.yml) for the full headless package list):

```sh
sudo apt-get update
sudo apt-get install --no-install-recommends \
  cmake g++ libavcodec-dev libavutil-dev libswresample-dev \
  ninja-build pkg-config python3 qt6-base-dev
cmake -S . -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH=/path/to/fooyin-sdk
cmake --build build
ctest --test-dir build --output-on-failure
install -Dm755 build/plugin/fyplugin_sacdiso.so ~/.local/lib/fooyin/plugins/fyplugin_sacdiso.so
```

Verify linkage after installing:

```sh
ldd -r ~/.local/lib/fooyin/plugins/fyplugin_sacdiso.so
```

### Native Build Script

`./scripts/build-native.sh` runs a standalone build if `Fooyin >= 0.16.0` CMake config (`FooyinConfig.cmake`) exists and `FOOYIN_VERSION` is unset. Without that CMake config, it detects your installed `fooyin` version (`dpkg-query`, `rpm`, `pacman`, or `fooyin --version`), clones `v$FOOYIN_VERSION` from upstream `fooyin`, builds `sacdiso` in-tree, and installs `fyplugin_sacdiso.so`. In the in-tree fallback, the script rejects `fooyin-git` unless you set `FOOYIN_VERSION`.

```sh
./scripts/build-native.sh
```

Environment overrides:

- `FOOYIN_VERSION=0.16.0`: force an in-tree build against that fooyin tag.
- `DEST=/custom/plugins/dir`: override the install directory (default `~/.local/lib/fooyin/plugins`).
- `SACDISO_WORK=/tmp/sacdiso-work`: override the build cache directory (default `~/.cache/fooyin-sacdiso-build`).

### Flatpak

`./scripts/build-flatpak.sh` detects your installed `org.fooyin.fooyin` version and runtime (`org.kde.Platform/<arch>/<branch>`), installs the matching `org.kde.Sdk` (`--system` or `--user`), compiles inside that SDK (including `aarch64`), and installs `fyplugin_sacdiso.so` to `~/.var/app/org.fooyin.fooyin/.local/lib/fooyin/plugins/`. On older SDKs lacking `taglib`, the script builds `taglib 1.13.1` into a scratch prefix. It accepts `DEST` and `SACDISO_WORK` overrides.

```sh
./scripts/build-flatpak.sh
```

Grant Flatpak access to ISO folders outside `Music` or `Downloads` (`:rw` enables XML tag and cover edits):

```sh
flatpak override --user --filesystem=/path/to/your/isos:rw org.fooyin.fooyin
```

### Build a `.fyplugin` Bundle

Bundle packaging requires fooyin `0.16.0+` (`create_fooyin_plugin_bundle`). Add `-DCMAKE_PREFIX_PATH=/path/to/fooyin-sdk` against an extracted SDK tarball:

```sh
cmake -S . -B build-bundle -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DSACDISO_BUILD_BUNDLE=ON \
  -DBUILD_TESTING=OFF
cmake --build build-bundle --target package_plugin
```

CMake writes `build-bundle/fooyin-sacdiso-linux-x64.fyplugin` (or `linux-arm64` on `aarch64`) containing `linux-<arch>/fyplugin_sacdiso.so`, `licenses/LICENSE`, and `README.md`.

### Uninstall

Remove the installed plugin file and restart fooyin:

- Native Linux: `rm -f ~/.local/lib/fooyin/plugins/fyplugin_sacdiso.so`
- Flatpak: `rm -f ~/.var/app/org.fooyin.fooyin/.local/lib/fooyin/plugins/fyplugin_sacdiso.so`
- Plugin Manager: remove **SACD ISO** in **Settings → Plugins** and restart fooyin.

## Usage & Settings

Restart fooyin after installation, open **Settings → Plugins**, and check that **SACD ISO** shows as *Initialised*. Add a directory containing `.iso` images to your library to load tracks with Scarletbook metadata and external XML tags or cover art.

Open **SACD ISO Settings** from **Settings → Plugins → SACD ISO → Configure** (or from **Settings → Playback → Decoding** under **Decoders** or **Tag readers** via **Super Audio CD (SACD ISO) → Configure…**):

| Section | Setting | Options / Range | Default |
| --- | --- | --- | --- |
| **Output (PCM)** | `PCM sample rate` | `44.1 / 48.0 / 88.2 / 96.0 / 176.4 / 192.0 / 352.8 / 384.0 kHz` | `176.4 kHz` |
| **Output (PCM)** | `Output format` | `32-bit float` / `64-bit float` | `32-bit float` |
| **Output (PCM)** | `Ultrasonic filter` | `Off (Resampler default)` / `50 kHz (Scarletbook)` / `40 kHz` / `30 kHz` | `Off (Resampler default)` |
| **Output (PCM)** | `Gain` | `-24.0` to `+24.0 dB` (`0.5 dB` step) | `0.0 dB` |
| **Output (PCM)** | `Apply gain when ReplayGain is present` | On / Off | Off |
| **Output (PCM)** | `LFE adjust` | `-10 dB` / `0 dB (Unchanged)` / `+10 dB` | `0 dB (Unchanged)` |
| **Output (PCM)** | `Log overloads` | On / Off | Off |
| **Input / Playback** | `Preferable area` | `Stereo and multichannel` / `Stereo only` / `Multichannel only` | `Stereo and multichannel` |
| **Input / Playback** | `Text language` | `Default (Disc channel 1)` / `System locale` / `en`, `ja`, `de`, `fr`, `es`, `it`, `zh`, `ko` | `Default (Disc channel 1)` |
| **Input / Playback** | `Edited Master playback` | On / Off | Off |
| **Tagging (XML Metabase)** | `Editable tags (XML metabase)` | On / Off | On |
| **Tagging (XML Metabase)** | `Store tags with ISO (.xml alongside image)` | On / Off (requires `Editable tags`) | Off |
| **Tagging (XML Metabase)** | `Linked 2CH/MCH tags` | On / Off (requires `Editable tags`) | On |

Use **Restore Defaults** to reset all dialog controls to their defaults. Changes to **Preferable area**, **Text language**, and **Edited Master playback** track durations apply on the next library scan or reload.

### XML Metabase Storage

The plugin uses the `foo_input_sacd` XML metabase schema (`<root><store id="<MD5>" type="SACD" version="1.2">...</store></root>`). `<MD5>` is the 32-character uppercase MD5 hash of the raw Master TOC (`LSN 510..519`, 20,480 bytes, identical across 2048-byte LSN and 2064-byte PSN rips):

- **Default (`Store tags with ISO` off):** `<fooyin_data_dir>/sacd_metabase/<MD5>.xml`
  - Standard Linux: `~/.local/share/fooyin/sacd_metabase/<MD5>.xml`
  - Flatpak: `~/.var/app/org.fooyin.fooyin/data/fooyin/sacd_metabase/<MD5>.xml`
  - Portable mode: `<fooyin_dir>/data/sacd_metabase/<MD5>.xml`
- **Sidecar (`Store tags with ISO` on):** `<iso_dir>/<iso_basename>.xml` (for example, `/music/Album.iso` maps to `/music/Album.xml`). If `<iso>.xml` is absent while `<MD5>.xml` exists, the plugin makes a one-time copy of the profile XML via `QSaveFile` and uses `<iso>.xml` for subsequent reads and writes.
- **Linked 2CH/MCH tags:** Synchronizes shared tags across stereo and multichannel areas when track counts match, while keeping ReplayGain, `DYNAMIC RANGE` / `ALBUM DYNAMIC RANGE`, and play counts independent per area.
- **Compatibility & safety:** The plugin writes normalized `0.0..1.0` ratings to `fmps_rating` (reading both `fmps_rating` and `rating` fields), accepts lowercase MD5 IDs and `&#13;`/`&#10;` newlines from existing `foo_input_sacd` files, preserves unknown `<albumart>` IDs on write, commits writes through `QSaveFile`, and skips overwriting malformed, unrelated, or multi-store XML files.

## Known Limitations & Host Notes

- **Unencrypted `.iso` images:** The plugin reads raw Scarletbook sectors without decryption and rejects encrypted SACD images.
- **`.iso` scope:** The plugin registers `.iso`; fooyin's built-in FFmpeg input handles standalone `.dsf` and `.dff` files.
- **PCM output:** fooyin's audio engine outputs PCM, so the plugin converts DSD to 32-bit or 64-bit float PCM with no native DSD or DoP passthrough.
- **FFmpeg DST decoder requirement:** Systems shipping `ffmpeg-free` (such as Fedora without RPM Fusion) omit the DST decoder and fail on DST-compressed SACD areas.
- **fooyin `0.16.x` `.iso` writability check:** The plugin writes tags and covers to external XML files without touching `.iso` images, yet fooyin `0.16.x`'s `AudioLoader::writeTrackMetadata` and `AudioLoader::writeTrackCover` open the `.iso` in `QIODevice::ReadWrite` mode before calling the plugin. Make read-only `.iso` files writable (`chmod 644`) before editing tags or covers; reading existing XML files works on read-only images.
- **fooyin `0.16.x` multi-subsong rescan:** Remove and re-add the folder (or reload the library) after changing **Preferable area**, **Text language**, or **Edited Master playback** on a scanned `.iso`. fooyin `0.16.x`'s `Track::uniqueFilepath()` omits the subsong index for non-CUE/non-chapter multi-subsong files, so in-place rescans miss those changes.
- **fooyin `0.16.x` editing during playback:** fooyin keys deferred metadata writes for a playing file by file path instead of subsong, so editing multiple tracks in the playing `.iso` discards earlier edits and flushes the last one after playback stops. Pause or stop playback before bulk-editing tags on a playing `.iso`.

## Development & Testing

Configure with testing enabled (the default in `CMakeLists.txt`) and run all 10 CTest targets (`generate_fixtures`, `sacd_core_unit`, `sacd_core_2048`, `sacd_core_2064_psn_and_md5`, `sacd_core_dst_raw`, `sacd_core_multisector_text`, `sacd_core_multisector_text_de`, `sacd_core_multisector_text_fallback`, `sacd_backend_full`, `sacd_metabase`):

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

Test harnesses under `tools/` generate synthetic fixtures with no copyrighted audio:

- `tools/make_sacd_iso.py`: generates synthetic 2048 LSN, 2064 PSN, DST raw, multi-sector text, 3.1/5.1, stereo-only, and Edited Master SACD ISOs.
- `tools/test_sacd_core.cpp`: Scarletbook parser, MD5, `SACD_IGL`, `SACDTTxt`, multi-language text selection and per-field fallback, `sample_frequency` validation, and frame reader tests.
- `tools/test_backend.cpp`: PCM sample rates (`44.1k..384k`), 64-bit float (`F64`) PCM output, ultrasonic LPF, speaker layouts (`0..6`), LFE, gain/ReplayGain bypass, overload logging, `readAudio()`/`takeWarnings()`/`abortToken()`/I/O error handling, text language settings, seeking, area fallback, and Edited Master decode tests.
- `tools/test_metabase.cpp`: `SacdMetabase` XML compatibility, ReplayGain, `WriteOptions`, linked 2CH/MCH rules, `StoreTagsWithIso` migration, safety guards, tombstones, concurrent read/write/migration synchronization, per-reader XML caching, and `SacdReader` tag/cover round-trip tests.

## Related fooyin Plugins

| Plugin | Scope |
| --- | --- |
| [fooyin-sacdiso](https://github.com/husubtw/fooyin-sacdiso) | Scarletbook SACD `.iso` (DSD64/DST) input plugin with `foo_input_sacd` XML metabase |
| [fooyin-dvda](https://github.com/husubtw/fooyin-dvda) | DVD-Audio (`.iso`, `AUDIO_TS.IFO`, `.aob`, `.mlp`, `.thd`) input plugin with CPPM/CPRM and `dvda_metabase` |
| [fooyin-drmeter](https://github.com/husubtw/fooyin-drmeter) | Offline Dynamic Range (TT DR14) scanner with `foo_dr.txt` logs and DR tag writing |

## License & Acknowledgments

This project uses the **GPL-3.0-or-later** license. See [LICENSE](LICENSE).

- **Upstream origin:** Originates from [herculepirate/fooyin-sacdiso](https://github.com/herculepirate/fooyin-sacdiso). This repository ([husubtw/fooyin-sacdiso](https://github.com/husubtw/fooyin-sacdiso)) maintains fooyin `0.16.0+` support (standalone CMake SDK build, 2064-byte PSN support, `libavutil >= 61.7.100` `AV_SAMPLE_FMT_DSD` pipeline, Edited Master playback, and XML metabase support).
- **[foo_input_sacd](https://sourceforge.net/projects/sacddecoder/)** (Super Audio CD Decoder, Copyright © 2011-2026 Maxim V. Anisiutkin, `LGPL-2.1-or-later`): reference for the compatible external XML metabase schema (`sacd_metabase` v1.2, album art IDs, tag-linking and sidecar migration), 2064-byte PSN and Master TOC MD5 conventions, Edited Master range behavior, and playback options.
- **[sacd-ripper](https://github.com/sacd-ripper/sacd-ripper)** (`GPL-2.0-or-later`): Scarletbook TOC layout, character set indices, and genre table documentation.
- **[fooyin](https://github.com/fooyin/fooyin)** (`GPL-3.0-or-later`), **[Qt 6](https://www.qt.io/)**, and **[FFmpeg](https://ffmpeg.org/)** (`libavcodec`, `libavutil`, `libswresample`).
