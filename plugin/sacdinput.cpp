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
 * Scarletbook loudspeaker_config (0..6) channel mapping and playback option
 * semantics (gain/ReplayGain interaction, LFE adjustment, overload logging,
 * Edited Master playback) follow the Scarletbook specification and
 * foo_input_sacd (foo_input_udsd.cpp, Copyright (c) 2011-2026 Maxim V.
 * Anisiutkin; LGPL-2.1-or-later).
 */

#include "sacdinput.h"
#include "sacdmetabase.h"

#include <QLoggingCategory>

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
#include <libavutil/mem.h>
#include <libavutil/opt.h>
#include <libavutil/samplefmt.h>
#include <libavutil/version.h>
#include <libswresample/swresample.h>
}

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>

#if defined(SACDISO_HAVE_FFMPEG_DSD_FMT)
#define SACDISO_USE_FFMPEG_DSD_FMT SACDISO_HAVE_FFMPEG_DSD_FMT
#elif defined(LIBAVUTIL_VERSION_INT) && LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(61, 7, 100)
#define SACDISO_USE_FFMPEG_DSD_FMT 1
#else
#define SACDISO_USE_FFMPEG_DSD_FMT 0
#endif

Q_LOGGING_CATEGORY(SACD_DEC, "fy.sacdiso.decoder")

using namespace Qt::StringLiterals;

namespace Fooyin::SacdIso {
namespace {
constexpr int MaxOverloadLogEvents = 16;
constexpr uint8_t DsdSilenceByte   = 0x69;
constexpr double BaseSwrCutoff     = 0.97;

template <typename T>
void processPcmBlock(uint8_t* data, size_t frames, size_t channels, int lfeChannel, double lfeGain, double gain,
                     bool detectOverload, double& peakOut, int& peakChOut, size_t& peakFrameOut)
{
    constexpr size_t SampleBytes = sizeof(T);
    const size_t frameBytes      = channels * SampleBytes;
    const size_t totalBytes      = frames * frameBytes;

    if(lfeChannel >= 0 && lfeGain != 1.0) {
        const auto lfeOff = static_cast<size_t>(lfeChannel) * SampleBytes;
        const auto lfeMul = static_cast<T>(lfeGain);
        for(size_t f = 0; f < frames; ++f) {
            uint8_t* p = data + f * frameBytes + lfeOff;
            T v{};
            std::memcpy(&v, p, SampleBytes);
            v *= lfeMul;
            std::memcpy(p, &v, SampleBytes);
        }
    }

    if(gain != 1.0) {
        const auto gainMul = static_cast<T>(gain);
        for(size_t off = 0; off < totalBytes; off += SampleBytes) {
            uint8_t* p = data + off;
            T v{};
            std::memcpy(&v, p, SampleBytes);
            v *= gainMul;
            std::memcpy(p, &v, SampleBytes);
        }
    }

    if(detectOverload) {
        for(size_t f = 0; f < frames; ++f) {
            for(size_t c = 0; c < channels; ++c) {
                T v{};
                std::memcpy(&v, data + f * frameBytes + c * SampleBytes, SampleBytes);
                const double a = std::abs(static_cast<double>(v));
                if(a > peakOut) {
                    peakOut      = a;
                    peakChOut    = static_cast<int>(c);
                    peakFrameOut = f;
                }
            }
        }
    }
}

void applyChannelLayout(AudioFormat& format, int channels, int loudspeakerConfig)
{
    using Pos = AudioFormat::ChannelPosition;

    AudioFormat::ChannelLayout layout;

    // Scarletbook loudspeaker_config (lower 5 bits of Area TOC byte 33) -> Fooyin channel positions.
    // Only applied when its defined channel count matches `channels`.
    switch(loudspeakerConfig) {
        case 0:
            if(channels == 2) {
                layout = {Pos::FrontLeft, Pos::FrontRight};
            }
            break;
        case 1:
            if(channels == 4) {
                layout = {Pos::FrontLeft, Pos::FrontRight, Pos::BackLeft, Pos::BackRight};
            }
            break;
        case 2:
            if(channels == 4) {
                layout = {Pos::FrontLeft, Pos::FrontRight, Pos::FrontCenter, Pos::LFE};
            }
            break;
        case 3:
            if(channels == 5) {
                layout = {Pos::FrontLeft, Pos::FrontRight, Pos::FrontCenter, Pos::BackLeft, Pos::BackRight};
            }
            break;
        case 4:
            if(channels == 6) {
                layout = {Pos::FrontLeft, Pos::FrontRight, Pos::FrontCenter, Pos::LFE, Pos::BackLeft, Pos::BackRight};
            }
            break;
        case 5:
            if(channels == 1) {
                layout = {Pos::FrontCenter};
            }
            break;
        case 6:
            if(channels == 3) {
                layout = {Pos::FrontLeft, Pos::FrontRight, Pos::FrontCenter};
            }
            break;
        default:
            break;
    }

    if(layout.empty()) {
        switch(channels) {
            case 1:
                layout = {Pos::FrontCenter};
                break;
            case 2:
                layout = {Pos::FrontLeft, Pos::FrontRight};
                break;
            case 3:
                layout = {Pos::FrontLeft, Pos::FrontRight, Pos::FrontCenter};
                break;
            case 4:
                layout = {Pos::FrontLeft, Pos::FrontRight, Pos::BackLeft, Pos::BackRight};
                break;
            case 5:
                layout = {Pos::FrontLeft, Pos::FrontRight, Pos::FrontCenter, Pos::BackLeft, Pos::BackRight};
                break;
            case 6:
                layout = {Pos::FrontLeft, Pos::FrontRight, Pos::FrontCenter, Pos::LFE, Pos::BackLeft, Pos::BackRight};
                break;
            default:
                break;
        }
    }

    if(!layout.empty()) {
        format.setChannelLayoutAndCount(layout);
    }
}

int findLfeChannel(const AudioFormat& format)
{
    const auto layout = format.channelLayout();
    for(size_t i = 0; i < layout.size(); ++i) {
        if(layout[i] == AudioFormat::ChannelPosition::LFE) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

QString areaName(const SacdArea& area)
{
    return area.multichannel ? u"Multichannel"_s : u"Stereo"_s;
}

SacdMetabase makeMetabase(const SacdDisc& disc, const AudioSource& source, const Track& track)
{
    SacdMetabaseOptions opts;
    opts.storeTagsWithIso = sacdStoreTagsWithIso();
    opts.linkedTags       = sacdLinkedTags();
    const QString isoPath = !source.filepath.isEmpty() ? source.filepath : track.filepath();
    return {disc, isoPath, std::move(opts)};
}

uint32_t clampAddLsn(uint32_t base, uint32_t delta)
{
    const uint64_t sum = static_cast<uint64_t>(base) + static_cast<uint64_t>(delta);
    return static_cast<uint32_t>(std::min<uint64_t>(sum, std::numeric_limits<uint32_t>::max()));
}

bool resolveTrackStartTimecode(QIODevice* device, const SacdDisc& disc, const SacdTrack& info, int trackIndex,
                               uint32_t startLsn, uint32_t endLsn, bool editedMaster, uint32_t& startTc)
{
    if(editedMaster && trackIndex > 0 && info.hasTimes) {
        startTc = info.startFrame;
        return true;
    }
    return SacdFrameReader::firstTimecode(device, startLsn, endLsn, startTc, disc.sectorFormat);
}

bool resolveTrackEndTimecode(QIODevice* device, const SacdDisc& disc, const SacdArea& area, int trackIndex,
                             uint32_t startLsn, uint32_t endLsn, uint32_t startTc, bool includeLastFrame,
                             uint32_t& endTc)
{
    if(static_cast<size_t>(trackIndex) + 1 < area.tracks.size()) {
        const auto& next = area.tracks[static_cast<size_t>(trackIndex) + 1];
        if(next.hasTimes && next.startFrame > startTc) {
            endTc = next.startFrame;
            return true;
        }
        return SacdFrameReader::firstTimecode(device, next.startLsn, clampAddLsn(next.startLsn, 16), endTc,
                                              disc.sectorFormat);
    }

    if(includeLastFrame) {
        if(SacdFrameReader::lastTimecode(device, startLsn, endLsn, endTc, disc.sectorFormat)) {
            if(endTc < std::numeric_limits<uint32_t>::max()) {
                ++endTc;
            }
            return true;
        }
    }
    return false;
}
} // namespace

bool sacdAreaSelected(const SacdDisc& disc, int areaIndex, AreaSelection selection)
{
    if(areaIndex < 0 || static_cast<size_t>(areaIndex) >= disc.areas.size()) {
        return false;
    }

    if(selection == AreaSelection::Both) {
        return true;
    }

    const bool wantMultichannel = (selection == AreaSelection::MultichannelOnly);
    const bool hasWanted        = std::any_of(disc.areas.begin(), disc.areas.end(), [wantMultichannel](const SacdArea& a) {
        return !a.tracks.empty() && a.multichannel == wantMultichannel;
    });

    // If the disc only contains the other area, fall back to it rather than hiding the disc completely.
    if(!hasWanted) {
        return true;
    }

    return disc.areas[static_cast<size_t>(areaIndex)].multichannel == wantMultichannel;
}

QStringList SacdReader::extensions() const
{
    return {u"iso"_s};
}

bool SacdReader::canReadCover() const
{
    return true;
}

bool SacdReader::canWriteCover() const
{
    return sacdEditableTags();
}

bool SacdReader::canWriteMetaData() const
{
    return sacdEditableTags();
}

bool SacdReader::init(const AudioSource& source)
{
    m_metabaseCache.clear();
    if(!source.device) {
        return false;
    }

    QString error;
    if(!readSacdDisc(source.device, m_disc, &error, resolvedSacdTextLanguage())) {
        qCDebug(SACD_DEC) << "Failed to read SACD image:" << error;
        return false;
    }

    m_areaSelection = areaSelection();
    return m_disc.totalTracks() > 0;
}

int SacdReader::subsongCount() const
{
    return m_disc.totalTracks();
}

bool SacdReader::readTrack(const AudioSource& source, Track& track)
{
    int areaIndex{0};
    int trackIndex{0};
    if(!resolveSacdSubsong(m_disc, track.subsong(), areaIndex, trackIndex)) {
        return false;
    }

    if(!sacdAreaSelected(m_disc, areaIndex, m_areaSelection)) {
        return false;
    }

    const auto& area = m_disc.areas[static_cast<size_t>(areaIndex)];
    const auto& info = area.tracks[static_cast<size_t>(trackIndex)];

    const QString album = !m_disc.albumTitle.isEmpty() ? m_disc.albumTitle : m_disc.discTitle;
    QString albumArtist = !m_disc.albumArtist.isEmpty() ? m_disc.albumArtist : m_disc.discArtist;

    track.setTitle(!info.title.isEmpty() ? info.title : u"Track %1"_s.arg(info.number));
    if(!info.performer.isEmpty()) {
        track.setArtists({info.performer});
    }
    else if(!albumArtist.isEmpty()) {
        track.setArtists({albumArtist});
    }
    if(!albumArtist.isEmpty()) {
        track.setAlbumArtists({albumArtist});
    }
    if(!album.isEmpty()) {
        track.setAlbum(album);
    }

    track.setTrackNumber(QString::number(info.number));
    track.setTrackTotal(QString::number(area.tracks.size()));
    if(m_disc.albumSetSize > 1) {
        track.setDiscNumber(QString::number(std::max(m_disc.albumSequenceNumber, 1)));
        track.setDiscTotal(QString::number(m_disc.albumSetSize));
    }

    QStringList genres = m_disc.genres;
    if(!info.genre.isEmpty() && !genres.contains(info.genre)) {
        genres.prepend(info.genre);
    }
    if(!genres.isEmpty()) {
        track.setGenres(genres);
    }
    if(!info.composer.isEmpty()) {
        track.setComposers({info.composer});
    }
    if(!info.message.isEmpty() && !info.extraMessage.isEmpty() && info.extraMessage != info.message) {
        track.setComment(info.message + u'\n' + info.extraMessage);
    }
    else if(!info.message.isEmpty()) {
        track.setComment(info.message);
    }
    else if(!info.extraMessage.isEmpty()) {
        track.setComment(info.extraMessage);
    }
    if(m_disc.year > 0) {
        track.setYear(m_disc.year);
        const bool validMonthDay = (m_disc.month >= 1 && m_disc.month <= 12 && m_disc.day >= 1 && m_disc.day <= 31);
        track.setDate(validMonthDay ? u"%1-%2-%3"_s.arg(m_disc.year, 4, 10, QLatin1Char{'0'})
                                          .arg(m_disc.month, 2, 10, QLatin1Char{'0'})
                                          .arg(m_disc.day, 2, 10, QLatin1Char{'0'})
                                    : QString::number(m_disc.year));
    }

    track.addExtraTag(u"SACD_AREA"_s, areaName(area));
    if(!info.songwriter.isEmpty()) {
        track.addExtraTag(u"LYRICIST"_s, info.songwriter);
    }
    if(!info.arranger.isEmpty()) {
        track.addExtraTag(u"ARRANGER"_s, info.arranger);
    }
    if(!info.isrc.isEmpty()) {
        track.addExtraTag(u"ISRC"_s, info.isrc);
    }
    if(!m_disc.albumPublisher.isEmpty()) {
        track.addExtraTag(u"LABEL"_s, m_disc.albumPublisher);
    }
    else if(!m_disc.discPublisher.isEmpty()) {
        track.addExtraTag(u"LABEL"_s, m_disc.discPublisher);
    }
    if(!m_disc.albumCatalog.isEmpty()) {
        track.addExtraTag(u"CATALOGNUMBER"_s, m_disc.albumCatalog);
    }
    else if(!m_disc.discCatalog.isEmpty()) {
        track.addExtraTag(u"CATALOGNUMBER"_s, m_disc.discCatalog);
    }
    if(!m_disc.albumCopyright.isEmpty()) {
        track.addExtraTag(u"COPYRIGHT"_s, m_disc.albumCopyright);
    }
    else if(!m_disc.discCopyright.isEmpty()) {
        track.addExtraTag(u"COPYRIGHT"_s, m_disc.discCopyright);
    }
    else if(!area.copyright.isEmpty()) {
        track.addExtraTag(u"COPYRIGHT"_s, area.copyright);
    }

    // Duration
    const bool editedMaster = sacdEditedMaster();
    const uint32_t startLsn = editedMaster ? info.emasterStartLsn : info.rangeStartLsn;
    const uint32_t rawEnd   = editedMaster ? info.emasterEndLsn : info.rangeEndLsn;
    uint32_t endLsn         = rawEnd;
    if(source.device) {
        const auto deviceSectors = static_cast<uint64_t>(source.device->size() / m_disc.sectorFormat.sectorSize);
        endLsn                   = static_cast<uint32_t>(std::min<uint64_t>(deviceSectors, rawEnd));
    }

    uint64_t durationMs{info.durationMs()};
    if((!info.hasTimes || editedMaster) && source.device) {
        uint32_t firstTc{0};
        uint32_t endTc{0};
        if(resolveTrackStartTimecode(source.device, m_disc, info, trackIndex, startLsn, endLsn, editedMaster, firstTc)
           && resolveTrackEndTimecode(source.device, m_disc, area, trackIndex, startLsn, endLsn, firstTc, true, endTc)
           && endTc > firstTc) {
            durationMs = (static_cast<uint64_t>(endTc - firstTc) * 1000) / SacdFrameRate;
        }
    }
    track.setDuration(durationMs);

    track.setSampleRate(SacdDsdRate);
    track.setBitDepth(1);
    track.setChannels(area.channelCount);
    track.setCodec(area.isDst() ? u"DST"_s : u"DSD"_s);
    track.setEncoding(u"Lossless"_s);
    track.setTool(u"Super Audio CD"_s);

    if(durationMs > 0 && endLsn >= startLsn) {
        const uint64_t sectors = static_cast<uint64_t>(endLsn) - static_cast<uint64_t>(startLsn);
        const uint64_t bytes   = sectors * static_cast<uint64_t>(SacdSectorSize);
        const uint64_t kbps    = (bytes * 8ULL) / durationMs;
        track.setBitrate(static_cast<int>(std::min<uint64_t>(kbps, std::numeric_limits<int>::max())));
    }

    if(sacdEditableTags()) {
        makeMetabase(m_disc, source, track).readTrack(track, &m_metabaseCache);
    }

    return true;
}

QByteArray SacdReader::readCover(const AudioSource& source, const Track& track, Track::Cover cover)
{
    if(!sacdEditableTags() || m_disc.md5Hex.isEmpty()) {
        return {};
    }

    return makeMetabase(m_disc, source, track).readCover(cover, &m_metabaseCache);
}

bool SacdReader::writeTrack(const AudioSource& source, const Track& track, WriteOptions options)
{
    if(!sacdEditableTags() || m_disc.md5Hex.isEmpty()) {
        return false;
    }

    int areaIndex{0};
    int trackIndex{0};
    if(!resolveSacdSubsong(m_disc, track.subsong(), areaIndex, trackIndex)) {
        return false;
    }

    const bool ok = makeMetabase(m_disc, source, track).writeTrack(track, options);
    m_metabaseCache.clear();
    return ok;
}

bool SacdReader::writeCover(const AudioSource& source, const Track& track, const TrackCovers& covers,
                            WriteOptions /*options*/)
{
    if(!sacdEditableTags() || m_disc.md5Hex.isEmpty()) {
        return false;
    }

    const bool ok = makeMetabase(m_disc, source, track).writeCovers(covers);
    m_metabaseCache.clear();
    return ok;
}

SacdDecoder::SacdDecoder() = default;

QStringList SacdDecoder::extensions() const
{
    return {u"iso"_s};
}

bool SacdDecoder::isSeekable() const
{
    return true;
}

SacdDecoder::~SacdDecoder()
{
    cleanup();
}

bool SacdDecoder::openCodec(bool dst)
{
    AVCodecContext*& slot = m_codecs[dst ? 1 : 0];
    if(slot) {
        return true;
    }

    const AVCodec* decoder = avcodec_find_decoder(dst ? AV_CODEC_ID_DST : AV_CODEC_ID_DSD_MSBF);
    if(!decoder) {
        qCWarning(SACD_DEC) << "FFmpeg is missing the" << (dst ? "DST" : "DSD") << "decoder";
        return false;
    }

    AVCodecContext* ctx = avcodec_alloc_context3(decoder);
    if(!ctx) {
        return false;
    }

    // libavcodec expects DSD rate / 8 (352800 Hz for DSD64).
    ctx->sample_rate = SacdPcmRate;
    av_channel_layout_default(&ctx->ch_layout, m_channels);

#if SACDISO_USE_FFMPEG_DSD_FMT
    if(m_useRawDsdSwr) {
        ctx->request_sample_fmt = AV_SAMPLE_FMT_DSD;
    }
#endif

    if(avcodec_open2(ctx, decoder, nullptr) < 0) {
        avcodec_free_context(&ctx);
        return false;
    }

#if SACDISO_USE_FFMPEG_DSD_FMT
    if(m_useRawDsdSwr && ctx->sample_fmt != AV_SAMPLE_FMT_DSD) {
        m_useRawDsdSwr = false;
        if(m_swr && !createResampler()) {
            m_error = u"Failed to reconfigure SACD resampler after codec fallback"_s;
            qCWarning(SACD_DEC).noquote() << m_error;
            avcodec_free_context(&ctx);
            return false;
        }
    }
#endif

    slot = ctx;
    return true;
}

void SacdDecoder::closeCodecs()
{
    for(auto*& ctx : m_codecs) {
        if(ctx) {
            avcodec_free_context(&ctx);
        }
    }
}

bool SacdDecoder::createResampler()
{
    destroyResampler();

    double cutoff = BaseSwrCutoff;
    if(m_lpfHz > 0) {
        const double nyquist = static_cast<double>(std::min(SacdPcmRate, m_outRate)) / 2.0;
        cutoff               = std::min(BaseSwrCutoff, static_cast<double>(m_lpfHz) / nyquist);
    }

    if(!m_useRawDsdSwr && m_outRate == SacdPcmRate && cutoff >= BaseSwrCutoff && !m_outputFloat64) {
        return true;
    }

    AVChannelLayout layout{};
    av_channel_layout_default(&layout, m_channels);

#if SACDISO_USE_FFMPEG_DSD_FMT
    const AVSampleFormat inFmt = m_useRawDsdSwr ? AV_SAMPLE_FMT_DSD : AV_SAMPLE_FMT_FLT;
#else
    const AVSampleFormat inFmt = AV_SAMPLE_FMT_FLT;
#endif
    const AVSampleFormat outFmt = m_outputFloat64 ? AV_SAMPLE_FMT_DBL : AV_SAMPLE_FMT_FLT;

    SwrContext* swr{nullptr};
    const int ret = swr_alloc_set_opts2(&swr, &layout, outFmt, m_outRate, &layout, inFmt, SacdPcmRate, 0, nullptr);
    av_channel_layout_uninit(&layout);

    if(ret < 0 || !swr) {
        return false;
    }

    av_opt_set_int(swr, "filter_size", 64, 0);
    av_opt_set_int(swr, "phase_shift", 10, 0);
    av_opt_set_double(swr, "cutoff", cutoff, 0);

    // Force the windowed-sinc filter to run at 1:1 352.8 kHz when ultrasonic LPF is enabled.
    if(m_outRate == SacdPcmRate && cutoff < BaseSwrCutoff) {
        if(av_opt_set(swr, "swr_flags", "res", 0) < 0) {
            swr_free(&swr);
            return false;
        }
    }

    if(swr_init(swr) < 0) {
        swr_free(&swr);
        return false;
    }

    m_swr              = swr;
    m_flushedResampler = false;
    return true;
}

void SacdDecoder::destroyResampler()
{
    if(m_swr) {
        swr_free(&m_swr);
    }
    m_flushedResampler = false;
}

std::optional<AudioFormat> SacdDecoder::init(const AudioSource& source, const Track& track,
                                             DecoderOptions options)
{
    stop();

    m_device = source.device;
    if(!m_device) {
        return {};
    }

    QString error;
    if(!readSacdDisc(m_device, m_disc, &error)) {
        qCWarning(SACD_DEC) << "Failed to read SACD image:" << error;
        return {};
    }

    if(!resolveSacdSubsong(m_disc, track.subsong(), m_areaIndex, m_trackIndex)) {
        qCWarning(SACD_DEC) << "Invalid SACD track index" << track.subsong();
        return {};
    }

    const auto& area        = m_disc.areas[static_cast<size_t>(m_areaIndex)];
    const auto& info        = area.tracks[static_cast<size_t>(m_trackIndex)];
    const bool editedMaster = sacdEditedMaster();

    m_channels      = area.channelCount;
    m_outRate       = sacdPcmRate();
    m_lpfHz         = sacdUltrasonicLpfHz();
    m_outputFloat64 = sacdOutputFloat64();

    // Bypass manual playback gain during NoSeeking offline analysis (e.g. ReplayGain/DR/waveform scans).
    const bool bypassGain = options.testFlag(AudioDecoder::NoSeeking);
    const bool hasRg      = track.hasTrackGain() || track.hasAlbumGain();
    const double gainDb   = (bypassGain || (hasRg && !sacdGainWithRg())) ? 0.0 : sacdGainDb();
    m_gain                = std::pow(10.0, gainDb / 20.0);

    m_format = AudioFormat{m_outputFloat64 ? SampleFormat::F64 : SampleFormat::F32, m_outRate, m_channels};
    applyChannelLayout(m_format, m_channels, area.loudspeakerConfig);
    if(!m_format.isValid()) {
        return {};
    }

    m_lfeChannel   = findLfeChannel(m_format);
    m_lfeGain      = (m_lfeChannel >= 0) ? std::pow(10.0, sacdLfeDb() / 20.0) : 1.0;
    m_logOverloads = sacdLogOverloads();
    m_overloadLogs = 0;

    const auto deviceSectors = static_cast<uint64_t>(m_device->size() / m_disc.sectorFormat.sectorSize);
    const uint32_t rawStart  = editedMaster ? info.emasterStartLsn : info.rangeStartLsn;
    const uint32_t rawEnd    = editedMaster ? info.emasterEndLsn : info.rangeEndLsn;
    m_trackStartLsn          = rawStart;
    m_trackEndLsn            = static_cast<uint32_t>(std::min<uint64_t>(deviceSectors, rawEnd));
    if(m_trackEndLsn <= m_trackStartLsn) {
        return {};
    }

    if(!editedMaster && info.hasTimes) {
        m_startTimecode      = info.startFrame;
        const uint64_t end64 = static_cast<uint64_t>(info.startFrame) + static_cast<uint64_t>(info.durationFrames);
        m_endTimecode        = static_cast<uint32_t>(std::min<uint64_t>(end64, std::numeric_limits<uint32_t>::max()));
    }
    else {
        uint32_t tc{0};
        if(!resolveTrackStartTimecode(m_device, m_disc, info, m_trackIndex, m_trackStartLsn, m_trackEndLsn,
                                      editedMaster, tc)) {
            return {};
        }
        m_startTimecode = tc;
        m_endTimecode   = std::numeric_limits<uint32_t>::max();

        uint32_t nextTc{0};
        if(resolveTrackEndTimecode(m_device, m_disc, area, m_trackIndex, m_trackStartLsn, m_trackEndLsn, tc, false,
                                   nextTc)
           && nextTc > tc) {
            m_endTimecode = nextTc;
        }
    }

#if SACDISO_USE_FFMPEG_DSD_FMT
    m_useRawDsdSwr = true;
#else
    m_useRawDsdSwr = false;
#endif

    m_packet = av_packet_alloc();
    m_frame  = av_frame_alloc();
    if(!m_packet || !m_frame) {
        stop();
        return {};
    }

    // For FFmpeg 9.1+ raw DSD mode, uncompressed DSD goes straight into libswresample without an AVCodecContext;
    // DST still uses AV_CODEC_ID_DST (requesting AV_SAMPLE_FMT_DSD).
    if((area.isDst() || !m_useRawDsdSwr) && !openCodec(area.isDst())) {
        stop();
        return {};
    }

    if(!createResampler()) {
        stop();
        return {};
    }

    if(m_useRawDsdSwr) {
        m_dsdSilence.assign(static_cast<size_t>(m_channels) * SacdBytesPerChannelDsd, DsdSilenceByte);
    }

    m_reader = std::make_unique<SacdFrameReader>(m_device, m_channels, m_disc.sectorFormat);

    m_baseMs          = 0;
    m_deliveredFrames = 0;
    m_bytesRead       = 0;
    m_framesRead      = 0;
    m_decodeErrors    = 0;
    m_warnings.clear();
    m_error.clear();
    m_eof = false;
    m_pending.clear();
    m_pendingPos = 0;

    m_targetTimecode = m_startTimecode;
    m_skipOutFrames  = 0;
    m_reader->reset(m_trackStartLsn, m_trackEndLsn);

    return m_format;
}

void SacdDecoder::cleanup()
{
    m_reader.reset();
    destroyResampler();
    closeCodecs();

    if(m_packet) {
        av_packet_free(&m_packet);
    }
    if(m_frame) {
        av_frame_free(&m_frame);
    }

    m_dsdSilence.clear();
    m_native.clear();
    m_converted.clear();
    m_pending.clear();
    m_pendingPos = 0;
    m_warnings.clear();
    m_error.clear();
    m_device = nullptr;
    m_eof    = true;
}

void SacdDecoder::stop()
{
    cleanup();
}

void SacdDecoder::restartAt(uint32_t targetTimecode, double frameFraction, uint64_t posMs)
{
    m_warnings.clear();
    m_error.clear();
    // m_overloadLogs and m_decodeErrors remain per-track rate limits across seeks.

    const uint32_t lsn = SacdFrameReader::findLsn(m_device, m_trackStartLsn, m_trackEndLsn, targetTimecode,
                                                  m_disc.sectorFormat, abortToken());
    if(abortToken().stop_requested()) {
        m_pending.clear();
        m_pendingPos = 0;
        m_eof        = true;
        return;
    }

    m_reader->reset(lsn, m_trackEndLsn);
    m_pending.clear();
    m_pendingPos = 0;
    m_eof        = false;

    for(auto* ctx : m_codecs) {
        if(ctx) {
            avcodec_flush_buffers(ctx);
        }
    }
    if(!createResampler()) {
        m_error = u"Failed to recreate SACD resampler during seek"_s;
        qCWarning(SACD_DEC).noquote() << m_error;
        m_eof = true;
        return;
    }

    m_targetTimecode = targetTimecode;

    const double nativeSkip = std::clamp(frameFraction, 0.0, 1.0) * SacdSamplesPerFrame;
    m_skipOutFrames
        = static_cast<uint64_t>(std::llround(nativeSkip * static_cast<double>(m_outRate) / SacdPcmRate));

    m_baseMs          = posMs;
    m_deliveredFrames = 0;
}

void SacdDecoder::seek(uint64_t posMs)
{
    if(!m_reader) {
        return;
    }

    const uint64_t sec      = posMs / 1000ULL;
    const uint64_t remMs    = posMs % 1000ULL;
    const uint64_t maxWhole = std::numeric_limits<uint32_t>::max();
    uint64_t wholeFrames64  = maxWhole;
    if(sec <= maxWhole / SacdFrameRate) {
        wholeFrames64 = sec * SacdFrameRate + (remMs * SacdFrameRate) / 1000ULL;
    }

    const uint64_t target64 = static_cast<uint64_t>(m_startTimecode) + wholeFrames64;
    if(target64 >= static_cast<uint64_t>(m_endTimecode)) {
        m_pending.clear();
        m_pendingPos      = 0;
        m_error.clear();
        m_eof             = true;
        m_baseMs          = posMs;
        m_deliveredFrames = 0;
        return;
    }

    const double frameFraction = static_cast<double>((remMs * SacdFrameRate) % 1000ULL) / 1000.0;
    restartAt(static_cast<uint32_t>(target64), frameFraction, posMs);
}

bool SacdDecoder::decodeFrameToDsd(const SacdFrame& frame, const uint8_t*& dataOut, int& samplesOut)
{
#if SACDISO_USE_FFMPEG_DSD_FMT
    const int expectedBytes = m_channels * SacdBytesPerChannelDsd;

    if(!frame.dst) {
        if(frame.data.size() != expectedBytes) {
            return false;
        }
        dataOut    = reinterpret_cast<const uint8_t*>(frame.data.constData());
        samplesOut = SacdBytesPerChannelDsd;
        return true;
    }

    if(frame.data.size() < 2) {
        return false;
    }

    if(!openCodec(true) || !m_useRawDsdSwr) {
        return false;
    }

    AVCodecContext* ctx = m_codecs[1];
    av_packet_unref(m_packet);
    if(av_new_packet(m_packet, static_cast<int>(frame.data.size())) < 0) {
        return false;
    }
    std::memcpy(m_packet->data, frame.data.constData(), static_cast<size_t>(frame.data.size()));

    if(avcodec_send_packet(ctx, m_packet) < 0) {
        return false;
    }

    av_frame_unref(m_frame);
    if(avcodec_receive_frame(ctx, m_frame) < 0) {
        return false;
    }

    if(m_frame->format != AV_SAMPLE_FMT_DSD || m_frame->nb_samples <= 0 || m_frame->ch_layout.nb_channels != m_channels) {
        return false;
    }

    dataOut    = m_frame->data[0];
    samplesOut = m_frame->nb_samples;
    return true;
#else
    Q_UNUSED(frame)
    Q_UNUSED(dataOut)
    Q_UNUSED(samplesOut)
    return false;
#endif
}

bool SacdDecoder::decodeFrameToFloat(const SacdFrame& frame, std::vector<float>& out)
{
    const auto* payload = reinterpret_cast<const uint8_t*>(frame.data.constData());
    auto payloadSize    = static_cast<int>(frame.data.size());
    bool useDstDecoder  = frame.dst;

    // Legacy FFmpeg (< 9.1): route uncompressed (DstCoded=0) DST frames to dsd_msbf after validating reserved bits.
    if(frame.dst) {
        if(payloadSize < 2) {
            return false;
        }
        if((payload[0] & 0x80) == 0) {
            if((payload[0] & 0x3F) != 0) {
                return false; // ISO/IEC 14496-3 reserved bits must be 0
            }
            ++payload;
            --payloadSize;
            useDstDecoder = false;

            const int expected = m_channels * SacdBytesPerChannelDsd;
            if(payloadSize < expected) {
                return false;
            }
            payloadSize = expected;
        }
    }

    if(!openCodec(useDstDecoder)) {
        return false;
    }

    AVCodecContext* ctx = m_codecs[useDstDecoder ? 1 : 0];

    av_packet_unref(m_packet);
    if(av_new_packet(m_packet, payloadSize) < 0) {
        return false;
    }
    std::memcpy(m_packet->data, payload, static_cast<size_t>(payloadSize));

    if(avcodec_send_packet(ctx, m_packet) < 0) {
        return false;
    }

    av_frame_unref(m_frame);
    if(avcodec_receive_frame(ctx, m_frame) < 0) {
        return false;
    }

    const int samples = m_frame->nb_samples;
    if(samples <= 0 || m_frame->ch_layout.nb_channels != m_channels) {
        return false;
    }

    out.resize(static_cast<size_t>(samples) * static_cast<size_t>(m_channels));

    if(m_frame->format == AV_SAMPLE_FMT_FLTP) {
        for(int i = 0; i < samples; ++i) {
            const size_t base = static_cast<size_t>(i) * static_cast<size_t>(m_channels);
            for(int ch = 0; ch < m_channels; ++ch) {
                const auto* src = reinterpret_cast<const float*>(m_frame->extended_data[ch]);
                out[base + static_cast<size_t>(ch)] = src[i];
            }
        }
    }
    else if(m_frame->format == AV_SAMPLE_FMT_FLT) {
        std::memcpy(out.data(), m_frame->data[0], out.size() * sizeof(float));
    }
    else {
        qCWarning(SACD_DEC) << "Unexpected decoder sample format" << m_frame->format;
        return false;
    }

    return true;
}

bool SacdDecoder::produce()
{
    if(m_eof) {
        return false;
    }

    const size_t frameBytes = static_cast<size_t>(m_channels) * static_cast<size_t>(m_format.bytesPerSample());

    auto appendSamples = [this, frameBytes](const uint8_t* data, size_t frameCount) -> bool {
        size_t firstFrame = 0;
        if(m_skipOutFrames > 0) {
            const auto skip = std::min<uint64_t>(m_skipOutFrames, static_cast<uint64_t>(frameCount));
            firstFrame      = static_cast<size_t>(skip);
            m_skipOutFrames -= skip;
        }

        if(firstFrame >= frameCount) {
            return false;
        }

        const size_t oldBytes    = m_pending.size();
        const size_t addedFrames = frameCount - firstFrame;
        m_pending.insert(m_pending.end(), data + firstFrame * frameBytes, data + frameCount * frameBytes);

        const bool detectOverload = m_logOverloads && m_overloadLogs < MaxOverloadLogEvents;
        double peak               = 1.0;
        int peakCh                = -1;
        size_t peakF              = 0;

        if(m_outputFloat64) {
            processPcmBlock<double>(m_pending.data() + oldBytes, addedFrames, static_cast<size_t>(m_channels),
                                    m_lfeChannel, m_lfeGain, m_gain, detectOverload, peak, peakCh, peakF);
        }
        else {
            processPcmBlock<float>(m_pending.data() + oldBytes, addedFrames, static_cast<size_t>(m_channels),
                                   m_lfeChannel, m_lfeGain, m_gain, detectOverload, peak, peakCh, peakF);
        }

        if(peakCh >= 0) {
            ++m_overloadLogs;
            const uint64_t frameOffset = m_deliveredFrames + ((oldBytes - m_pendingPos) / frameBytes) + peakF;
            const uint64_t posMs       = m_baseMs + (frameOffset * 1000ULL) / static_cast<uint64_t>(m_outRate);
            const QString warning
                = u"SACD PCM overload at %1 ms (ch %2, peak %3)"_s.arg(posMs).arg(peakCh).arg(peak, 0, 'f', 3);
            qCWarning(SACD_DEC).noquote() << warning;
            m_warnings.push_back(warning);
        }

        return true;
    };

    auto recordDecodeError = [this](uint32_t timecode) {
        if(++m_decodeErrors <= 5) {
            const QString warning = u"Failed to decode SACD frame at timecode %1"_s.arg(timecode);
            qCWarning(SACD_DEC).noquote() << warning;
            m_warnings.push_back(warning);
        }
    };

    auto flushResampler = [this, frameBytes, &appendSamples]() {
        if(!m_swr || m_flushedResampler) {
            return;
        }
        m_flushedResampler = true;

        const int est = swr_get_out_samples(m_swr, 0);
        if(est < 0) {
            m_error = u"SACD resampler failed during flush (swr_get_out_samples: %1)"_s.arg(est);
            qCWarning(SACD_DEC).noquote() << m_error;
            return;
        }

        const int capacity = est + 4096;
        m_converted.resize(static_cast<size_t>(capacity) * frameBytes);
        uint8_t* outPtr = m_converted.data();
        const int n     = swr_convert(m_swr, &outPtr, capacity, nullptr, 0);
        if(n < 0) {
            m_error = u"SACD resampler failed during flush (swr_convert: %1)"_s.arg(n);
            qCWarning(SACD_DEC).noquote() << m_error;
            return;
        }
        if(n > 0) {
            appendSamples(m_converted.data(), static_cast<size_t>(n));
        }
    };

    SacdFrame frame;

    while(true) {
        if(abortToken().stop_requested()) {
            m_eof = true;
            return false;
        }

        if(!m_reader->next(frame)) {
            if(m_reader->hasIoError()) {
                m_error = u"Failed to read SACD audio sectors"_s;
                qCWarning(SACD_DEC).noquote() << m_error;
                m_eof = true;
                return false;
            }
            flushResampler();
            m_eof = true;
            return m_pendingPos < m_pending.size();
        }

        if(frame.timecode < m_targetTimecode) {
            continue; // before requested start (pre-gap or seek pre-roll)
        }

        if(frame.timecode >= m_endTimecode) {
            flushResampler();
            m_eof = true;
            return m_pendingPos < m_pending.size();
        }

        ++m_framesRead;
        m_bytesRead += static_cast<uint64_t>(frame.data.size());

        const uint8_t* outData = nullptr;
        int outFrames          = 0;

        const auto convertWithSwr = [this, frameBytes](const uint8_t* inPtr, int inSamples, const uint8_t*& dstData,
                                                       int& dstFrames) -> bool {
            const int est = swr_get_out_samples(m_swr, inSamples);
            if(est < 0) {
                m_error = u"SACD resampler failed (swr_get_out_samples: %1)"_s.arg(est);
                qCWarning(SACD_DEC).noquote() << m_error;
                m_eof = true;
                return false;
            }

            const int capacity = est + 64;
            m_converted.resize(static_cast<size_t>(capacity) * frameBytes);
            uint8_t* outPtr = m_converted.data();
            const int n     = swr_convert(m_swr, &outPtr, capacity, &inPtr, inSamples);
            if(n < 0) {
                m_error = u"SACD resampler failed (swr_convert: %1)"_s.arg(n);
                qCWarning(SACD_DEC).noquote() << m_error;
                m_eof = true;
                return false;
            }
            dstData   = m_converted.data();
            dstFrames = n;
            return true;
        };

        if(m_useRawDsdSwr) {
            const uint8_t* dsdData = nullptr;
            int dsdSamples         = 0;
            const bool decoded     = decodeFrameToDsd(frame, dsdData, dsdSamples);
            if(m_useRawDsdSwr) {
                if(!decoded) {
                    recordDecodeError(frame.timecode);
                    dsdData    = m_dsdSilence.data();
                    dsdSamples = SacdBytesPerChannelDsd;
                }
                if(!convertWithSwr(dsdData, dsdSamples, outData, outFrames)) {
                    return false;
                }
            }
        }

        if(!m_useRawDsdSwr) {
            if(!m_error.isEmpty()) {
                m_eof = true;
                return false;
            }
            if(!decodeFrameToFloat(frame, m_native)) {
                recordDecodeError(frame.timecode);
                m_native.assign(static_cast<size_t>(SacdSamplesPerFrame) * static_cast<size_t>(m_channels), 0.0F);
            }

            outData   = reinterpret_cast<const uint8_t*>(m_native.data());
            outFrames = static_cast<int>(m_native.size() / static_cast<size_t>(m_channels));

            if(m_swr && !convertWithSwr(outData, outFrames, outData, outFrames)) {
                return false;
            }
        }

        if(!appendSamples(outData, static_cast<size_t>(outFrames))) {
            continue;
        }

        return true;
    }
}

QStringList SacdDecoder::takeWarnings()
{
    return std::exchange(m_warnings, {});
}

AudioDecoder::ReadResult SacdDecoder::readAudio(size_t bytes)
{
    if(!m_reader) {
        return ReadResult::endOfStream();
    }

    if(abortToken().stop_requested()) {
        m_eof = true;
        return ReadResult::endOfStream();
    }

    const size_t frameBytes   = static_cast<size_t>(m_channels) * static_cast<size_t>(m_format.bytesPerSample());
    const size_t wantedFrames = std::max<size_t>(1, bytes / frameBytes);

    auto availableFrames = [&]() { return (m_pending.size() - m_pendingPos) / frameBytes; };

    while(availableFrames() < wantedFrames && !m_eof && m_error.isEmpty()) {
        if(abortToken().stop_requested()) {
            m_eof = true;
            return ReadResult::endOfStream();
        }
        produce();
    }

    if(abortToken().stop_requested()) {
        m_eof = true;
        return ReadResult::endOfStream();
    }

    const size_t frames = std::min(wantedFrames, availableFrames());
    if(frames == 0) {
        if(!m_error.isEmpty()) {
            return ReadResult::errorResult(m_error);
        }
        return ReadResult::endOfStream();
    }

    const uint64_t startMs = m_baseMs + (m_deliveredFrames * 1000) / static_cast<uint64_t>(m_outRate);
    const size_t copyBytes = frames * frameBytes;

    AudioBuffer buffer{m_format, startMs};
    buffer.resize(copyBytes);
    std::memcpy(buffer.data(), m_pending.data() + m_pendingPos, copyBytes);

    m_pendingPos += copyBytes;
    m_deliveredFrames += frames;

    if(m_pendingPos >= m_pending.size()) {
        m_pending.clear();
        m_pendingPos = 0;
    }
    else if(m_pendingPos > (1U << 18) && m_pendingPos * 2 > m_pending.size()) {
        m_pending.erase(m_pending.begin(), m_pending.begin() + static_cast<std::ptrdiff_t>(m_pendingPos));
        m_pendingPos = 0;
    }

    return ReadResult::data(std::move(buffer));
}

AudioBuffer SacdDecoder::readBuffer(size_t bytes)
{
    auto result = readAudio(bytes);
    if(result.status == ReadStatus::DecodedAudio) {
        return std::move(result.buffer);
    }
    return {};
}

int SacdDecoder::bitrate() const
{
    if(m_framesRead == 0 || m_areaIndex < 0 || static_cast<size_t>(m_areaIndex) >= m_disc.areas.size()) {
        return 0;
    }

    if(!m_disc.areas[static_cast<size_t>(m_areaIndex)].isDst()) {
        return 0;
    }

    // bits per second over the frames decoded so far, as kbit/s
    return static_cast<int>((m_bytesRead * 8 * SacdFrameRate) / (m_framesRead * 1000));
}
} // namespace Fooyin::SacdIso
