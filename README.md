# fooyin SACD ISO plugin

An input plugin for the [fooyin](https://github.com/fooyin/fooyin) music player that plays **Super Audio CD disc images** (`.iso`). Add a folder of SACD ISOs to your library and every track appears as a normal playlist entry with its title, performer, ReplayGain, cover art, and other disc metadata.

## Features

- Recognises both **2048-byte LSN** and **2064-byte raw PSN** Scarletbook SACD images and lists tracks from the **stereo** and/or **multichannel** area (with automatic fallback when only one area exists on the disc).
- Reads disc and track text: title, performer, composer, songwriter, arranger, ISRC, per-track and disc genre (`SACD_IGL`), year/date, catalogue number, publisher, copyright, and area information.
- Decodes **DSD** and **DST**-compressed audio through FFmpeg (`libavcodec` + `libswresample`), using FFmpeg 9.1+ `AV_SAMPLE_FMT_DSD` single-resampler conversion when available (with automatic fallback on older FFmpeg).
- Converts DSD to PCM at **44.1, 48, 88.2, 96, 176.4, 192, 352.8, or 384 kHz** (default `176.4 kHz`), with optional manual gain (`-24.0..+24.0 dB`, ReplayGain-aware), **LFE ±10 dB** adjustment, rate-limited overload logging, and **Edited Master playback**.
- Maps Scarletbook `loudspeaker_config` (`0..6`) to fooyin channel layouts (mono, stereo, 3.0, quad, 3.1, 5.0, 5.1).
- Seeking using the track timecodes stored on the disc.
- **`foo_input_sacd`-compatible external XML metabase** for non-destructive tag editing, ReplayGain, ratings, play counts, and cover art (`Front`, `Back`, `Artist`, `Other`) without ever modifying the `.iso` image, including **Store tags with ISO** (one-way migration) and **Linked 2CH/MCH tags** (preserving per-area ReplayGain and Dynamic Range tags).
- Folder cover art fallback (`cover.jpg` / `folder.jpg` next to the `.iso`) when no XML `<albumart>` is stored.

## Requirements

- fooyin **0.16.0** (or compatible SDK/source tree).
- Qt6 (`Qt6Core`, `Qt6Gui`, `Qt6Widgets`) — zero extra XML dependencies (uses `Qt6Core` `QXmlStreamReader`/`QXmlStreamWriter`/`QSaveFile`).
- FFmpeg (`libavcodec`, `libavutil`, `libswresample`) with DSD and DST decoders.

## Build & Install

The plugin is a compiled `.so` that must be built against the **exact fooyin version** (and matching Qt/FFmpeg libraries) you run. **Rebuild after every fooyin update.**

### Standalone CMake Build (Fooyin SDK 0.16.0)

When your distribution installs the Fooyin development SDK (`/usr/lib/cmake/fooyin`, `/usr/include/fooyin` — included in the Arch Linux `fooyin` package), you can build and test directly in seconds without cloning fooyin:

```sh
cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
ninja -C build
ctest --test-dir build --output-on-failure
install -Dm755 build/plugin/fyplugin_sacdiso.so ~/.local/lib/fooyin/plugins/fyplugin_sacdiso.so
```

Verify there are no unresolved symbols:

```sh
ldd -r ~/.local/lib/fooyin/plugins/fyplugin_sacdiso.so
```

### Flatpak (Flathub)

Flatpak apps use their own Qt and FFmpeg, so the plugin has to be built inside the matching KDE SDK:

```sh
sh scripts/build-flatpak.sh
```

Give Flatpak access to your ISO folder if needed:

```sh
flatpak override --user --filesystem=/path/to/your/isos:rw org.fooyin.fooyin
```

### Build Scripts (In-Tree Fallback)

If your distro package does not ship the Fooyin CMake SDK, `scripts/build-native.sh` clones the matching `v$FOOYIN_VERSION` source, copies `plugin/` into `src/plugins/sacdiso`, builds `fyplugin_sacdiso.so`, and installs it to `~/.local/lib/fooyin/plugins/`:

```sh
sh scripts/build-native.sh
```

Or specify a version explicitly:

```sh
FOOYIN_VERSION=0.16.0 sh scripts/build-native.sh
```

## Use

1. Restart fooyin, then open **Settings → Plugins** and check that **SACD ISO** is listed and enabled (*Initialised*, not *Invalid*).
2. Add the folder containing your `.iso` files to the library.
3. Tracks show up with their disc metadata and any existing XML metabase tags/artwork.

## Settings

**Settings → Plugins → SACD ISO**

| Section | Setting | Options | Default |
|---|---|---|---|
| **Output (PCM)** | PCM sample rate | `44.1 / 48 / 88.2 / 96 / 176.4 / 192 / 352.8 / 384 kHz` | `176.4 kHz` |
| **Output (PCM)** | Gain | `-24.0` to `+24.0 dB` (`0.5 dB` step) | `0.0 dB` |
| **Output (PCM)** | Apply gain when ReplayGain is present | On / Off | Off |
| **Output (PCM)** | LFE adjust | `-10 dB / 0 dB (Unchanged) / +10 dB` | `0 dB` |
| **Output (PCM)** | Log overloads | On / Off | Off |
| **Input / Playback** | Preferable area | Stereo and multichannel / Stereo only / Multichannel only | Stereo and multichannel |
| **Input / Playback** | Edited Master playback | On / Off | Off |
| **Tagging (XML Metabase)** | Editable tags (XML metabase) | On / Off | On |
| **Tagging (XML Metabase)** | Store tags with ISO (`.xml` alongside image) | On / Off | Off |
| **Tagging (XML Metabase)** | Linked 2CH/MCH tags | On / Off | On |

## XML Metabase Storage Paths

The plugin uses the `foo_input_sacd` XML metabase schema (`<root><store id="<MD5>" type="SACD" version="1.2">...</store></root>`), where `<MD5>` is the MD5 hash of the raw Master TOC (`LSN 510..519`, 20,480 bytes — identical for 2048-byte LSN and 2064-byte PSN rips):

- **Default (`Store tags with ISO` off):** `<fooyin_data_dir>/sacd_metabase/<MD5>.xml`
  - Standard Linux: `~/.local/share/fooyin/sacd_metabase/<MD5>.xml`
  - Flatpak: `~/.var/app/org.fooyin.fooyin/data/fooyin/sacd_metabase/<MD5>.xml`
  - Portable mode: `<fooyin_dir>/data/sacd_metabase/<MD5>.xml`
- **Sidecar (`Store tags with ISO` on):** `<iso_dir>/<iso_basename>.xml` (e.g. `/music/Album.iso` → `/music/Album.xml`).
  - If `<iso>.xml` does not exist yet and the profile `<MD5>.xml` exists, it is copied once to `<iso>.xml`, and subsequent reads/writes use `<iso>.xml`.
- Existing `foo_input_sacd` XML files (including unknown `<albumart>` IDs such as `icon=2` and `disc=6`, double-escaped `&#13;`/`&#10;` newlines, and lowercase MD5 IDs) are read and preserved cleanly. Writes are atomic via `QSaveFile`.

## Verified Fooyin 0.16.0 Limitations

- **`.iso` writability required for tag/cover edits:** Even though this plugin never writes to `.iso` files, fooyin `0.16.0`'s `AudioLoader::writeTrackMetadata` and `AudioLoader::writeTrackCover` open the `.iso` in `QIODevice::ReadWrite` mode before invoking `AudioReader`. Read-only `.iso` files (`chmod 444` or read-only mounts) cannot be edited from fooyin until made writable (`chmod 644`), though existing XML files are still read normally.
- **Area selection & multi-subsong rescan:** Changing **Preferable area** takes effect on the next library scan. In fooyin `0.16.0`, `Track::uniqueFilepath()` does not include the subsong index for non-CUE/non-chapter multi-subsong files, so if you change the area selection for an already-scanned `.iso`, remove and re-add the folder (or reload the library) rather than relying on an in-place rescan.
- **Editing tags while playing an `.iso`:** In fooyin `0.16.0`, deferred metadata writes for an actively playing file are keyed by physical file path (not subsong), so editing multiple subsongs of the same `.iso` while it is playing only flushes the last edited subsong when playback stops. Pause/stop playback before bulk-editing tags on the playing `.iso`.
- **PCM output only:** fooyin's audio engine is PCM-only; DSD is decoded to PCM (no native DSD/DoP passthrough).

## Development & Tests

Synthetic test fixtures under `tools/` allow full end-to-end verification without any copyrighted audio:

- `tools/make_sacd_iso.py` — generates synthetic 2048 LSN, 2064 PSN, DST raw, multi-sector text, 3.1/5.1, stereo-only, and Edited Master SACD ISOs.
- `tools/test_sacd_core.cpp` — Scarletbook parser, MD5, `SACD_IGL`, `SACDTTxt`, and frame reader tests.
- `tools/test_backend.cpp` — PCM rate (`44.1k..384k`), speaker layout (`0..6`), LFE, gain/ReplayGain bypass, overload logging, seek, and EMaster decode tests.
- `tools/test_metabase.cpp` — `SacdMetabase` XML schema compatibility, ReplayGain, `WriteOptions`, linked 2CH/MCH bug-fix tests, `StoreTagsWithIso` migration, and full `SacdReader` tag/cover round-trip tests.

## Credits & License

- **Upstream origin:** Originally created by [herculepirate/fooyin-sacdiso](https://github.com/herculepirate/fooyin-sacdiso). This repository is an independently maintained continuation updated for **fooyin 0.16.0+** (standalone CMake SDK build, 2064-byte PSN support, FFmpeg 9.1 `AV_SAMPLE_FMT_DSD` pipeline, Edited Master playback, and XML metabase support).
- **[foo_input_sacd](https://sourceforge.net/projects/sacddecoder/)** (Super Audio CD Decoder, Copyright © 2011–2026 Maxim V. Anisiutkin, `LGPL-2.1-or-later`): reference for the compatible external XML metabase schema (`sacd_metabase` v1.2, album art IDs, tag-linking/sidecar migration), 2064-byte PSN and Master TOC MD5 conventions, Edited Master range behavior, and playback options.
- **[sacd-ripper](https://github.com/sacd-ripper/sacd-ripper)** (`GPL-2.0-or-later`): Scarletbook TOC layout, character set indices, and genre table documentation.
- **[fooyin](https://github.com/fooyin/fooyin)** (`GPL-3.0-or-later`), **[Qt6](https://www.qt.io/)**, and **[FFmpeg](https://ffmpeg.org/)** (`libavcodec`, `libavutil`, `libswresample`).

Licensed under **GPL-3.0-or-later**, the same as fooyin. See [LICENSE](LICENSE).
