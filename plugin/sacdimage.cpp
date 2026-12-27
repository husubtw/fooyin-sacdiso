/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Fooyin
 * Copyright © 2026, fooyin contributors
 *
 * Fooyin is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * Fooyin is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with Fooyin.  If not, see <http://www.gnu.org/licenses/>.
 *
 * Scarletbook TOC layout, character set indices, and genre table follow the
 * layout documented by sacd-ripper (Copyright (c) 2010-2014 by respective
 * authors; GPL-2.0-or-later). 2064-byte PSN detection, Master TOC MD5
 * calculation, and Edited Master sector range semantics are adapted from
 * foo_input_sacd (Copyright (c) 2011-2026 Maxim V. Anisiutkin; LGPL-2.1-or-later).
 */

#include "sacdimage.h"

#include <QCryptographicHash>
#include <QLoggingCategory>
#include <QStringDecoder>

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>

Q_LOGGING_CATEGORY(SACD_IMG, "fy.sacdiso")

using namespace Qt::StringLiterals;

namespace Fooyin::SacdIso {
namespace {
constexpr int BlockSectors    = 32;
constexpr int MaxTextChannels = 8;

bool isAsciiLetter(char ch)
{
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
}

QString normalizeLanguageCode(const QString& lang)
{
    const QString s = lang.trimmed().toLower();
    if(s.size() == 2 && s[0] >= u'a' && s[0] <= u'z' && s[1] >= u'a' && s[1] <= u'z') {
        return s;
    }
    return {};
}

//! Builds channel priority order [0..count-1]: matching `prefLang` (within `langLimit`) first, then remaining in order.
std::vector<int> textChannelOrder(const uint8_t* langTable, int count, const QString& prefLang, int langLimit)
{
    std::vector<int> order;
    order.reserve(static_cast<size_t>(count));
    if(!prefLang.isEmpty()) {
        const char p0    = prefLang[0].toLatin1();
        const char p1    = prefLang[1].toLatin1();
        const int limit  = std::min(count, langLimit);
        for(int ch = 0; ch < limit; ++ch) {
            const uint8_t* entry = langTable + static_cast<size_t>(ch) * 4;
            const char c0        = static_cast<char>(entry[0]);
            const char c1        = static_cast<char>(entry[1]);
            if(isAsciiLetter(c0) && isAsciiLetter(c1) && (c0 | 0x20) == p0 && (c1 | 0x20) == p1) {
                order.push_back(ch);
            }
        }
    }
    for(int ch = 0; ch < count; ++ch) {
        if(std::find(order.begin(), order.end(), ch) == order.end()) {
            order.push_back(ch);
        }
    }
    return order;
}

void fillIfEmpty(QString& dst, const QString& src)
{
    if(dst.isEmpty() && !src.isEmpty()) {
        dst = src;
    }
}

constexpr const char* const GenreNames[] = {
    "Not used",      "Not defined",   "Adult Contemporary", "Alternative Rock", "Children's Music",
    "Classical",     "Contemporary Christian", "Country",   "Dance",            "Easy Listening",
    "Erotic",        "Folk",          "Gospel",             "Hip Hop",          "Jazz",
    "Latin",         "Musical",       "New Age",            "Opera",            "Operetta",
    "Pop Music",     "Rap",           "Reggae",             "Rock Music",       "Rhythm & Blues",
    "Sound Effects", "Sound Track",   "Spoken Word",        "World Music",      "Blues",
};
constexpr int GenreCount = static_cast<int>(sizeof(GenreNames) / sizeof(GenreNames[0]));

constexpr std::array<const char*, 10> AreaSectionSignatures = {
    "SACDTTxt", "SACD_IGL", "SACD_ACC", "SACDTRL1", "SACDTRL2",
    "SACD_Ind", "SACD_Man", "SACD_WLL", "SACDPLAY", "SACDRTOC",
};

bool isAreaSectionSignature(const uint8_t* sector)
{
    return std::any_of(AreaSectionSignatures.begin(), AreaSectionSignatures.end(),
                       [sector](const char* sig) { return std::memcmp(sector, sig, 8) == 0; });
}

uint16_t be16(const uint8_t* p)
{
    return static_cast<uint16_t>((p[0] << 8) | p[1]);
}

uint32_t be32(const uint8_t* p)
{
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16)
         | (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

uint32_t clampLsn(uint64_t lsn)
{
    return static_cast<uint32_t>(std::min<uint64_t>(lsn, std::numeric_limits<uint32_t>::max()));
}

uint32_t timecodeToFrames(const uint8_t* p)
{
    return static_cast<uint32_t>(p[0]) * 60 * SacdFrameRate + static_cast<uint32_t>(p[1]) * SacdFrameRate + p[2];
}

QString trimmed(const uint8_t* p, size_t len)
{
    size_t n = 0;
    while(n < len && p[n] != 0) {
        ++n;
    }
    return QString::fromLatin1(reinterpret_cast<const char*>(p), static_cast<qsizetype>(n)).trimmed();
}

QString genreFromTableEntry(const uint8_t* entry)
{
    const uint8_t category = entry[0];
    const uint8_t genre    = entry[3];
    if(category == 1 && genre >= 2 && genre < GenreCount) {
        return QString::fromLatin1(GenreNames[genre]);
    }
    return {};
}

//! Decodes a NUL-terminated string (bounded by [p, end)) using one of the Scarletbook character sets.
QString decodeText(const uint8_t* p, const uint8_t* end, int charset)
{
    if(!p || p >= end) {
        return {};
    }

    size_t len = 0;
    while(p + len < end && p[len] != 0) {
        ++len;
    }
    if(len == 0) {
        return {};
    }

    const QByteArray raw{reinterpret_cast<const char*>(p), static_cast<qsizetype>(len)};

    const char* codec{nullptr};
    switch(charset & 0x07) {
        case 3:
            codec = "Shift-JIS";
            break;
        case 4:
            codec = "EUC-KR";
            break;
        case 5:
            codec = "GB2312";
            break;
        case 6:
            codec = "Big5";
            break;
        default:
            break;
    }

    if(codec) {
        QStringDecoder decoder{codec};
        if(decoder.isValid()) {
            // Keep decoded Unicode even if a single vendor/RIS-506 character failed and became U+FFFD,
            // rather than turning the whole string into Latin-1 mojibake.
            const QString text = decoder(raw);
            return text.trimmed();
        }
    }

    return QString::fromLatin1(raw).trimmed();
}

bool readExact(QIODevice* device, qint64 offset, char* dst, qint64 wanted)
{
    if(!device || offset < 0 || wanted <= 0) {
        return false;
    }
    if(!device->seek(offset)) {
        return false;
    }

    qint64 got{0};
    while(got < wanted) {
        const qint64 n = device->read(dst + got, wanted - got);
        if(n <= 0) {
            break;
        }
        got += n;
    }
    return got == wanted;
}

struct AreaToc
{
    SacdArea area;
    bool valid{false};
};

AreaToc parseAreaToc(const QByteArray& data, const QString& prefLang)
{
    AreaToc out;

    if(data.size() < SacdSectorSize) {
        return out;
    }

    const auto* base = reinterpret_cast<const uint8_t*>(data.constData());

    const bool isTwoCh = std::memcmp(base, "TWOCHTOC", 8) == 0;
    const bool isMulCh = std::memcmp(base, "MULCHTOC", 8) == 0;
    if(!isTwoCh && !isMulCh) {
        return out;
    }

    if(base[8] > 1) {
        qCWarning(SACD_IMG) << "Unsupported area TOC version" << base[8] << base[9];
        return out;
    }

    const uint8_t sampleFreqCode = base[20];
    if(sampleFreqCode != 4 && sampleFreqCode != 0) {
        qCWarning(SACD_IMG) << "Unsupported SACD sample frequency code" << sampleFreqCode;
        return out;
    }

    SacdArea& area = out.area;

    int tocSectors      = be16(base + 10);
    const int available = static_cast<int>(data.size() / SacdSectorSize);
    if(tocSectors <= 0 || tocSectors > available) {
        tocSectors = available;
    }

    area.frameFormat        = static_cast<SacdFrameFormat>(base[21] & 0x0F);
    area.channelCount       = base[32];
    area.loudspeakerConfig  = base[33] & 0x1F;
    area.areaStartLsn       = be32(base + 72);
    area.areaEndLsn         = be32(base + 76);
    const int trackCount    = base[69];
    const int textAreaCount = std::clamp<int>(base[80], 0, MaxTextChannels);
    const int defaultCharset = base[88 + 2] & 0x07;

    if(area.channelCount < 1 || area.channelCount > 6) {
        qCWarning(SACD_IMG) << "Unsupported channel count" << area.channelCount;
        return out;
    }

    // The TOC identifier is authoritative: TWOCHTOC is the stereo area, MULCHTOC the multichannel one.
    area.multichannel = isMulCh;

    const auto copyOffset = be16(base + 146);
    if(copyOffset > 0 && copyOffset < SacdSectorSize) {
        area.copyright = decodeText(base + copyOffset, base + SacdSectorSize, defaultCharset);
    }

    area.tracks.resize(static_cast<size_t>(trackCount));
    for(int i = 0; i < trackCount; ++i) {
        area.tracks[static_cast<size_t>(i)].number = i + 1;
    }

    std::vector<std::pair<const uint8_t*, const uint8_t*>> textBlocks;
    int sector = 1;
    while(sector < tocSectors) {
        const uint8_t* p = base + static_cast<size_t>(sector) * SacdSectorSize;

        if(std::memcmp(p, "SACDTTxt", 8) == 0) {
            int nextSector = sector + 1;
            while(nextSector < tocSectors) {
                const uint8_t* next = base + static_cast<size_t>(nextSector) * SacdSectorSize;
                if(isAreaSectionSignature(next)) {
                    break;
                }
                ++nextSector;
            }

            if(static_cast<int>(textBlocks.size()) < MaxTextChannels) {
                const uint8_t* textEnd = base + static_cast<size_t>(nextSector) * SacdSectorSize;
                textBlocks.emplace_back(p, textEnd);
            }
            sector = nextSector;
        }
        else if(std::memcmp(p, "SACD_IGL", 8) == 0) {
            const size_t iglBytes = (sector + 1 < tocSectors) ? (2 * SacdSectorSize) : SacdSectorSize;
            const uint8_t* iglEnd = p + iglBytes;

            for(int i = 0; i < trackCount && i < 255; ++i) {
                const uint8_t* isrc = p + 8 + static_cast<size_t>(i) * 12;
                if(isrc + 12 <= iglEnd) {
                    const QString code = trimmed(isrc, 12);
                    if(std::any_of(code.cbegin(), code.cend(), [](QChar ch) { return ch.unicode() > 0x20; })) {
                        area.tracks[static_cast<size_t>(i)].isrc = code;
                    }
                }

                // track_genre[255] follows id(8) + isrc[255](3060) + reserved(4) = offset 3072.
                const uint8_t* genreEntry = p + 3072 + static_cast<size_t>(i) * 4;
                if(genreEntry + 4 <= iglEnd) {
                    const QString g = genreFromTableEntry(genreEntry);
                    if(!g.isEmpty()) {
                        area.tracks[static_cast<size_t>(i)].genre = g;
                    }
                }
            }
            sector += 2;
        }
        else if(std::memcmp(p, "SACD_ACC", 8) == 0) {
            sector += 32;
        }
        else if(std::memcmp(p, "SACDTRL1", 8) == 0) {
            for(int i = 0; i < trackCount && i < 255; ++i) {
                auto& track     = area.tracks[static_cast<size_t>(i)];
                track.startLsn  = be32(p + 8 + static_cast<size_t>(i) * 4);
                track.lengthLsn = be32(p + 8 + 255 * 4 + static_cast<size_t>(i) * 4);
            }
            sector += 1;
        }
        else if(std::memcmp(p, "SACDTRL2", 8) == 0) {
            for(int i = 0; i < trackCount && i < 255; ++i) {
                auto& track          = area.tracks[static_cast<size_t>(i)];
                const uint8_t* start = p + 8 + static_cast<size_t>(i) * 4;
                const uint8_t* len   = p + 8 + 255 * 4 + static_cast<size_t>(i) * 4;
                track.startFrame     = timecodeToFrames(start);
                track.durationFrames = timecodeToFrames(len);
                track.hasTimes       = track.durationFrames > 0;
            }
            sector += 1;
        }
        else {
            // Padding or an unknown sector type: skip it and keep scanning.
            sector += 1;
        }
    }

    if(!textBlocks.empty()) {
        const int parsedBlocks = static_cast<int>(textBlocks.size());
        const int langLimit    = (textAreaCount > 0) ? std::min(parsedBlocks, textAreaCount) : parsedBlocks;
        const auto order       = textChannelOrder(base + 88, parsedBlocks, prefLang, langLimit);

        for(const int ch : order) {
            const auto [p, textEnd] = textBlocks[static_cast<size_t>(ch)];
            const size_t textSize   = static_cast<size_t>(textEnd - p);
            const int charset       = (ch < MaxTextChannels) ? (base[88 + static_cast<size_t>(ch) * 4 + 2] & 0x07)
                                                             : defaultCharset;

            for(int i = 0; i < trackCount; ++i) {
                const size_t posOffset = 8 + static_cast<size_t>(i) * 2;
                if(posOffset + 2 > textSize) {
                    break;
                }
                const uint16_t pos = be16(p + posOffset);
                if(pos == 0 || static_cast<size_t>(pos) + 4 > textSize) {
                    continue;
                }

                const uint8_t* t = p + pos;
                const int amount = *t;
                t += 4;

                auto& track = area.tracks[static_cast<size_t>(i)];

                for(int j = 0; j < amount && (textEnd - t) > 2; ++j) {
                    const uint8_t type = *t;
                    t += 2; // type + unknown byte

                    if(t < textEnd && *t != 0) {
                        const QString text = decodeText(t, textEnd, charset);
                        switch(type) {
                            case 0x01:
                                fillIfEmpty(track.title, text);
                                break;
                            case 0x02:
                                fillIfEmpty(track.performer, text);
                                break;
                            case 0x03:
                                fillIfEmpty(track.songwriter, text);
                                break;
                            case 0x04:
                                fillIfEmpty(track.composer, text);
                                break;
                            case 0x05:
                                fillIfEmpty(track.arranger, text);
                                break;
                            case 0x06:
                                fillIfEmpty(track.message, text);
                                break;
                            case 0x07:
                                fillIfEmpty(track.extraMessage, text);
                                break;
                            default:
                                break; // phonetic variants are ignored
                        }
                    }

                    if(j < amount - 1) {
                        while(t < textEnd && *t != 0) {
                            ++t;
                        }
                        while(t < textEnd && *t == 0) {
                            ++t;
                        }
                    }
                }
            }
        }
    }

    // Drop tracks which never received a track list entry.
    std::erase_if(area.tracks, [](const SacdTrack& track) { return track.startLsn == 0 || track.lengthLsn == 0; });

    // Compute both normal playback ranges and Edited Master Playback (EMaster) ranges using uint64_t arithmetic
    // so malformed LSN/length values cannot wrap around uint32_t.
    for(size_t i = 0; i < area.tracks.size(); ++i) {
        auto& track = area.tracks[i];

        const uint64_t startLsn  = track.startLsn;
        const uint64_t lengthLsn = track.lengthLsn;
        const uint64_t rawLast   = startLsn + lengthLsn - 1ULL;

        // Normal range: starts at track.startLsn; includes the boundary sector if shared/back-to-back with the next track.
        track.rangeStartLsn = track.startLsn;
        uint64_t normalLast = rawLast;
        if(i + 1 < area.tracks.size()) {
            const uint64_t nextStart = area.tracks[i + 1].startLsn;
            if(nextStart >= startLsn && nextStart <= rawLast + 1ULL) {
                normalLast = std::max(normalLast, nextStart);
            }
        }
        track.rangeEndLsn = clampLsn(std::max<uint64_t>(startLsn, normalLast + 1));

        // Edited Master range (foo_input_sacd udsd_reader_sacd.cpp:383-400):
        // Track 0 starts at areaStartLsn (pregap); intermediate tracks run continuously through next track's startLsn;
        // the final track runs through areaEndLsn.
        const uint64_t emStart = (i == 0 && area.areaStartLsn > 0 && area.areaStartLsn <= track.startLsn)
                                   ? static_cast<uint64_t>(area.areaStartLsn)
                                   : startLsn;
        uint64_t emLast        = rawLast;
        if(i + 1 < area.tracks.size()) {
            const uint64_t nextStart = area.tracks[i + 1].startLsn;
            if(nextStart >= emStart) {
                emLast = std::max(emLast, nextStart);
            }
        }
        else if(area.areaEndLsn >= emStart) {
            emLast = std::max<uint64_t>(emLast, area.areaEndLsn);
        }
        track.emasterStartLsn = clampLsn(emStart);
        track.emasterEndLsn   = clampLsn(std::max<uint64_t>(emStart, emLast + 1));
    }

    out.valid = !area.tracks.empty();
    return out;
}

bool loadArea(QIODevice* device, uint32_t toc1, uint32_t toc2, uint32_t sizeSectors, SacdSectorFormat format,
              const QString& prefLang, SacdArea& area)
{
    if(sizeSectors == 0 || sizeSectors > 96) {
        sizeSectors = 96;
    }

    for(const uint32_t lsn : {toc1, toc2}) {
        if(lsn == 0) {
            continue;
        }

        QByteArray data;
        if(!readSacdSectors(device, lsn, sizeSectors, data, format)) {
            continue;
        }

        auto toc = parseAreaToc(data, prefLang);
        if(toc.valid) {
            area = std::move(toc.area);
            return true;
        }
    }

    return false;
}

struct PacketInfo
{
    bool frameStart{false};
    int type{0};
    int length{0};
};

struct SectorHeader
{
    bool dst{false};
    int packetCount{0};
    int frameInfoCount{0};
    PacketInfo packets[7];
    uint32_t timecodes[7]{};
    const uint8_t* payload{nullptr};
    bool valid{false};
};

SectorHeader parseSector(const uint8_t* sector)
{
    SectorHeader h;

    const uint8_t hdr = sector[0];
    h.dst             = (hdr & 0x01) != 0;
    h.frameInfoCount  = (hdr >> 2) & 0x07;
    h.packetCount     = (hdr >> 5) & 0x07;

    const int frameInfoSize = h.dst ? 4 : 3;
    const int headerBytes   = 1 + h.packetCount * 2 + h.frameInfoCount * frameInfoSize;
    if(headerBytes > SacdSectorSize) {
        return h;
    }

    const uint8_t* p = sector + 1;
    for(int i = 0; i < h.packetCount; ++i) {
        h.packets[i].frameStart = ((p[0] >> 7) & 1) != 0;
        h.packets[i].type       = (p[0] >> 3) & 7;
        h.packets[i].length     = ((p[0] & 7) << 8) | p[1];
        p += 2;
    }
    for(int i = 0; i < h.frameInfoCount; ++i) {
        h.timecodes[i] = timecodeToFrames(p);
        p += frameInfoSize;
    }

    h.payload = p;
    h.valid   = true;
    return h;
}

bool sectorFirstTimecode(const uint8_t* sector, uint32_t& timecode)
{
    const auto h = parseSector(sector);
    if(!h.valid || h.frameInfoCount == 0) {
        return false;
    }

    for(int i = 0; i < h.packetCount; ++i) {
        if(h.packets[i].type == 2 && h.packets[i].frameStart) {
            timecode = h.timecodes[0];
            return true;
        }
    }

    return false;
}

bool sectorLastTimecode(const uint8_t* sector, uint32_t& timecode)
{
    const auto h = parseSector(sector);
    if(!h.valid || h.frameInfoCount == 0) {
        return false;
    }

    int frameIndex = 0;
    bool found     = false;
    for(int i = 0; i < h.packetCount; ++i) {
        if(h.packets[i].type == 2 && h.packets[i].frameStart) {
            if(frameIndex < h.frameInfoCount) {
                timecode = h.timecodes[frameIndex++];
                found    = true;
            }
        }
    }

    return found;
}
} // namespace

int SacdDisc::totalTracks() const
{
    int total{0};
    for(const auto& area : areas) {
        total += static_cast<int>(area.tracks.size());
    }
    return total;
}

bool resolveSacdSubsong(const SacdDisc& disc, int subsong, int& areaIndex, int& trackIndex)
{
    if(subsong < 0) {
        return false;
    }

    int remaining = subsong;
    for(size_t a = 0; a < disc.areas.size(); ++a) {
        const int count = static_cast<int>(disc.areas[a].tracks.size());
        if(remaining < count) {
            areaIndex  = static_cast<int>(a);
            trackIndex = remaining;
            return true;
        }
        remaining -= count;
    }

    return false;
}

bool detectSacdSectorFormat(QIODevice* device, SacdSectorFormat& format)
{
    if(!device || !device->isReadable() || device->isSequential()) {
        return false;
    }

    const qint64 devSize = device->size();
    char sig[8]{};

    const qint64 lsnOffset = static_cast<qint64>(SacdMasterTocLsn) * SacdSectorSize;
    if(devSize >= lsnOffset + SacdSectorSize && readExact(device, lsnOffset, sig, 8)
       && std::memcmp(sig, "SACDMTOC", 8) == 0) {
        format = {SacdSectorSize, 0};
        return true;
    }

    const qint64 psnSectorOffset = static_cast<qint64>(SacdMasterTocLsn) * SacdPsnSectorSize;
    if(devSize >= psnSectorOffset + SacdPsnSectorSize
       && readExact(device, psnSectorOffset + SacdPsnHeaderSize, sig, 8) && std::memcmp(sig, "SACDMTOC", 8) == 0) {
        format = {SacdPsnSectorSize, SacdPsnHeaderSize};
        return true;
    }

    return false;
}

bool readSacdSectors(QIODevice* device, uint32_t lsn, uint32_t count, QByteArray& out, SacdSectorFormat format)
{
    if(!device || count == 0 || format.sectorSize < SacdSectorSize || format.headerOffset < 0
       || format.headerOffset + SacdSectorSize > format.sectorSize) {
        return false;
    }

    const uint64_t rawOffset = static_cast<uint64_t>(lsn) * static_cast<uint64_t>(format.sectorSize);
    const uint64_t rawWanted = static_cast<uint64_t>(count) * static_cast<uint64_t>(format.sectorSize);
    const qint64 devSize     = device->size();
    if(devSize <= 0 || rawOffset > static_cast<uint64_t>(devSize)
       || rawWanted > static_cast<uint64_t>(devSize) - rawOffset
       || rawWanted > static_cast<uint64_t>(std::numeric_limits<qsizetype>::max())) {
        return false;
    }

    if(format.sectorSize == SacdSectorSize && format.headerOffset == 0) {
        const auto wanted = static_cast<qsizetype>(rawWanted);
        out.resize(wanted);
        if(!readExact(device, static_cast<qint64>(rawOffset), out.data(), wanted)) {
            out.clear();
            return false;
        }
        return true;
    }

    QByteArray raw(static_cast<qsizetype>(rawWanted), Qt::Uninitialized);
    if(!readExact(device, static_cast<qint64>(rawOffset), raw.data(), raw.size())) {
        out.clear();
        return false;
    }

    out.resize(static_cast<qsizetype>(static_cast<uint64_t>(count) * SacdSectorSize));
    const char* src = raw.constData();
    char* dst       = out.data();
    for(uint32_t i = 0; i < count; ++i) {
        std::memcpy(dst + static_cast<size_t>(i) * SacdSectorSize,
                    src + static_cast<size_t>(i) * static_cast<size_t>(format.sectorSize)
                        + static_cast<size_t>(format.headerOffset),
                    SacdSectorSize);
    }

    return true;
}

bool isSacdImage(QIODevice* device)
{
    SacdSectorFormat format;
    return detectSacdSectorFormat(device, format);
}

bool readSacdDisc(QIODevice* device, SacdDisc& disc, QString* error, const QString& preferredLanguage)
{
    auto fail = [&](const QString& message) {
        if(error) {
            *error = message;
        }
        return false;
    };

    SacdSectorFormat format;
    if(!detectSacdSectorFormat(device, format)) {
        return fail(u"Not a Scarletbook (SACD) image"_s);
    }

    QByteArray master;
    if(!readSacdSectors(device, SacdMasterTocLsn, SacdMasterTocSectors, master, format)) {
        return fail(u"Unable to read the SACD master TOC"_s);
    }

    const auto* m = reinterpret_cast<const uint8_t*>(master.constData());
    if(std::memcmp(m, "SACDMTOC", 8) != 0) {
        return fail(u"Not a Scarletbook (SACD) image"_s);
    }
    if(m[8] > 1) {
        return fail(u"Unsupported SACD version"_s);
    }

    disc              = {};
    disc.sectorFormat = format;
    disc.md5Hex       = QString::fromLatin1(QCryptographicHash::hash(master, QCryptographicHash::Md5).toHex().toUpper());

    disc.albumSetSize        = be16(m + 16);
    disc.albumSequenceNumber = be16(m + 18);
    disc.albumCatalog        = trimmed(m + 24, 16);
    disc.discCatalog         = trimmed(m + 88, 16);
    disc.year                = be16(m + 120);
    disc.month               = m[122];
    disc.day                 = m[123];

    auto appendGenres = [&](const uint8_t* table) {
        for(int i = 0; i < 4; ++i) {
            const QString name = genreFromTableEntry(table + static_cast<size_t>(i) * 4);
            if(!name.isEmpty() && !disc.genres.contains(name)) {
                disc.genres.push_back(name);
            }
        }
    };
    appendGenres(m + 40);  // album_genre[4]
    appendGenres(m + 104); // disc_genre[4]

    const uint32_t area1Toc1 = be32(m + 64);
    const uint32_t area1Toc2 = be32(m + 68);
    const uint32_t area2Toc1 = be32(m + 72);
    const uint32_t area2Toc2 = be32(m + 76);
    const uint16_t area1Size = be16(m + 84);
    const uint16_t area2Size = be16(m + 86);

    const QString prefLang = normalizeLanguageCode(preferredLanguage);

    // Master text (sectors 1..8 map 1-to-1 to text channels 0..7)
    {
        const int textAreaCount = std::clamp<int>(m[128], 0, MaxTextChannels);
        const int channelCount  = std::max(textAreaCount, 1);
        const auto order        = textChannelOrder(m + 136, channelCount, prefLang, channelCount);

        for(const int ch : order) {
            const uint8_t* t = m + static_cast<size_t>(1 + ch) * SacdSectorSize;
            if(std::memcmp(t, "SACDText", 8) != 0) {
                continue;
            }
            const int charset   = m[136 + static_cast<size_t>(ch) * 4 + 2] & 0x07;
            const uint8_t* tEnd = t + SacdSectorSize;
            auto text           = [&](int index) -> QString {
                const uint16_t pos = be16(t + 16 + index * 2);
                if(pos == 0 || pos >= SacdSectorSize) {
                    return {};
                }
                return decodeText(t + pos, tEnd, charset);
            };

            fillIfEmpty(disc.albumTitle, text(0));
            fillIfEmpty(disc.albumArtist, text(1));
            fillIfEmpty(disc.albumPublisher, text(2));
            fillIfEmpty(disc.albumCopyright, text(3));
            fillIfEmpty(disc.discTitle, text(8));
            fillIfEmpty(disc.discArtist, text(9));
            fillIfEmpty(disc.discPublisher, text(10));
            fillIfEmpty(disc.discCopyright, text(11));
        }
    }

    SacdArea area;
    if((area1Toc1 > 0 || area1Toc2 > 0) && loadArea(device, area1Toc1, area1Toc2, area1Size, format, prefLang, area)) {
        disc.areas.push_back(std::move(area));
    }
    area = {};
    if((area2Toc1 > 0 || area2Toc2 > 0) && loadArea(device, area2Toc1, area2Toc2, area2Size, format, prefLang, area)) {
        disc.areas.push_back(std::move(area));
    }

    if(disc.areas.empty()) {
        return fail(u"No readable SACD audio areas"_s);
    }

    // Stereo area first, then multichannel
    std::stable_sort(disc.areas.begin(), disc.areas.end(),
                     [](const SacdArea& a, const SacdArea& b) { return !a.multichannel && b.multichannel; });

    return true;
}

SacdFrameReader::SacdFrameReader(QIODevice* device, int channelCount, SacdSectorFormat format)
    : m_device{device}
    , m_channels{channelCount}
    , m_sectorFormat{format}
{ }

void SacdFrameReader::reset(uint32_t startLsn, uint32_t endLsn)
{
    m_nextLsn      = startLsn;
    m_endLsn       = endLsn;
    m_blockSectors = 0;
    m_blockIndex   = 0;
    m_started      = false;
    m_flushed      = false;
    m_ioError      = false;
    m_cur.clear();
    m_cur.reserve(static_cast<qsizetype>(std::max(m_channels, 1)) * SacdBytesPerChannelDsd + 1);
    m_ready.clear();
}

bool SacdFrameReader::fillBlock()
{
    if(m_nextLsn >= m_endLsn) {
        return false;
    }

    const uint32_t count = std::min<uint32_t>(BlockSectors, m_endLsn - m_nextLsn);
    if(!readSacdSectors(m_device, m_nextLsn, count, m_block, m_sectorFormat)) {
        m_ioError = true;
        return false;
    }

    m_blockSectors = static_cast<int>(count);
    m_blockIndex   = 0;
    m_nextLsn += count;
    return true;
}

void SacdFrameReader::finishFrame()
{
    if(!m_started) {
        return;
    }

    bool valid{false};
    if(m_curDst) {
        if(!m_cur.isEmpty()) {
            const bool uncoded = (static_cast<uint8_t>(m_cur[0]) & 0x80) == 0;
            if(uncoded) {
                valid = m_cur.size() >= 1 + static_cast<qsizetype>(m_channels) * SacdBytesPerChannelDsd;
            }
            else {
                valid = true;
            }
        }
    }
    else {
        valid = m_cur.size() == static_cast<qsizetype>(m_channels) * SacdBytesPerChannelDsd;
    }

    if(valid) {
        SacdFrame frame;
        frame.timecode = m_curTimecode;
        frame.dst      = m_curDst;
        frame.data     = std::move(m_cur);
        m_ready.push_back(std::move(frame));
    }

    m_cur.clear();
    m_cur.reserve(static_cast<qsizetype>(std::max(m_channels, 1)) * SacdBytesPerChannelDsd + 1);
    m_started = false;
}

void SacdFrameReader::processSector(const uint8_t* sector)
{
    const auto h = parseSector(sector);
    if(!h.valid) {
        m_started = false;
        return;
    }

    const uint8_t* p   = h.payload;
    const uint8_t* end = sector + SacdSectorSize;
    int frameIndex{0};

    for(int i = 0; i < h.packetCount; ++i) {
        const auto& packet = h.packets[i];

        if(packet.length > SacdMaxPacketSize || p + packet.length > end) {
            m_started = false;
            return;
        }

        if(packet.type == 2) { // audio
            if(packet.frameStart) {
                finishFrame();

                if(frameIndex < h.frameInfoCount) {
                    m_curTimecode = h.timecodes[frameIndex++];
                    m_curDst      = h.dst;
                    m_started     = true;
                    m_cur.clear();
                }
                else {
                    m_started = false;
                }
            }

            if(m_started) {
                if(m_cur.size() + packet.length <= SacdMaxFrameSize) {
                    m_cur.append(reinterpret_cast<const char*>(p), packet.length);
                }
                else {
                    m_started = false;
                    m_cur.clear();
                }
            }
        }

        p += packet.length;
    }
}

bool SacdFrameReader::next(SacdFrame& frame)
{
    while(true) {
        if(!m_ready.empty()) {
            frame = std::move(m_ready.front());
            m_ready.pop_front();
            return true;
        }

        if(m_flushed) {
            return false;
        }

        if(m_blockIndex >= m_blockSectors) {
            if(!fillBlock()) {
                if(!m_ioError) {
                    finishFrame();
                }
                m_flushed = true;
                continue;
            }
        }

        const auto* sector
            = reinterpret_cast<const uint8_t*>(m_block.constData()) + static_cast<size_t>(m_blockIndex) * SacdSectorSize;
        ++m_blockIndex;
        processSector(sector);
    }
}

bool SacdFrameReader::firstTimecode(QIODevice* device, uint32_t startLsn, uint32_t endLsn, uint32_t& timecode,
                                    SacdSectorFormat format)
{
    if(endLsn <= startLsn) {
        return false;
    }

    QByteArray sector;
    const uint32_t limit = clampLsn(std::min<uint64_t>(endLsn, static_cast<uint64_t>(startLsn) + 256ULL));
    for(uint32_t lsn = startLsn; lsn < limit; ++lsn) {
        if(!readSacdSectors(device, lsn, 1, sector, format)) {
            return false;
        }
        if(sectorFirstTimecode(reinterpret_cast<const uint8_t*>(sector.constData()), timecode)) {
            return true;
        }
    }
    return false;
}

bool SacdFrameReader::lastTimecode(QIODevice* device, uint32_t startLsn, uint32_t endLsn, uint32_t& timecode,
                                   SacdSectorFormat format)
{
    if(endLsn <= startLsn) {
        return false;
    }

    QByteArray sector;
    const uint32_t lowest = endLsn - std::min<uint32_t>(endLsn - startLsn, 256);
    for(uint32_t lsn = endLsn; lsn > lowest;) {
        --lsn;
        if(!readSacdSectors(device, lsn, 1, sector, format)) {
            return false;
        }
        if(sectorLastTimecode(reinterpret_cast<const uint8_t*>(sector.constData()), timecode)) {
            return true;
        }
    }
    return false;
}

uint32_t SacdFrameReader::findLsn(QIODevice* device, uint32_t startLsn, uint32_t endLsn, uint32_t targetTimecode,
                                  SacdSectorFormat format, const std::stop_token& stopToken)
{
    if(endLsn <= startLsn) {
        return startLsn;
    }

    constexpr uint32_t MaxForwardScan = 64;

    QByteArray sector;
    int64_t lo    = startLsn;
    int64_t hi    = static_cast<int64_t>(endLsn) - 1;
    uint32_t best = startLsn;

    while(lo <= hi) {
        if(stopToken.stop_requested()) {
            return best;
        }
        const int64_t mid      = lo + (hi - lo) / 2;
        const auto scanLimit   = std::min<int64_t>(hi + 1, mid + MaxForwardScan);
        uint32_t tc            = 0;
        int64_t found          = -1;

        for(int64_t probe = mid; probe < scanLimit; ++probe) {
            if(stopToken.stop_requested()) {
                return best;
            }
            if(!readSacdSectors(device, static_cast<uint32_t>(probe), 1, sector, format)) {
                break;
            }
            if(sectorFirstTimecode(reinterpret_cast<const uint8_t*>(sector.constData()), tc)) {
                found = probe;
                break;
            }
        }

        if(found < 0) {
            hi = mid - 1;
            continue;
        }

        if(tc <= targetTimecode) {
            best = static_cast<uint32_t>(found);
            lo   = found + 1;
        }
        else {
            hi = mid - 1;
        }
    }

    return best;
}
} // namespace Fooyin::SacdIso
