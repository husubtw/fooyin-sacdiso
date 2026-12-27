// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright © 2026, fooyin contributors

#include "sacdimage.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDebug>
#include <QFile>
#include <QStringList>

#include <cmath>
#include <cstring>

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
#include <libavutil/samplefmt.h>
#include <libavutil/version.h>
#include <libswresample/swresample.h>
}

#if defined(SACDISO_HAVE_FFMPEG_DSD_FMT)
#define SACDISO_USE_FFMPEG_DSD_FMT SACDISO_HAVE_FFMPEG_DSD_FMT
#elif defined(LIBAVUTIL_VERSION_INT) && LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(61, 7, 100)
#define SACDISO_USE_FFMPEG_DSD_FMT 1
#else
#define SACDISO_USE_FFMPEG_DSD_FMT 0
#endif

using namespace Fooyin::SacdIso;

namespace {
double goertzel(const std::vector<float>& x, int ch, int channels, double freq, double rate, size_t skip)
{
    const auto uChannels = static_cast<size_t>(channels);
    const auto uCh       = static_cast<size_t>(ch);
    const double w       = 2.0 * M_PI * freq / rate;
    const double c       = 2.0 * std::cos(w);
    double s1            = 0.0;
    double s2            = 0.0;
    const size_t n       = x.size() / uChannels;
    size_t cnt           = 0;
    for(size_t i = skip; i < n; ++i) {
        const double v  = x[i * uChannels + uCh];
        const double s0 = v + c * s1 - s2;
        s2              = s1;
        s1              = s0;
        ++cnt;
    }
    if(cnt == 0) {
        return 0.0;
    }
    const double p = s1 * s1 + s2 * s2 - c * s1 * s2;
    return std::sqrt(std::max(0.0, p)) * 2.0 / static_cast<double>(cnt);
}

void writeBe16(uint8_t* p, uint16_t v)
{
    p[0] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[1] = static_cast<uint8_t>(v & 0xFF);
}

void writeBe32(uint8_t* p, uint32_t v)
{
    p[0] = static_cast<uint8_t>((v >> 24) & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[3] = static_cast<uint8_t>(v & 0xFF);
}

int runUnitTests()
{
    int errors = 0;
    auto check = [&](bool cond, const char* msg) {
        if(!cond) {
            qWarning() << "UNIT TEST FAIL:" << msg;
            ++errors;
        }
    };

    // 1. In-memory Scarletbook unit fixture covering:
    //    - loudspeakerConfig lower 5 bits (base[33] = 0x04 -> 5.1, NOT 0x04 >> 3 == 0)
    //    - 2-sector SACD_IGL (ISRC on track 175 beyond 2048 bytes + per-track genre + category!=1 filtering)
    //    - Shift-JIS CJK string with one invalid/unmapped RIS-506 byte preserved (not turned into Latin-1 mojibake)
    //    - album_genre category=2 rejected, disc_genre category=1 accepted
    //    - LSN uint32 overflow clamping (rangeEndLsn >= rangeStartLsn)
    //    - lastTimecode() returning LAST frame in a multi-frame sector (not first)
    //    - Master TOC MD5 exact match against independent QCryptographicHash::Md5 over LSN 510..519
    constexpr int TotalSectors = 560;
    QByteArray img(TotalSectors * SacdSectorSize, '\0');
    auto* base = reinterpret_cast<uint8_t*>(img.data());

    // Master TOC at LSN 510 (10 sectors)
    uint8_t* m = base + SacdMasterTocLsn * SacdSectorSize;
    std::memcpy(m, "SACDMTOC", 8);
    m[8] = 1;
    m[9] = 0x14;
    // album_genre[0]: category=2 (RIAJ Japanese genre -> must be ignored!)
    m[40]     = 2;
    m[40 + 3] = 5;
    // disc_genre[0]: category=1, genre=14 ("Jazz") -> must be accepted!
    m[104]     = 1;
    m[104 + 3] = 14;
    // Area 1 TOC at LSN 520 (only area1Toc2 set to test fallback when area1Toc1 == 0!)
    writeBe32(m + 64, 0);
    writeBe32(m + 68, 520);
    writeBe16(m + 84, 6); // 6 sectors: hdr + SACDTTxt + SACD_IGL(2) + SACDTRL1 + SACDTRL2
    // Locale 0: Shift-JIS (charset 3)
    m[136] = 'j';
    m[137] = 'a';
    m[138] = 3;

    // Master SACDText (LSN 511): Shift-JIS "音楽" (0x89 0xB9 0x8A 0x79) + invalid byte 0xFD + "SACD"
    uint8_t* mt = m + SacdSectorSize;
    std::memcpy(mt, "SACDText", 8);
    writeBe16(mt + 16, 0x60);      // album title
    writeBe16(mt + 16 + 22, 0x80); // disc copyright (slot 11)
    const uint8_t sjisWithBad[] = {0x89, 0xB9, 0x8A, 0x79, 0xFD, 'S', 'A', 'C', 'D', 0x00};
    std::memcpy(mt + 0x60, sjisWithBad, sizeof(sjisWithBad));
    const char discCopy[] = "Disc Copyright 2026";
    std::memcpy(mt + 0x80, discCopy, sizeof(discCopy));

    // Area TOC at LSN 520 (6 sectors: 0=MULCHTOC, 1=SACDTTxt, 2-3=SACD_IGL, 4=SACDTRL1, 5=SACDTRL2)
    uint8_t* at = base + 520 * SacdSectorSize;
    std::memcpy(at, "MULCHTOC", 8);
    at[8]  = 1;
    at[9]  = 0x14;
    writeBe16(at + 10, 6);
    at[20] = 4;
    at[21] = 3; // DSD 3-in-16
    at[32] = 6; // 6 channels
    at[33] = 0x04; // loudspeaker_config = 4 (5.1) in lower 5 bits!
    at[69] = 176;  // 176 tracks so track index 175 is past byte 2048 in SACD_IGL
    writeBe32(at + 72, 540);
    writeBe32(at + 76, 555);
    at[88] = 'e';
    at[89] = 'n';
    at[90] = 2;
    writeBe16(at + 146, 0x100); // area.copyright
    const char areaCopy[] = "Area Copyright 2026";
    std::memcpy(at + 0x100, areaCopy, sizeof(areaCopy));

    // Sector 1: SACDTTxt (track 0 message + extraMessage)
    uint8_t* ttxt = at + 1 * SacdSectorSize;
    std::memcpy(ttxt, "SACDTTxt", 8);
    writeBe16(ttxt + 8, 0x200);
    ttxt[0x200] = 2; // 2 items: message (0x06) + extraMessage (0x07)
    size_t off  = 0x204;
    ttxt[off++] = 0x06;
    ttxt[off++] = 0x00;
    const char trkMsg[] = "Track Msg";
    std::memcpy(ttxt + off, trkMsg, sizeof(trkMsg));
    off += sizeof(trkMsg);
    ttxt[off++] = 0x07;
    ttxt[off++] = 0x00;
    const char trkExtra[] = "Track Extra";
    std::memcpy(ttxt + off, trkExtra, sizeof(trkExtra));

    // Sectors 2-3: SACD_IGL (4096 bytes)
    uint8_t* igl = at + 2 * SacdSectorSize;
    std::memcpy(igl, "SACD_IGL", 8);
    // Track 0 ISRC & genre
    std::memcpy(igl + 8, "JPZZZ2600001", 12);
    igl[3072 + 0 * 4]     = 1;
    igl[3072 + 0 * 4 + 3] = 23; // Rock Music
    // Track 175 ISRC (offset = 8 + 175 * 12 = 2108 > 2048!) & genre
    std::memcpy(igl + 8 + 175 * 12, "JPZZZ2600176", 12);
    igl[3072 + 175 * 4]     = 1;
    igl[3072 + 175 * 4 + 3] = 29; // Blues
    // Track 1 genre with invalid category=2 -> ignored (ISRC left all-NUL)
    igl[3072 + 1 * 4]     = 2;
    igl[3072 + 1 * 4 + 3] = 5;
    // Track 2 ISRC: NUL-padded short ISRC (must trim cleanly without embedded NULs)
    std::memcpy(igl + 8 + 2 * 12, "USABC26\0\0\0\0\0", 12);
    // Track 3 ISRC: whitespace-padded with NUL and trailing garbage after NUL
    std::memcpy(igl + 8 + 3 * 12, " USDEF26 \0XY", 12);
    // Track 4 ISRC: leading NUL followed by printable bytes -> treated as empty
    std::memcpy(igl + 8 + 4 * 12, "\0USGHI260001", 12);

    // Sector 4: SACDTRL1
    uint8_t* trl1 = at + 4 * SacdSectorSize;
    std::memcpy(trl1, "SACDTRL1", 8);
    for(int i = 0; i < 175; ++i) {
        writeBe32(trl1 + 8 + i * 4, 542);
        writeBe32(trl1 + 8 + 255 * 4 + i * 4, 2);
    }
    // Track 175 has intentional uint32 wraparound: startLsn = 0xFFFFFFF0, lengthLsn = 0x20
    writeBe32(trl1 + 8 + 175 * 4, 0xFFFFFFF0U);
    writeBe32(trl1 + 8 + 255 * 4 + 175 * 4, 0x20U);

    // Sector 5: SACDTRL2
    uint8_t* trl2 = at + 5 * SacdSectorSize;
    std::memcpy(trl2, "SACDTRL2", 8);

    // Sector 550: multi-frame audio sector starting 3 frames (tc=10, 11, 12) for lastTimecode() test
    uint8_t* sec550 = base + 550 * SacdSectorSize;
    sec550[0]       = static_cast<uint8_t>((3 << 5) | (3 << 2) | 0); // 3 packets, 3 frameInfos, DSD
    for(int p = 0; p < 3; ++p) {
        sec550[1 + p * 2]     = static_cast<uint8_t>((1 << 7) | (2 << 3)); // frameStart=1, audio, len=10
        sec550[1 + p * 2 + 1] = 10;
    }
    // Frame infos (3 bytes each): tc=10, tc=11, tc=12
    sec550[7]  = 0;
    sec550[8]  = 0;
    sec550[9]  = 10;
    sec550[10] = 0;
    sec550[11] = 0;
    sec550[12] = 11;
    sec550[13] = 0;
    sec550[14] = 0;
    sec550[15] = 12;

    const QString expectedMd5 = QString::fromLatin1(
        QCryptographicHash::hash(QByteArrayView{img.constData() + SacdMasterTocLsn * SacdSectorSize,
                                                SacdMasterTocSectors * SacdSectorSize},
                                 QCryptographicHash::Md5)
            .toHex()
            .toUpper());

    QBuffer buf(&img);
    check(buf.open(QIODevice::ReadOnly), "QBuffer open");

    SacdDisc disc;
    QString err;
    check(readSacdDisc(&buf, disc, &err), "readSacdDisc in-memory unit fixture");
    check(disc.md5Hex == expectedMd5 && disc.md5Hex.size() == 32, "Master TOC MD5 exact 32-char uppercase hex");
    check(disc.genres == QStringList{QStringLiteral("Jazz")},
          "album_genre category=2 rejected and disc_genre category=1 accepted");
    check(disc.discCopyright == QStringLiteral("Disc Copyright 2026"), "discCopyright parsed");
    // CJK Shift-JIS: must contain decoded Kanji "音楽" (\u97f3\u697d) and "SACD", not Latin-1 mojibake
    check(disc.albumTitle.contains(QString::fromUtf8("音楽")) && disc.albumTitle.contains(QStringLiteral("SACD")),
          "Shift-JIS with one invalid RIS-506 byte preserved as Unicode instead of Latin-1 mojibake");

    check(disc.areas.size() == 1, "area1Toc2 fallback parsed 1 area");
    if(disc.areas.size() == 1) {
        const auto& a = disc.areas[0];
        check(a.loudspeakerConfig == 4, "loudspeakerConfig lower 5 bits (0x04 -> 4)");
        check(a.copyright == QStringLiteral("Area Copyright 2026"), "area.copyright parsed");
        check(a.tracks.size() == 176, "176 tracks parsed");
        if(a.tracks.size() == 176) {
            check(a.tracks[0].message == QStringLiteral("Track Msg"), "track 0 message parsed");
            check(a.tracks[0].extraMessage == QStringLiteral("Track Extra"), "track 0 extraMessage parsed");
            check(a.tracks[0].isrc == QStringLiteral("JPZZZ2600001"), "track 0 ISRC");
            check(a.tracks[0].genre == QStringLiteral("Rock Music"), "track 0 SACD_IGL genre");
            check(a.tracks[1].isrc.isEmpty(), "track 1 all-NUL ISRC is empty");
            check(a.tracks[1].genre.isEmpty(), "track 1 category=2 genre ignored");
            check(a.tracks[2].isrc == QStringLiteral("USABC26") && a.tracks[2].isrc.size() == 7
                      && !a.tracks[2].isrc.contains(QChar::Null),
                  "track 2 NUL-padded ISRC trims cleanly without embedded NUL bytes");
            check(a.tracks[3].isrc == QStringLiteral("USDEF26") && a.tracks[3].isrc.size() == 7
                      && !a.tracks[3].isrc.contains(QChar::Null),
                  "track 3 space+NUL-padded ISRC stops at NUL and trims whitespace");
            check(a.tracks[4].isrc.isEmpty(), "track 4 leading-NUL ISRC is empty");
            check(a.tracks[175].isrc == QStringLiteral("JPZZZ2600176"), "track 175 ISRC past byte 2048");
            check(a.tracks[175].genre == QStringLiteral("Blues"), "track 175 SACD_IGL genre");
            check(a.tracks[175].rangeEndLsn >= a.tracks[175].rangeStartLsn,
                  "uint32 LSN wraparound clamped without underflow");
            check(a.tracks[0].emasterStartLsn == 540, "EMaster track 0 starts at areaStartLsn (540)");
            check(a.tracks[0].rangeStartLsn == 542, "Normal track 0 starts at track.startLsn (542)");
        }
    }

    uint32_t lastTc = 0;
    check(SacdFrameReader::lastTimecode(&buf, 550, 551, lastTc) && lastTc == 12,
          "lastTimecode returns LAST timecode (12) in multi-frame sector, not first (10)");

    // 2. Multi-language Master TOC + Area TOC selection, per-channel charsets, per-field fallback,
    //    and Area TOC sample_frequency validation.
    {
        constexpr int MultiSectors = 530;
        QByteArray mImg(MultiSectors * SacdSectorSize, '\0');
        auto* mb = reinterpret_cast<uint8_t*>(mImg.data());

        // Master TOC at LSN 510: 2 text channels (ch0 = ja Shift-JIS, ch1 = en ISO-8859-1)
        uint8_t* mm = mb + SacdMasterTocLsn * SacdSectorSize;
        std::memcpy(mm, "SACDMTOC", 8);
        mm[8] = 1;
        mm[9] = 0x14;
        writeBe32(mm + 64, 520);
        writeBe16(mm + 84, 5); // hdr + 2x SACDTTxt + SACDTRL1 + SACDTRL2
        mm[128] = 2;
        mm[136] = 'j';
        mm[137] = 'a';
        mm[138] = 3; // Shift-JIS
        mm[140] = 'e';
        mm[141] = 'n';
        mm[142] = 2; // ISO-8859-1

        // Master SACDText ch0 (sector 1, ja Shift-JIS): albumTitle + albumPublisher (albumArtist omitted)
        uint8_t* mt0 = mm + 1 * SacdSectorSize;
        std::memcpy(mt0, "SACDText", 8);
        writeBe16(mt0 + 16 + 0 * 2, 0x60); // albumTitle
        writeBe16(mt0 + 16 + 2 * 2, 0x80); // albumPublisher
        const uint8_t sjisAlbum[] = {0x89, 0xB9, 0x8A, 0x79, 0x00}; // "音楽"
        std::memcpy(mt0 + 0x60, sjisAlbum, sizeof(sjisAlbum));
        const char jpPub[] = "JP Label";
        std::memcpy(mt0 + 0x80, jpPub, sizeof(jpPub));

        // Master SACDText ch1 (sector 2, en ISO-8859-1): albumTitle + albumArtist (albumPublisher omitted)
        uint8_t* mt1 = mm + 2 * SacdSectorSize;
        std::memcpy(mt1, "SACDText", 8);
        writeBe16(mt1 + 16 + 0 * 2, 0x60); // albumTitle
        writeBe16(mt1 + 16 + 1 * 2, 0x80); // albumArtist
        const char enAlbum[] = "Music Album";
        std::memcpy(mt1 + 0x60, enAlbum, sizeof(enAlbum));
        const char enArtist[] = "English Artist";
        std::memcpy(mt1 + 0x80, enArtist, sizeof(enArtist));

        // Area TOC at LSN 520: TWOCHTOC, 2 text channels (ch0 = ja Shift-JIS, ch1 = en ISO-8859-1)
        uint8_t* ma = mb + 520 * SacdSectorSize;
        std::memcpy(ma, "TWOCHTOC", 8);
        ma[8]  = 1;
        ma[9]  = 0x14;
        writeBe16(ma + 10, 5);
        ma[20] = 4; // DSD64
        ma[21] = 3; // DSD 3-in-16
        ma[32] = 2; // stereo
        ma[33] = 0;
        ma[69] = 1; // 1 track
        writeBe32(ma + 72, 526);
        writeBe32(ma + 76, 528);
        ma[80] = 2;
        ma[88] = 'j';
        ma[89] = 'a';
        ma[90] = 3; // Shift-JIS
        ma[92] = 'e';
        ma[93] = 'n';
        ma[94] = 2; // ISO-8859-1

        // Sector 1: SACDTTxt ch0 (ja Shift-JIS): title ("曲") + composer ("JP Composer"), performer omitted
        uint8_t* t0 = ma + 1 * SacdSectorSize;
        std::memcpy(t0, "SACDTTxt", 8);
        writeBe16(t0 + 8, 0x40);
        t0[0x40]   = 2;
        size_t o0  = 0x44;
        t0[o0++]   = 0x01;
        t0[o0++]   = 0x00;
        const uint8_t sjisTrack[] = {0x8B, 0xC8, 0x00}; // "曲"
        std::memcpy(t0 + o0, sjisTrack, sizeof(sjisTrack));
        o0 += sizeof(sjisTrack);
        t0[o0++] = 0x04;
        t0[o0++] = 0x00;
        const char jpComp[] = "JP Composer";
        std::memcpy(t0 + o0, jpComp, sizeof(jpComp));

        // Sector 2: SACDTTxt ch1 (en ISO-8859-1): title ("Song One") + performer ("EN Performer"), composer omitted
        uint8_t* t1 = ma + 2 * SacdSectorSize;
        std::memcpy(t1, "SACDTTxt", 8);
        writeBe16(t1 + 8, 0x40);
        t1[0x40]   = 2;
        size_t o1  = 0x44;
        t1[o1++]   = 0x01;
        t1[o1++]   = 0x00;
        const char enTrack[] = "Song One";
        std::memcpy(t1 + o1, enTrack, sizeof(enTrack));
        o1 += sizeof(enTrack);
        t1[o1++] = 0x02;
        t1[o1++] = 0x00;
        const char enPerf[] = "EN Performer";
        std::memcpy(t1 + o1, enPerf, sizeof(enPerf));

        // Sector 3: SACDTRL1
        uint8_t* mtrl1 = ma + 3 * SacdSectorSize;
        std::memcpy(mtrl1, "SACDTRL1", 8);
        writeBe32(mtrl1 + 8, 526);
        writeBe32(mtrl1 + 8 + 255 * 4, 2);

        // Sector 4: SACDTRL2
        uint8_t* mtrl2 = ma + 4 * SacdSectorSize;
        std::memcpy(mtrl2, "SACDTRL2", 8);

        QBuffer mBuf(&mImg);
        check(mBuf.open(QIODevice::ReadOnly), "multi-lang QBuffer open");

        // Default (""): ch0 (ja) preferred, missing fields fall back to ch1 (en)
        SacdDisc dDefault;
        check(readSacdDisc(&mBuf, dDefault, &err), "multi-lang default read");
        check(dDefault.albumTitle == QString::fromUtf8("音楽"), "default master ch0 Shift-JIS albumTitle");
        check(dDefault.albumArtist == QStringLiteral("English Artist"), "default master albumArtist fallback to ch1");
        check(dDefault.albumPublisher == QStringLiteral("JP Label"), "default master ch0 albumPublisher");
        if(dDefault.areas.size() == 1 && dDefault.areas[0].tracks.size() == 1) {
            const auto& tr = dDefault.areas[0].tracks[0];
            check(tr.title == QString::fromUtf8("曲"), "default area ch0 Shift-JIS title");
            check(tr.performer == QStringLiteral("EN Performer"), "default area performer fallback to ch1");
            check(tr.composer == QStringLiteral("JP Composer"), "default area ch0 composer");
        }
        else {
            check(false, "default multi-lang area/track count");
        }

        // Preferred "EN" (case-insensitive): ch1 (en) preferred, missing fields fall back to ch0 (ja)
        SacdDisc dEn;
        check(readSacdDisc(&mBuf, dEn, &err, QStringLiteral("EN")), "multi-lang EN read");
        check(dEn.albumTitle == QStringLiteral("Music Album"), "EN master ch1 albumTitle");
        check(dEn.albumArtist == QStringLiteral("English Artist"), "EN master ch1 albumArtist");
        check(dEn.albumPublisher == QStringLiteral("JP Label"), "EN master albumPublisher fallback to ch0");
        if(dEn.areas.size() == 1 && dEn.areas[0].tracks.size() == 1) {
            const auto& tr = dEn.areas[0].tracks[0];
            check(tr.title == QStringLiteral("Song One"), "EN area ch1 title");
            check(tr.performer == QStringLiteral("EN Performer"), "EN area ch1 performer");
            check(tr.composer == QStringLiteral("JP Composer"), "EN area composer fallback to ch0");
        }
        else {
            check(false, "EN multi-lang area/track count");
        }

        // Non-matching "fr": falls back to ch0 first, then ch1
        SacdDisc dFr;
        check(readSacdDisc(&mBuf, dFr, &err, QStringLiteral("fr")), "multi-lang fr fallback read");
        check(dFr.albumTitle == QString::fromUtf8("音楽"), "fr fallback uses ch0 albumTitle");
        check(dFr.albumArtist == QStringLiteral("English Artist"), "fr fallback fills albumArtist from ch1");

        // Area TOC sample_frequency validation: 0 (synthetic) accepted; 5 (DSD128) and 14 (48 kHz DSD64) rejected
        ma[20] = 0;
        SacdDisc dZeroRate;
        check(readSacdDisc(&mBuf, dZeroRate, &err), "sample_frequency=0 accepted");

        ma[20] = 5;
        SacdDisc dDsd128;
        check(!readSacdDisc(&mBuf, dDsd128, &err), "sample_frequency=5 (DSD128) rejected");

        ma[20] = 14;
        SacdDisc d48k;
        check(!readSacdDisc(&mBuf, d48k, &err), "sample_frequency=14 (48kHz DSD64) rejected");
    }

    return errors;
}
} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);

    QString isoPath;
    QString compareMd5Path;
    QString preferredLang;
    bool metadataOnly  = false;
    bool runUnits      = false;
    int expectedPsnSz  = 0;
    QStringList expectedTitles;
    QStringList expectedPerformers;

    for(int i = 1; i < argc; ++i) {
        const QString arg = QString::fromLocal8Bit(argv[i]);
        if(arg == QLatin1String("--metadata-only")) {
            metadataOnly = true;
        }
        else if(arg == QLatin1String("--unit-tests")) {
            runUnits = true;
        }
        else if(arg == QLatin1String("--lang") && i + 1 < argc) {
            preferredLang = QString::fromLocal8Bit(argv[++i]);
        }
        else if(arg == QLatin1String("--expect-sector-size") && i + 1 < argc) {
            expectedPsnSz = QString::fromLocal8Bit(argv[++i]).toInt();
        }
        else if(arg == QLatin1String("--expect-same-md5") && i + 1 < argc) {
            compareMd5Path = QString::fromLocal8Bit(argv[++i]);
        }
        else if(arg == QLatin1String("--expect-title") && i + 1 < argc) {
            expectedTitles.push_back(QString::fromLocal8Bit(argv[++i]));
        }
        else if(arg == QLatin1String("--expect-performer") && i + 1 < argc) {
            expectedPerformers.push_back(QString::fromLocal8Bit(argv[++i]));
        }
        else if(!arg.startsWith(QLatin1String("--")) && isoPath.isEmpty()) {
            isoPath = arg;
        }
        else {
            qWarning() << "Unknown or incomplete option:" << arg;
            return 1;
        }
    }

    if(runUnits) {
        const int unitErrs = runUnitTests();
        if(isoPath.isEmpty()) {
            return unitErrs;
        }
        if(unitErrs != 0) {
            return unitErrs;
        }
    }

    if(isoPath.isEmpty()) {
        qWarning() << "Usage: test_sacd_core [--unit-tests] [<iso>] [--metadata-only] [--expect-sector-size N] "
                      "[--expect-same-md5 <other.iso>] [--expect-title <title>]... [--expect-performer <performer>]...";
        return 1;
    }

    QFile f(isoPath);
    if(!f.open(QIODevice::ReadOnly)) {
        qWarning() << "open fail:" << isoPath;
        return 1;
    }

    if(!isSacdImage(&f)) {
        qWarning() << "FAIL isSacdImage returned false for" << isoPath;
        return 1;
    }

    SacdDisc disc;
    QString err;
    if(!readSacdDisc(&f, disc, &err, preferredLang)) {
        qWarning() << "read fail:" << err;
        return 1;
    }

    int errors = 0;

    if(disc.md5Hex.size() != 32) {
        qWarning() << "FAIL invalid md5Hex:" << disc.md5Hex;
        ++errors;
    }

    if(expectedPsnSz > 0 && disc.sectorFormat.sectorSize != expectedPsnSz) {
        qWarning() << "FAIL expected sectorSize" << expectedPsnSz << "got" << disc.sectorFormat.sectorSize;
        ++errors;
    }

    if(!compareMd5Path.isEmpty()) {
        QFile f2(compareMd5Path);
        SacdDisc disc2;
        if(!f2.open(QIODevice::ReadOnly) || !readSacdDisc(&f2, disc2, &err)) {
            qWarning() << "FAIL could not read compare ISO:" << compareMd5Path << err;
            ++errors;
        }
        else if(disc.md5Hex != disc2.md5Hex) {
            qWarning() << "FAIL MD5 mismatch:" << disc.md5Hex << "vs" << disc2.md5Hex;
            ++errors;
        }
    }

    qInfo() << "album" << disc.albumTitle << disc.albumArtist << disc.year << disc.month << disc.day << disc.genres
            << disc.albumCatalog << "md5" << disc.md5Hex << "sectorSize" << disc.sectorFormat.sectorSize;

    qsizetype trackIndex = 0;
    for(const auto& a : disc.areas) {
        qInfo() << "area multich" << a.multichannel << "ch" << a.channelCount << "ls" << a.loudspeakerConfig << "fmt"
                << int(a.frameFormat) << "start" << a.areaStartLsn << "end" << a.areaEndLsn << "tracks"
                << a.tracks.size();
        for(const auto& t : a.tracks) {
            qInfo() << "  track" << t.number << t.title << t.performer << "isrc" << t.isrc << "genre" << t.genre
                    << "lsn" << t.startLsn << t.lengthLsn << "range" << t.rangeStartLsn << t.rangeEndLsn << "tc"
                    << t.startFrame << t.durationFrames << "ms" << t.durationMs();
            if(!expectedTitles.isEmpty() && trackIndex < expectedTitles.size() && t.title != expectedTitles[trackIndex]) {
                qWarning() << "  FAIL title mismatch at track index" << trackIndex << "expected"
                           << expectedTitles[trackIndex] << "got" << t.title;
                ++errors;
            }
            if(!expectedPerformers.isEmpty() && trackIndex < expectedPerformers.size()
               && t.performer != expectedPerformers[trackIndex]) {
                qWarning() << "  FAIL performer mismatch at track index" << trackIndex << "expected"
                           << expectedPerformers[trackIndex] << "got" << t.performer;
                ++errors;
            }
            ++trackIndex;
        }
    }

    if(!expectedTitles.isEmpty() && trackIndex != expectedTitles.size()) {
        qWarning() << "FAIL expected" << expectedTitles.size() << "title(s) but found" << trackIndex << "track(s)";
        ++errors;
    }
    if(!expectedPerformers.isEmpty() && trackIndex != expectedPerformers.size()) {
        qWarning() << "FAIL expected" << expectedPerformers.size() << "performer(s) but found" << trackIndex
                   << "track(s)";
        ++errors;
    }

    if(metadataOnly) {
        return errors;
    }

    for(const auto& a : disc.areas) {
        for(const auto& t : a.tracks) {
            SacdFrameReader rd(&f, a.channelCount, disc.sectorFormat);
            rd.reset(t.rangeStartLsn, t.rangeEndLsn);
            SacdFrame fr;
            int n          = 0;
            uint32_t first = 0;
            uint32_t last  = 0;

#if SACDISO_USE_FFMPEG_DSD_FMT
            AVChannelLayout chLayout{};
            av_channel_layout_default(&chLayout, a.channelCount);
            SwrContext* swr = nullptr;
            if(swr_alloc_set_opts2(&swr, &chLayout, AV_SAMPLE_FMT_FLT, SacdPcmRate, &chLayout, AV_SAMPLE_FMT_DSD,
                                   SacdPcmRate, 0, nullptr)
                   < 0
               || swr_init(swr) < 0) {
                av_channel_layout_uninit(&chLayout);
                swr_free(&swr);
                qWarning() << "swr init fail";
                ++errors;
                continue;
            }
            av_channel_layout_uninit(&chLayout);
            std::vector<float> pcm;
            std::vector<float> tmp;

            while(rd.next(fr)) {
                if(fr.timecode < (t.hasTimes ? t.startFrame : 0)) {
                    continue;
                }
                if(t.hasTimes && fr.timecode >= t.startFrame + t.durationFrames) {
                    break;
                }
                if(n == 0) {
                    first = fr.timecode;
                }
                last = fr.timecode;
                ++n;

                const auto* payload = reinterpret_cast<const uint8_t*>(fr.data.constData());
                int payloadSz       = static_cast<int>(fr.data.size());
                if(fr.dst && payloadSz > 1 && (payload[0] & 0x80) == 0) {
                    ++payload;
                    --payloadSz;
                }
                const int dsdSamples = payloadSz / a.channelCount;
                const int cap        = swr_get_out_samples(swr, dsdSamples) + 64;
                tmp.resize(static_cast<size_t>(cap) * static_cast<size_t>(a.channelCount));
                auto* outPtr = reinterpret_cast<uint8_t*>(tmp.data());
                const int outN = swr_convert(swr, &outPtr, cap, &payload, dsdSamples);
                if(outN < 0) {
                    qWarning() << "decode fail";
                    ++errors;
                    continue;
                }
                pcm.insert(pcm.end(), tmp.begin(), tmp.begin() + static_cast<std::ptrdiff_t>(outN) * a.channelCount);
            }
            swr_free(&swr);
#else
            const AVCodec* dec  = avcodec_find_decoder(AV_CODEC_ID_DSD_MSBF);
            AVCodecContext* ctx = avcodec_alloc_context3(dec);
            ctx->sample_rate    = 352800;
            av_channel_layout_default(&ctx->ch_layout, a.channelCount);
            avcodec_open2(ctx, dec, nullptr);
            AVPacket* pkt = av_packet_alloc();
            AVFrame* av   = av_frame_alloc();
            std::vector<float> pcm;

            while(rd.next(fr)) {
                if(fr.timecode < (t.hasTimes ? t.startFrame : 0)) {
                    continue;
                }
                if(t.hasTimes && fr.timecode >= t.startFrame + t.durationFrames) {
                    break;
                }
                if(n == 0) {
                    first = fr.timecode;
                }
                last = fr.timecode;
                ++n;

                const char* payload = fr.data.constData();
                int payloadSz       = static_cast<int>(fr.data.size());
                if(fr.dst && payloadSz > 1 && (static_cast<uint8_t>(payload[0]) & 0x80) == 0) {
                    ++payload;
                    --payloadSz;
                }

                av_packet_unref(pkt);
                av_new_packet(pkt, payloadSz);
                std::memcpy(pkt->data, payload, static_cast<size_t>(payloadSz));
                avcodec_send_packet(ctx, pkt);
                av_frame_unref(av);
                if(avcodec_receive_frame(ctx, av) < 0) {
                    qWarning() << "decode fail";
                    ++errors;
                    continue;
                }
                for(int i = 0; i < av->nb_samples; ++i) {
                    for(int c = 0; c < a.channelCount; ++c) {
                        pcm.push_back(reinterpret_cast<const float*>(av->extended_data[c])[i]);
                    }
                }
            }
            av_packet_free(&pkt);
            av_frame_free(&av);
            avcodec_free_context(&ctx);
#endif

            if(t.hasTimes
               && (static_cast<uint32_t>(n) != t.durationFrames || first != t.startFrame
                   || last != t.startFrame + t.durationFrames - 1)) {
                qWarning() << "FAIL frame count/timecode mismatch: got" << n << "tc" << first << "-" << last
                           << "expected" << t.durationFrames << "tc" << t.startFrame << "-"
                           << (t.startFrame + t.durationFrames - 1);
                ++errors;
            }

            const size_t skip = 4000;
            // Assert expected Goertzel tones for our synthetic fixtures
            if(!a.multichannel && t.number == 1) {
                const double g0 = goertzel(pcm, 0, a.channelCount, 1000.0, 352800, skip);
                const double g1 = goertzel(pcm, 1, a.channelCount, 2000.0, 352800, skip);
                if(g0 < 0.45 || g0 > 0.55 || g1 < 0.45 || g1 > 0.55) {
                    qWarning() << "FAIL stereo track 1 Goertzel tones out of range:" << g0 << g1;
                    ++errors;
                }
            }
            else if(a.multichannel && t.number == 1) {
                for(int c = 0; c < a.channelCount; ++c) {
                    const double g = goertzel(pcm, c, a.channelCount, 500.0 * (c + 1), 352800, skip);
                    if(g < 0.45 || g > 0.55) {
                        qWarning() << "FAIL multichannel tone ch" << c << "got" << g;
                        ++errors;
                    }
                }
            }

            // Seek test
            const uint32_t target = t.hasTimes ? t.startFrame + 20 : 20;
            const uint32_t lsn = SacdFrameReader::findLsn(&f, t.rangeStartLsn, t.rangeEndLsn, target, disc.sectorFormat);
            SacdFrameReader rd2(&f, a.channelCount, disc.sectorFormat);
            rd2.reset(lsn, t.rangeEndLsn);
            SacdFrame f2;
            const bool ok = rd2.next(f2);
            if(!ok || f2.timecode > target || target - f2.timecode > 2) {
                qWarning() << "FAIL seek target tc" << target << "-> lsn" << lsn << "first frame tc"
                           << (ok ? f2.timecode : 0u);
                ++errors;
            }

            uint32_t ftc = 0;
            uint32_t ltc = 0;
            if(!SacdFrameReader::firstTimecode(&f, t.rangeStartLsn, t.rangeEndLsn, ftc, disc.sectorFormat)
               || !SacdFrameReader::lastTimecode(&f, t.rangeStartLsn, t.rangeEndLsn, ltc, disc.sectorFormat)
               || ltc < ftc) {
                qWarning() << "FAIL first/last timecode:" << ftc << ltc;
                ++errors;
            }
        }
    }
    return errors;
}
