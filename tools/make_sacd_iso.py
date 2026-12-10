#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright © 2026, fooyin contributors
"""
Builds a small synthetic SACD (Scarletbook) ISO for testing the fooyin-sacdiso plugin.

- Area 1 (stereo, TWOCHTOC): two tracks. Left = 1 kHz sine, right = 2 kHz sine (track 1);
  left = 500 Hz, right = 3 kHz (track 2). Audio is uncompressed DSD (second order
  sigma-delta), densely packed across sectors so frames share sectors.
- Optionally Area 2 (multichannel, MULCHTOC) with one track where channel N carries
  (N+1)*500 Hz (default 5ch loudspeaker_config=3, customizable via --channels-multi /
  --loudspeaker-multi).

Usage:
  make_sacd_iso.py out.iso [--no-multi] [--only-multi] [--psn-2064] [--dst-raw]
                           [--channels-multi N] [--loudspeaker-multi C]
                           [--with-igl] [--with-emaster-gap] [--text-gap]
                           [--multisector-text] [--second-text-channel]
                           [--oob-text-offset] [--seconds-per-track N]
"""
import argparse
import math
import struct
import sys

SECTOR = 2048
PSN_SECTOR = 2064
PSN_HEADER = 12
PSN_TRAILER = 4
FRAME_RATE = 75
FRAME_BYTES_PER_CH = 4704  # 588 samples * 64 / 8
DSD_RATE = 2822400


def sigma_delta_2nd(freq, nbits, amp=0.5, phase=0.0):
    """Second order sigma-delta modulator, returns list of bits (0/1)."""
    bits = bytearray(nbits)
    i1 = 0.0
    i2 = 0.0
    y = 1.0
    w = 2.0 * math.pi * freq / DSD_RATE
    sin = math.sin
    for n in range(nbits):
        x = amp * sin(w * n + phase)
        i1 += x - y
        i2 += i1 - y
        y = 1.0 if i2 >= 0.0 else -1.0
        bits[n] = 1 if y > 0 else 0
    return bits


def pack_msb_first(bits):
    out = bytearray(len(bits) // 8)
    for i in range(len(out)):
        b = 0
        base = i * 8
        for k in range(8):
            b = (b << 1) | bits[base + k]
        out[i] = b
    return out


def tc_bytes(frame_index):
    m = frame_index // (60 * FRAME_RATE)
    s = (frame_index // FRAME_RATE) % 60
    f = frame_index % FRAME_RATE
    return bytes([m, s, f])


def tc_with_flags(frame_index):
    return tc_bytes(frame_index) + b"\x00"


def build_frames(freqs, nframes, first_frame_index, dst_raw=False):
    """Returns list of (timecode_index, bytes) uncompressed DSD frames, byte interleaved per channel."""
    chans = []
    total_bits = nframes * FRAME_BYTES_PER_CH * 8
    for freq in freqs:
        chans.append(pack_msb_first(sigma_delta_2nd(freq, total_bits)))
    frames = []
    for fi in range(nframes):
        lo = fi * FRAME_BYTES_PER_CH
        hi = lo + FRAME_BYTES_PER_CH
        data = bytearray(FRAME_BYTES_PER_CH * len(freqs))
        for ch, c in enumerate(chans):
            data[ch::len(freqs)] = c[lo:hi]
        frames.append((first_frame_index + fi, (b"\x00" + bytes(data)) if dst_raw else bytes(data)))
    return frames


def pack_sectors(frames, dst=False):
    """Densely packs frames into audio sectors. Returns (sectors, frame_start_sector list, frame_end_sector list)."""
    sectors = []
    starts = []
    ends = []
    fi = 0
    offset = 0  # offset into the current frame
    fsz = 4 if dst else 3  # frame info entry size
    while fi < len(frames):
        parts = []  # (frame_start, data, tc)
        used = 0
        nfi = 0
        cur_fi, cur_off = fi, offset
        sector_index = len(sectors)
        while cur_fi < len(frames) and len(parts) < 7:
            tc, data = frames[cur_fi]
            start_here = cur_off == 0
            np_ = len(parts) + 1
            nfi_ = nfi + (1 if start_here else 0)
            cap = SECTOR - (1 + 2 * np_ + fsz * nfi_) - used
            if cap <= 0:
                break
            cap = min(cap, 2045)
            take = min(len(data) - cur_off, cap)
            parts.append((start_here, data[cur_off:cur_off + take], tc))
            if start_here:
                nfi += 1
                starts.append(sector_index)
            used += take
            cur_off += take
            if cur_off == len(data):
                ends.append(sector_index)
                cur_fi += 1
                cur_off = 0
        fi, offset = cur_fi, cur_off

        # padding if the sector isn't full (end of stream)
        np_ = len(parts)
        header = 1 + 2 * np_ + fsz * nfi
        free = SECTOR - header - used
        pad_part = None
        if free > 0:
            if np_ < 7:
                np2 = np_ + 1
                header2 = 1 + 2 * np2 + fsz * nfi
                free2 = SECTOR - header2 - used
                if free2 > 0:
                    pad_part = (False, bytes(min(free2, 2045)), None)
                    np_ = np2
                    header = header2
                    free = free2
        hdr = bytes([(np_ << 5) | (nfi << 2) | (1 if dst else 0)])
        pinfo = bytearray()
        finfo = bytearray()
        body = bytearray()
        for start_here, data, tc in parts:
            b0 = (1 << 7 if start_here else 0) | (2 << 3) | ((len(data) >> 8) & 7)
            pinfo += bytes([b0, len(data) & 0xFF])
            body += data
            if start_here:
                finfo += tc_bytes(tc)
                if dst:
                    finfo += bytes([(5 << 2)])  # sector_count=5, stereo bits clear
        if pad_part:
            _, data, _ = pad_part
            b0 = (7 << 3) | ((len(data) >> 8) & 7)
            pinfo += bytes([b0, len(data) & 0xFF])
            body += data
        sector = bytearray(hdr + bytes(pinfo) + bytes(finfo) + bytes(body))
        sector += bytes(SECTOR - len(sector))
        assert len(sector) == SECTOR, len(sector)
        sectors.append(bytes(sector))
    return sectors, starts, ends


def build_master_toc(area1_toc, area1_toc2, area1_size, area2_toc, area2_toc2, area2_size, album, artist):
    toc = bytearray(SECTOR * 10)
    toc[0:8] = b"SACDMTOC"
    toc[8] = 1
    toc[9] = 0x14
    struct.pack_into(">H", toc, 16, 1)  # album set size
    struct.pack_into(">H", toc, 18, 1)  # sequence number
    toc[24:24 + 9] = b"TEST-0001"
    toc[40] = 1      # category = 1 (general genre table)
    toc[40 + 3] = 5  # album genre: Classical
    struct.pack_into(">I", toc, 64, area1_toc)
    struct.pack_into(">I", toc, 68, area1_toc2)
    struct.pack_into(">I", toc, 72, area2_toc)
    struct.pack_into(">I", toc, 76, area2_toc2)
    struct.pack_into(">H", toc, 84, area1_size)
    struct.pack_into(">H", toc, 86, area2_size)
    toc[88:88 + 9] = b"TEST-0001"
    struct.pack_into(">H", toc, 120, 2026)
    toc[122] = 10
    toc[123] = 8
    toc[128] = 1
    toc[136:138] = b"en"
    toc[138] = 2  # ISO 8859-1
    # SACDText sectors 1..8
    for i in range(8):
        base = SECTOR * (1 + i)
        toc[base:base + 8] = b"SACDText"
    base = SECTOR
    pos = 0x60

    def put(slot, text):
        nonlocal pos
        struct.pack_into(">H", toc, base + 16 + 2 * slot, pos)
        raw = text.encode("latin-1") + b"\x00"
        toc[base + pos:base + pos + len(raw)] = raw
        pos += len(raw) + 1

    put(0, album)
    put(1, artist)
    put(2, "Synthetic Records")
    put(11, "2026 Synthetic Disc Copyright")
    base_man = SECTOR * 9
    toc[base_man:base_man + 8] = b"SACD_Man"
    return bytes(toc)


DST_MODE = False
TEXT_GAP = 0
MULTISECTOR_TEXT = False
SECOND_TEXT_CHANNEL = False
OOB_TEXT_OFFSET = False
WITH_IGL = False


def write_track_text(t, start_sector, titles, performers, multisector, oob_offset=False):
    sectors_used = 3 if multisector else 1
    base = SECTOR * start_sector
    block_size = SECTOR * sectors_used
    t[base:base + 8] = b"SACDTTxt"
    pos = 0x1000 if multisector else (8 + 2 * len(titles) + 8)
    for i, (title, perf) in enumerate(zip(titles, performers)):
        if oob_offset and i == len(titles) - 1:
            # Test both near-end (pos + 4 > textSize) and far-past-end (0xFFFE) offsets.
            oob_pos = (block_size - 2) if len(titles) > 1 else 0xFFFE
            struct.pack_into(">H", t, base + 8 + 2 * i, oob_pos)
            continue
        struct.pack_into(">H", t, base + 8 + 2 * i, pos)
        blob = bytearray()
        blob += bytes([2, 0, 0, 0])
        blob += bytes([0x01, 0x20]) + title.encode("latin-1") + b"\x00"
        blob += bytes([0x02, 0x20]) + perf.encode("latin-1") + b"\x00"
        t[base + pos:base + pos + len(blob)] = blob
        pos += len(blob) + 2
    return sectors_used


def build_area_toc(ident, channels, loudspeaker, area_start, area_end, tracks, size_sectors, titles, performers):
    """tracks: list of dicts with start_lsn, length_lsn, start_frame, dur_frames."""
    toc = bytearray(SECTOR * size_sectors)
    t = toc
    t[0:8] = ident
    t[8] = 1
    t[9] = 0x14
    struct.pack_into(">H", t, 10, size_sectors)
    t[20] = 4  # sample frequency code
    t[21] = 0 if DST_MODE else 3  # frame format: 0 = DST, 3 = DSD 3-in-16
    t[32] = channels
    t[33] = loudspeaker & 0x1F  # lower 5 bits: loudspeaker_config
    t[34] = channels
    t[69] = len(tracks)
    struct.pack_into(">I", t, 72, area_start)
    struct.pack_into(">I", t, 76, area_end)
    t[80] = 2 if SECOND_TEXT_CHANNEL else 1  # text area count
    t[88:90] = b"en"
    t[90] = 2
    if SECOND_TEXT_CHANNEL:
        t[92:94] = b"de"
        t[94] = 2
    struct.pack_into(">H", t, 144, 152)
    t[152:152 + 12] = b"Test area ST"[:12]

    cur_sector = 1 + TEXT_GAP
    struct.pack_into(">H", t, 128, cur_sector)
    cur_sector += write_track_text(t, cur_sector, titles, performers, MULTISECTOR_TEXT, OOB_TEXT_OFFSET)
    if SECOND_TEXT_CHANNEL:
        alt_titles = [f"Alt {title}" for title in titles]
        alt_performers = [f"Alt {perf}" for perf in performers]
        cur_sector += write_track_text(t, cur_sector, alt_titles, alt_performers, MULTISECTOR_TEXT, False)

    if WITH_IGL:
        base = SECTOR * cur_sector
        t[base:base + 8] = b"SACD_IGL"
        for i in range(len(tracks)):
            code = f"USABC26000{i + 1:02d}".encode("ascii")[:12]
            t[base + 8 + i * 12:base + 8 + i * 12 + len(code)] = code
            # track_genre[i] starts at offset 3072 (8 + 255*12 + 4)
            t[base + 3072 + i * 4] = 1        # category = 1
            t[base + 3072 + i * 4 + 3] = 14 if (i % 2 == 0) else 23  # Jazz / Rock Music
        cur_sector += 2

    # SACDTRL1
    base = SECTOR * cur_sector
    t[base:base + 8] = b"SACDTRL1"
    for i, tr in enumerate(tracks):
        struct.pack_into(">I", t, base + 8 + 4 * i, tr["start_lsn"])
        struct.pack_into(">I", t, base + 8 + 255 * 4 + 4 * i, tr["length_lsn"])
    cur_sector += 1

    # SACDTRL2
    base = SECTOR * cur_sector
    t[base:base + 8] = b"SACDTRL2"
    for i, tr in enumerate(tracks):
        t[base + 8 + 4 * i:base + 8 + 4 * i + 4] = tc_with_flags(tr["start_frame"])
        t[base + 8 + 255 * 4 + 4 * i:base + 8 + 255 * 4 + 4 * i + 4] = tc_with_flags(tr["dur_frames"])
    cur_sector += 1

    assert cur_sector == size_sectors, (cur_sector, size_sectors)
    return bytes(t)


def wrap_psn_2064(image_2048):
    assert len(image_2048) % SECTOR == 0
    num_sectors = len(image_2048) // SECTOR
    out = bytearray(num_sectors * PSN_SECTOR)
    for lsn in range(num_sectors):
        dst_off = lsn * PSN_SECTOR
        # 12-byte PSN header (sector number + dummy sync) + 2048 payload + 4-byte EDC
        struct.pack_into(">I", out, dst_off, lsn + 0x030000)
        out[dst_off + PSN_HEADER:dst_off + PSN_HEADER + SECTOR] = image_2048[lsn * SECTOR:(lsn + 1) * SECTOR]
        struct.pack_into(">I", out, dst_off + PSN_HEADER + SECTOR, 0xDEADBEEF)
    return bytes(out)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("--no-multi", action="store_true")
    ap.add_argument("--only-multi", action="store_true", help="omit the stereo area and emit only MULCHTOC")
    ap.add_argument("--psn-2064", action="store_true", help="wrap sectors in 2064-byte PSN format (12+2048+4)")
    ap.add_argument("--dst-raw", action="store_true", help="DST sector layout with uncompressed (DstCoded=0) frames")
    ap.add_argument("--channels-multi", type=int, default=5, help="channel count for multichannel area (default 5)")
    ap.add_argument("--loudspeaker-multi", type=int, default=None, help="Scarletbook loudspeaker_config (0..6)")
    ap.add_argument("--with-igl", action="store_true", help="include 2-sector SACD_IGL (ISRC + track genres)")
    ap.add_argument("--with-emaster-gap", action="store_true", help="insert an inter-track pause between track 1 and 2")
    ap.add_argument("--text-gap", action="store_true", help="put an unused (zero) sector before the text sector in each area TOC")
    ap.add_argument("--multisector-text", action="store_true", help="place SACDTTxt records at 0x1000 after a zero padding sector")
    ap.add_argument("--second-text-channel", action="store_true", help="append a second consecutive SACDTTxt language channel")
    ap.add_argument("--oob-text-offset", action="store_true", help="write out-of-bounds SACDTTxt pointer for the last track in each area")
    ap.add_argument("--seconds-per-track", type=float, default=0.6)
    args = ap.parse_args()

    if args.no_multi and args.only_multi:
        ap.error("--no-multi and --only-multi cannot be combined")

    global DST_MODE, TEXT_GAP, MULTISECTOR_TEXT, SECOND_TEXT_CHANNEL, OOB_TEXT_OFFSET, WITH_IGL
    DST_MODE = args.dst_raw
    TEXT_GAP = 1 if args.text_gap else 0
    MULTISECTOR_TEXT = args.multisector_text
    SECOND_TEXT_CHANNEL = args.second_text_channel
    OOB_TEXT_OFFSET = args.oob_text_offset
    WITH_IGL = args.with_igl

    per_track = max(4, int(round(args.seconds_per_track * FRAME_RATE)))
    pregap = 10 if args.with_emaster_gap else 2
    inter_gap = 10 if args.with_emaster_gap else 0

    tt_sectors = 3 if MULTISECTOR_TEXT else 1
    tt_channels = 2 if SECOND_TEXT_CHANNEL else 1
    igl_sectors = 2 if WITH_IGL else 0
    area_toc_size = 1 + TEXT_GAP + tt_sectors * tt_channels + igl_sectors + 2

    AREA1_TOC1 = 540
    AREA1_TOC2 = 560
    AREA1_SIZE = area_toc_size
    AREA2_TOC1 = 580
    AREA2_TOC2 = 600
    AREA2_SIZE = area_toc_size
    AREA1_START = 700

    sectors = []
    area1_toc = None
    tracks = []
    area1_end = AREA1_START
    if not args.only_multi:
        print("generating stereo audio...", file=sys.stderr)
        pre = build_frames([440.0, 440.0], pregap, 0, args.dst_raw)
        t1 = build_frames([1000.0, 2000.0], per_track, pregap, args.dst_raw)
        gap = build_frames([750.0, 750.0], inter_gap, pregap + per_track, args.dst_raw) if inter_gap > 0 else []
        t2_start_tc = pregap + per_track + inter_gap
        t2 = build_frames([500.0, 3000.0], per_track, t2_start_tc, args.dst_raw)
        frames = pre + t1 + gap + t2
        sectors, starts, ends = pack_sectors(frames, args.dst_raw)

        fidx = {tc: i for i, (tc, _) in enumerate(frames)}
        for first_tc, count in ((pregap, per_track), (t2_start_tc, per_track)):
            s = starts[fidx[first_tc]]
            e = ends[fidx[first_tc + count - 1]]
            tracks.append(
                dict(start_lsn=AREA1_START + s, length_lsn=e - s + 1, start_frame=first_tc, dur_frames=count)
            )
        if not args.with_emaster_gap:
            # Classic layout: track 0 start_lsn starts at AREA1_START, pregap skipped by start_frame.
            tracks[0]["length_lsn"] += tracks[0]["start_lsn"] - AREA1_START
            tracks[0]["start_lsn"] = AREA1_START

        area1_end = AREA1_START + len(sectors) - 1
        area1_toc = build_area_toc(
            b"TWOCHTOC", 2, 0, AREA1_START, area1_end, tracks, AREA1_SIZE,
            ["Alpha tone", "Bravo tone"], ["Test Ensemble", "Test Ensemble"],
        )

    multi_sectors = []
    area2_toc = None
    area2_start = AREA1_START if args.only_multi else (area1_end + 20)
    if not args.no_multi:
        mch = args.channels_multi
        default_ls = {1: 5, 2: 0, 3: 6, 4: 1, 5: 3, 6: 4}.get(mch, 3)
        ls_cfg = default_ls if args.loudspeaker_multi is None else args.loudspeaker_multi
        print(f"generating {mch}ch (ls={ls_cfg}) audio...", file=sys.stderr)
        mframes = build_frames([500.0 * (i + 1) for i in range(mch)], per_track, 0, args.dst_raw)
        multi_sectors, mstarts, mends = pack_sectors(mframes, args.dst_raw)
        mtracks = [dict(start_lsn=area2_start, length_lsn=len(multi_sectors), start_frame=0, dur_frames=per_track)]
        area2_toc = build_area_toc(
            b"MULCHTOC", mch, ls_cfg, area2_start, area2_start + len(multi_sectors) - 1, mtracks, AREA2_SIZE,
            ["Surround tone"], ["Test Ensemble"],
        )

    master = build_master_toc(
        0 if args.only_multi else AREA1_TOC1,
        0 if args.only_multi else AREA1_TOC2,
        0 if args.only_multi else AREA1_SIZE,
        0 if args.no_multi else AREA2_TOC1,
        0 if args.no_multi else AREA2_TOC2,
        0 if args.no_multi else AREA2_SIZE,
        "Synthetic SACD", "Test Ensemble",
    )

    total_sectors = (area2_start + len(multi_sectors) + 8) if not args.no_multi else (area1_end + 8)
    image = bytearray(SECTOR * total_sectors)
    image[510 * SECTOR:510 * SECTOR + len(master)] = master
    if area1_toc:
        image[AREA1_TOC1 * SECTOR:AREA1_TOC1 * SECTOR + len(area1_toc)] = area1_toc
        image[AREA1_TOC2 * SECTOR:AREA1_TOC2 * SECTOR + len(area1_toc)] = area1_toc
    if area2_toc:
        image[AREA2_TOC1 * SECTOR:AREA2_TOC1 * SECTOR + len(area2_toc)] = area2_toc
        image[AREA2_TOC2 * SECTOR:AREA2_TOC2 * SECTOR + len(area2_toc)] = area2_toc
    for i, s in enumerate(sectors):
        image[(AREA1_START + i) * SECTOR:(AREA1_START + i + 1) * SECTOR] = s
    for i, s in enumerate(multi_sectors):
        image[(area2_start + i) * SECTOR:(area2_start + i + 1) * SECTOR] = s

    final_bytes = wrap_psn_2064(image) if args.psn_2064 else bytes(image)
    with open(args.out, "wb") as f:
        f.write(final_bytes)
    print("wrote", args.out, len(final_bytes), "bytes;", len(sectors), "stereo sectors;", len(multi_sectors),
          "multichannel sectors; tracks:", tracks, file=sys.stderr)


if __name__ == "__main__":
    main()
