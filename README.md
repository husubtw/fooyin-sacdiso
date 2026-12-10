# fooyin SACD ISO plugin

An input plugin for [fooyin](https://github.com/fooyin/fooyin) that plays **Super Audio CD disc images** (`.iso`). Add a folder of SACD ISOs to your library and each track appears as a playlist entry with Scarletbook disc metadata plus optional external XML tags, ReplayGain, and cover art.

## Features

- Reads **2048-byte LSN** and **2064-byte raw PSN** Scarletbook SACD images, exposing tracks from the **stereo** and/or **multichannel** area (falling back to the available area on single-area discs).
- Extracts disc and track text: album/disc title, artist, performer, composer, songwriter (`LYRICIST`), arranger (`ARRANGER`), comment, year/date, multi-disc numbers, catalogue number (`CATALOGNUMBER`), publisher (`LABEL`), copyright (`COPYRIGHT`), disc genres (Master TOC), per-track genre and ISRC (`SACD_IGL`), and `SACD_AREA`.
- Decodes **DSD** and **DST**-compressed audio through FFmpeg (`libavcodec` + `libswresample`), using the single-resampler `AV_SAMPLE_FMT_DSD` path when built against `libavutil >= 61.7.100` and falling back to the float PCM path on older FFmpeg (`>= 5.1`).
- Converts DSD to 32-bit float PCM at **44.1, 48.0, 88.2, 96.0, 176.4, 192.0, 352.8, or 384.0 kHz** (default `176.4 kHz`), with optional manual gain (`-24.0` to `+24.0 dB`, skipped when a track has ReplayGain unless you enable the override), **LFE ±10 dB** adjustment, rate-limited overload logging (up to 16 warnings per track), and **Edited Master playback**.
- Maps Scarletbook `loudspeaker_config` (`0..6`) to fooyin channel layouts (mono, stereo, 3.0, quad, 3.1, 5.0, 5.1).
- Seeks via track timecodes stored on the disc.
- Uses a **`foo_input_sacd`-compatible external XML metabase** (v1.2) for tag edits, ReplayGain, ratings, play counts, and cover art (`Front`, `Back`, `Artist`, `Other`) without modifying the `.iso`, including **Store tags with ISO** (one-way migration) and **Linked 2CH/MCH tags** (preserving per-area ReplayGain, Dynamic Range, and play counts).
- Returns empty cover data when the XML metabase has no `<albumart>`, so fooyin falls back to folder artwork next to the `.iso`.

## Requirements

- **fooyin `0.16.0+`**: installed SDK/headers or matching source tree.
- **Qt 6 (`>= 6.4`)**: `Qt6Core`, `Qt6Gui`, `Qt6Widgets`, plus `Qt6Network` for tests. No external XML library needed (`QXmlStreamReader`, `QXmlStreamWriter`, `QSaveFile`).
- **FFmpeg (`>= 5.1`)**: `libavcodec`, `libavutil`, and `libswresample` with `DSD` and `DST` decoders:
  - `FFmpeg >= 5.1`: float PCM decode + `libswresample` path.
  - `libavutil >= 61.7.100`: raw `AV_SAMPLE_FMT_DSD` single-resampler path (CMake detects this at configure time).
- **Build tools (from source):** C++20 compiler (`g++` or `clang++`), `CMake >= 3.19`, `Ninja`, `pkg-config`, and `Python 3` (CMake requires Python 3 when `BUILD_TESTING=ON` to generate synthetic ISO fixtures).

> [!WARNING]
> **Fedora `ffmpeg-free` caveat:** Fedora's default `libavcodec-free` omits the `DST` decoder, so DST-compressed SACDs fail to decode (and `sacd_backend_full` fails). Install RPM Fusion's `ffmpeg` (and `ffmpeg-devel` to build from source), which shares the same SONAME as `ffmpeg-free`.

## Install

This plugin is a compiled shared library tied to your fooyin, Qt, and FFmpeg ABI. **Rebuild or reinstall it after each fooyin update.**

### Prebuilt `.fyplugin` (Ubuntu 24.04 / `linux-x64`)

Download `fooyin-sacdiso-linux-x64.fyplugin` and `SHA256SUMS.txt` from [GitHub Releases](https://github.com/husubtw/fooyin-sacdiso/releases).

> [!IMPORTANT]
> The release `.fyplugin` targets the **Ubuntu 24.04 / fooyin 0.16.0 / Qt 6.4 (`linux-x64`)** ABI. On Arch Linux, Fedora, Flatpak, or non-x64 systems, build from source against your system's fooyin SDK or Flatpak runtime.

1. Verify the checksum:

   ```sh
   sha256sum -c SHA256SUMS.txt
   ```

2. Install in fooyin under **Settings → Plugins → Install Plugin** (select the `.fyplugin` file), or extract `linux-x64/fyplugin_sacdiso.so` to `~/.local/lib/fooyin/plugins/fyplugin_sacdiso.so`.
3. Restart fooyin.

### Build Script (Native Linux)

`./scripts/build-native.sh` handles standalone and in-tree builds:

- If your system has a `Fooyin >= 0.16.0` CMake config (`FooyinConfig.cmake` / `fooyin-devel`) and `FOOYIN_VERSION` is unset, it runs a **standalone** build.
- Otherwise, it detects your `fooyin` version (`dpkg-query`, `rpm`, `pacman`, or `fooyin --version`), clones `v$FOOYIN_VERSION` from upstream `fooyin`, builds `sacdiso` **in-tree**, and installs `fyplugin_sacdiso.so`. The script rejects `fooyin-git` unless you set `FOOYIN_VERSION`.

```sh
./scripts/build-native.sh
```

Environment overrides:

- `FOOYIN_VERSION=0.16.0`: force an in-tree build against that fooyin tag.
- `DEST=/custom/plugins/dir`: override the install directory (default: `~/.local/lib/fooyin/plugins`).
- `SACDISO_WORK=/tmp/sacdiso-work`: override the build cache directory (default: `~/.cache/fooyin-sacdiso-build`).

### Build Script (Flatpak / Flathub)

Flatpak builds of fooyin bundle their own Qt and FFmpeg runtimes. `./scripts/build-flatpak.sh` detects your `org.fooyin.fooyin` version and runtime (`org.kde.Platform/<arch>/<branch>`), installs the matching `org.kde.Sdk` (`--system` or `--user`), and compiles inside that SDK (including `aarch64`). On older SDKs without `taglib`, it builds `taglib 1.13.1` into a scratch prefix before installing `fyplugin_sacdiso.so` to `~/.var/app/org.fooyin.fooyin/.local/lib/fooyin/plugins/`. It supports `DEST` and `SACDISO_WORK` overrides.

```sh
./scripts/build-flatpak.sh
```

Grant Flatpak access to ISO folders outside `Music`/`Downloads` (`:rw` enables XML tag and cover edits):

```sh
flatpak override --user --filesystem=/path/to/your/isos:rw org.fooyin.fooyin
```

### Manual Standalone CMake Build

Build with CMake if you have the Fooyin 0.16.0+ development SDK (`fooyin` on Arch Linux, `fooyin-devel` on Fedora, or an extracted Fooyin SDK tarball passed via `-DCMAKE_PREFIX_PATH=/path/to/fooyin-sdk`):

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
install -Dm755 build/plugin/fyplugin_sacdiso.so ~/.local/lib/fooyin/plugins/fyplugin_sacdiso.so
```

Check for missing libraries or unresolved symbols:

```sh
ldd -r ~/.local/lib/fooyin/plugins/fyplugin_sacdiso.so
```

## Use

1. Restart fooyin, open **Settings → Plugins**, and check that **SACD ISO** shows as *Initialised*.
2. Add a directory containing `.iso` images to your fooyin library.
3. Tracks load with Scarletbook metadata plus any existing XML metabase tags or artwork.

## Settings

Open **Settings → Plugins → SACD ISO** (`SACD ISO Settings`):

| Section | Setting | Options / Range | Default |
|---|---|---|---|
| **Output (PCM)** | `PCM sample rate` | `44.1 / 48.0 / 88.2 / 96.0 / 176.4 / 192.0 / 352.8 / 384.0 kHz` | `176.4 kHz` |
| **Output (PCM)** | `Gain` | `-24.0` to `+24.0 dB` (`0.5 dB` step) | `0.0 dB` |
| **Output (PCM)** | `Apply gain when ReplayGain is present` | On / Off | Off |
| **Output (PCM)** | `LFE adjust` | `-10 dB` / `0 dB (Unchanged)` / `+10 dB` | `0 dB (Unchanged)` |
| **Output (PCM)** | `Log overloads` | On / Off | Off |
| **Input / Playback** | `Preferable area` | `Stereo and multichannel` / `Stereo only` / `Multichannel only` | `Stereo and multichannel` |
| **Input / Playback** | `Edited Master playback` | On / Off | Off |
| **Tagging (XML Metabase)** | `Editable tags (XML metabase)` | On / Off | On |
| **Tagging (XML Metabase)** | `Store tags with ISO (.xml alongside image)` | On / Off (requires `Editable tags`) | Off |
| **Tagging (XML Metabase)** | `Linked 2CH/MCH tags` | On / Off (requires `Editable tags`) | On |

Updated **Preferable area** selections and **Edited Master playback** durations apply on the next library scan or reload.

## XML Metabase Storage

The plugin uses the `foo_input_sacd` XML metabase schema (`<root><store id="<MD5>" type="SACD" version="1.2">...</store></root>`). The `<MD5>` attribute is the 32-character uppercase MD5 hash of the raw Master TOC (`LSN 510..519`, 20,480 bytes, identical across 2048-byte LSN and 2064-byte PSN rips):

- **Default (`Store tags with ISO` off):** `<fooyin_data_dir>/sacd_metabase/<MD5>.xml`
  - Standard Linux: `~/.local/share/fooyin/sacd_metabase/<MD5>.xml`
  - Flatpak: `~/.var/app/org.fooyin.fooyin/data/fooyin/sacd_metabase/<MD5>.xml`
  - Portable mode: `<fooyin_dir>/data/sacd_metabase/<MD5>.xml`
- **Sidecar (`Store tags with ISO` on):** `<iso_dir>/<iso_basename>.xml` (for example, `/music/Album.iso` → `/music/Album.xml`).
  - If `<iso>.xml` does not exist and the profile `<MD5>.xml` does, the plugin copies the profile file once via `QSaveFile` and uses `<iso>.xml` for later reads and writes.
- The plugin preserves existing `foo_input_sacd` XML files (unknown `<albumart>` IDs, `&#13;`/`&#10;` newlines, lowercase MD5 IDs), writes through `QSaveFile` for atomic commits, and refuses to overwrite unrelated or multi-store XML files.

## Known Limitations

- **Unencrypted `.iso` images:** The plugin reads raw Scarletbook sectors without decryption and does not play encrypted SACD images.
- **`.iso` extension scope:** The plugin registers `.iso` files; fooyin's built-in FFmpeg input handles standalone `.dsf` and `.dff` files.
- **PCM output:** fooyin's audio engine outputs PCM, so the plugin decodes DSD to 32-bit float PCM with no native DSD or DoP passthrough.
- **DST requires an FFmpeg DST decoder:** Systems shipping `ffmpeg-free` (such as Fedora without RPM Fusion) cannot decode DST-compressed SACD areas.
- **fooyin 0.16.0 `.iso` writability check:** The plugin writes tags and covers to external XML files and leaves `.iso` files untouched, but fooyin `0.16.0`'s `AudioLoader::writeTrackMetadata` and `AudioLoader::writeTrackCover` open the `.iso` in `QIODevice::ReadWrite` mode first. fooyin blocks edits on read-only `.iso` files (`chmod 444` or read-only mounts) until you make them writable (`chmod 644`), though the plugin reads existing XML files.
- **fooyin 0.16.0 multi-subsong rescan:** Remove and re-add the folder (or reload the library) after changing **Preferable area** or **Edited Master playback** on a scanned `.iso`. fooyin `0.16.0`'s `Track::uniqueFilepath()` omits the subsong index for non-CUE/non-chapter multi-subsong files, so in-place rescans miss those changes.
- **fooyin 0.16.0 editing during playback:** fooyin keys deferred metadata writes for a playing file by file path rather than subsong, so editing multiple tracks in the playing `.iso` discards earlier edits and flushes the last one when playback stops. Pause or stop playback before bulk-editing tags on a playing `.iso`.

## Packaging & Testing

### Running the Test Suite

Configure with testing enabled (the default in `CMakeLists.txt`) and run all 8 CTest tests (`generate_fixtures`, `sacd_core_unit`, `sacd_core_2048`, `sacd_core_2064_psn_and_md5`, `sacd_core_dst_raw`, `sacd_core_multisector_text`, `sacd_backend_full`, `sacd_metabase`):

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

You can verify the plugin end to end without copyrighted audio using the synthetic fixtures under `tools/`:

- `tools/make_sacd_iso.py`: generates synthetic 2048 LSN, 2064 PSN, DST raw, multi-sector text, 3.1/5.1, stereo-only, and Edited Master SACD ISOs.
- `tools/test_sacd_core.cpp`: Scarletbook parser, MD5, `SACD_IGL`, `SACDTTxt`, and frame reader tests.
- `tools/test_backend.cpp`: PCM sample rates (`44.1k..384k`), speaker layouts (`0..6`), LFE, gain/ReplayGain bypass, overload logging, seeking, area fallback, and Edited Master decode tests.
- `tools/test_metabase.cpp`: `SacdMetabase` XML compatibility, ReplayGain, `WriteOptions`, linked 2CH/MCH rules, `StoreTagsWithIso` migration, safety guards, and `SacdReader` tag/cover round-trip tests.

### Packaging a `.fyplugin` Bundle

Bundle packaging requires Fooyin `0.16.0+` (`create_fooyin_plugin_bundle`). Add `-DCMAKE_PREFIX_PATH=/path/to/fooyin-sdk` if you are building against an extracted SDK tarball:

```sh
cmake -S . -B build-bundle -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DSACDISO_BUILD_BUNDLE=ON \
  -DBUILD_TESTING=OFF
cmake --build build-bundle --target package_plugin
```

This creates `build-bundle/fooyin-sacdiso-linux-x64.fyplugin` (or `linux-arm64` on aarch64) containing `linux-x64/fyplugin_sacdiso.so` (matching the target platform), `licenses/LICENSE`, and `README.md`.

## Credits & License

- **Upstream origin:** Forked from [herculepirate/fooyin-sacdiso](https://github.com/herculepirate/fooyin-sacdiso). This repository ([husubtw/fooyin-sacdiso](https://github.com/husubtw/fooyin-sacdiso)) continues maintenance for **fooyin 0.16.0+** (standalone CMake SDK build, 2064-byte PSN support, `libavutil >= 61.7.100` `AV_SAMPLE_FMT_DSD` pipeline, Edited Master playback, and XML metabase support).
- **[foo_input_sacd](https://sourceforge.net/projects/sacddecoder/)** (Super Audio CD Decoder, Copyright © 2011–2026 Maxim V. Anisiutkin, `LGPL-2.1-or-later`): reference for the compatible external XML metabase schema (`sacd_metabase` v1.2, album art IDs, tag-linking/sidecar migration), 2064-byte PSN and Master TOC MD5 conventions, Edited Master range behavior, and playback options.
- **[sacd-ripper](https://github.com/sacd-ripper/sacd-ripper)** (`GPL-2.0-or-later`): Scarletbook TOC layout, character set indices, and genre table documentation.
- **[fooyin](https://github.com/fooyin/fooyin)** (`GPL-3.0-or-later`), **[Qt6](https://www.qt.io/)**, and **[FFmpeg](https://ffmpeg.org/)** (`libavcodec`, `libavutil`, `libswresample`).

Licensed under **GPL-3.0-or-later**, the same as fooyin. See [LICENSE](LICENSE).
