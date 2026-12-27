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
 * The Scarletbook (SACD) structures handled here follow the layout documented
 * by the sacd-ripper project (https://github.com/sacd-ripper/sacd-ripper).
 */

#pragma once

#include <QByteArray>
#include <QIODevice>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <deque>
#include <stop_token>
#include <vector>

namespace Fooyin::SacdIso {
constexpr int SacdSectorSize         = 2048;
constexpr int SacdPsnSectorSize      = 2064;
constexpr int SacdPsnHeaderSize      = 12;
constexpr int SacdFrameRate          = 75;
constexpr int SacdBytesPerChannelDsd = 4704; // 588 samples * 64 / 8
constexpr int SacdDsdRate            = 2822400;
constexpr int SacdPcmRate            = SacdDsdRate / 8; // 352800 Hz (DSD rate / 8)
constexpr int SacdSamplesPerFrame    = SacdBytesPerChannelDsd; // PCM samples per channel per SACD frame at 352.8kHz
constexpr uint32_t SacdMasterTocLsn  = 510;
constexpr int SacdMasterTocSectors   = 10;
constexpr int SacdMaxPacketSize      = 2045;
constexpr int SacdMaxFrameSize       = 64 * 1024;

//! Sector framing geometry of an SACD ISO (2048-byte LSN or 2064-byte raw PSN with 12-byte header + 4-byte EDC).
struct SacdSectorFormat
{
    int sectorSize{SacdSectorSize};
    int headerOffset{0};
};

enum class SacdFrameFormat : uint8_t
{
    Dst      = 0,
    Dsd3In14 = 2,
    Dsd3In16 = 3,
    Unknown  = 0xFF,
};

struct SacdTrack
{
    int number{0};         // 1-based number within its area
    uint32_t startLsn{0};  // as stored in the track list (SACDTRL1)
    uint32_t lengthLsn{0}; // as stored in the track list (SACDTRL1)
    //! Normal playback sector range [rangeStartLsn, rangeEndLsn), including a shared boundary sector when back-to-back.
    uint32_t rangeStartLsn{0};
    uint32_t rangeEndLsn{0};
    //! Edited Master Playback (EMaster) sector range [emasterStartLsn, emasterEndLsn), including pregap/inter-track gaps.
    uint32_t emasterStartLsn{0};
    uint32_t emasterEndLsn{0};
    bool hasTimes{false};
    uint32_t startFrame{0};     // start time in 1/75s units
    uint32_t durationFrames{0}; // duration in 1/75s units

    QString title;
    QString performer;
    QString songwriter;
    QString composer;
    QString arranger;
    QString message;
    QString extraMessage;
    QString isrc;
    QString genre; // per-track genre from SACD_IGL (category == 1)

    [[nodiscard]] uint64_t durationMs() const
    {
        return (static_cast<uint64_t>(durationFrames) * 1000) / SacdFrameRate;
    }
};

struct SacdArea
{
    bool multichannel{false};
    int channelCount{2};
    int loudspeakerConfig{0};
    SacdFrameFormat frameFormat{SacdFrameFormat::Unknown};
    uint32_t areaStartLsn{0};
    uint32_t areaEndLsn{0};
    QString copyright;
    std::vector<SacdTrack> tracks;

    [[nodiscard]] bool isDst() const
    {
        return frameFormat == SacdFrameFormat::Dst;
    }
};

struct SacdDisc
{
    SacdSectorFormat sectorFormat;
    QString md5Hex; // 32-char uppercase hex MD5 of raw Master TOC (LSN 510..519, 20480 bytes)

    QString albumTitle;
    QString albumArtist;
    QString albumPublisher;
    QString albumCopyright;
    QString discTitle;
    QString discArtist;
    QString discPublisher;
    QString discCopyright;
    QString albumCatalog;
    QString discCatalog;
    QStringList genres;
    int year{0};
    int month{0};
    int day{0};
    int albumSetSize{0};
    int albumSequenceNumber{0};
    std::vector<SacdArea> areas;

    [[nodiscard]] int totalTracks() const;
};

/*!
 * One audio frame (1/75s) as stored on the disc, either raw interleaved DSD (MSB first)
 * or a DST compressed frame.
 */
struct SacdFrame
{
    uint32_t timecode{0}; // 1/75s units, absolute within the audio area
    bool dst{false};
    QByteArray data;
};

//! Detects whether `device` is a 2048-byte LSN or 2064-byte PSN Scarletbook image.
bool detectSacdSectorFormat(QIODevice* device, SacdSectorFormat& format);

//! Reads a block of whole 2048-byte logical sectors (stripping PSN framing when present). Returns false on short reads.
bool readSacdSectors(QIODevice* device, uint32_t lsn, uint32_t count, QByteArray& out, SacdSectorFormat format = {});

//! Quick check for the Scarletbook master TOC signature (supports 2048 LSN and 2064 PSN).
bool isSacdImage(QIODevice* device);

//! Parses the master TOC, area TOCs, track lists, ISRC/genre lists and text.
bool readSacdDisc(QIODevice* device, SacdDisc& disc, QString* error = nullptr, const QString& preferredLanguage = {});

//! Maps a flat subsong index (stereo area first) to an area/track pair.
bool resolveSacdSubsong(const SacdDisc& disc, int subsong, int& areaIndex, int& trackIndex);

/*!
 * Reassembles audio frames from the sector stream of a track.
 *
 * Usage: `reset(startLsn, endLsn)` then call `next()` until it returns false.
 */
class SacdFrameReader
{
public:
    SacdFrameReader(QIODevice* device, int channelCount, SacdSectorFormat format = {});

    void reset(uint32_t startLsn, uint32_t endLsn);
    //! Returns the next complete frame, or false when the sector range is exhausted or an I/O error occurs.
    bool next(SacdFrame& frame);
    [[nodiscard]] bool hasIoError() const
    {
        return m_ioError;
    }

    /*!
     * Finds the LSN of the last sector, inside [startLsn, endLsn), which begins a frame whose
     * timecode is <= targetTimecode. Falls back to startLsn.
     */
    static uint32_t findLsn(QIODevice* device, uint32_t startLsn, uint32_t endLsn, uint32_t targetTimecode,
                            SacdSectorFormat format = {}, const std::stop_token& stopToken = {});
    /*! Timecode (1/75s units) of the first frame starting at or after startLsn. */
    static bool firstTimecode(QIODevice* device, uint32_t startLsn, uint32_t endLsn, uint32_t& timecode,
                              SacdSectorFormat format = {});
    /*! Timecode (1/75s units) of the last frame starting before endLsn. */
    static bool lastTimecode(QIODevice* device, uint32_t startLsn, uint32_t endLsn, uint32_t& timecode,
                             SacdSectorFormat format = {});

private:
    bool fillBlock();
    void processSector(const uint8_t* sector);
    void finishFrame();

    QIODevice* m_device;
    int m_channels;
    SacdSectorFormat m_sectorFormat;

    uint32_t m_nextLsn{0};
    uint32_t m_endLsn{0};

    QByteArray m_block;
    int m_blockSectors{0};
    int m_blockIndex{0};

    bool m_started{false};
    bool m_curDst{false};
    uint32_t m_curTimecode{0};
    QByteArray m_cur;

    std::deque<SacdFrame> m_ready;
    bool m_flushed{false};
    bool m_ioError{false};
};
} // namespace Fooyin::SacdIso
