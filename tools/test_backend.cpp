// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright © 2026, fooyin contributors

#include "sacdinput.h"
#include "sacdisosettings.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QDebug>
#include <QFile>
#include <QTemporaryDir>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

using namespace Fooyin;
using namespace Fooyin::SacdIso;

namespace {
template <typename T>
double goertzel(const std::vector<T>& x, int ch, int channels, double freq, double rate, size_t skip)
{
    const auto uCh = static_cast<size_t>(ch);
    const auto uC  = static_cast<size_t>(channels);
    const double w = 2.0 * M_PI * freq / rate;
    const double c = 2.0 * std::cos(w);
    double s1      = 0.0;
    double s2      = 0.0;
    const size_t n = x.size() / uC;
    size_t cnt     = 0;
    for(size_t i = skip; i < n; ++i) {
        const double v  = static_cast<double>(x[i * uC + uCh]);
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

template <typename T>
bool allFinite(const std::vector<T>& x)
{
    return std::all_of(x.begin(), x.end(), [](T v) { return std::isfinite(v); });
}

template <typename T>
double bandEnergyRms(const std::vector<T>& x, int ch, int channels, const std::vector<double>& freqs, double rate,
                     size_t skip)
{
    double sumSq = 0.0;
    for(const double freq : freqs) {
        const double g = goertzel(x, ch, channels, freq, rate, skip);
        sumSq += g * g;
    }
    return freqs.empty() ? 0.0 : std::sqrt(sumSq / static_cast<double>(freqs.size()));
}

struct Result
{
    std::vector<float> pcm;
    std::vector<double> pcm64;
    AudioFormat format;
    uint64_t firstStart{0};
    bool monotonic{true};
    uint64_t lastEnd{0};
    int channels{0};
    int rate{0};
    bool valid{false};
};

Result decodeAll(QFile& f, const Track& track, int64_t seekMs = -1, AudioDecoder::DecoderOptions options = {})
{
    Result r;
    SacdDecoder dec;
    AudioSource src;
    src.filepath = f.fileName();
    src.device   = &f;
    f.seek(0);
    auto fmt = dec.init(src, track, options);
    if(!fmt) {
        return r;
    }
    r.valid    = true;
    r.format   = *fmt;
    r.channels = fmt->channelCount();
    r.rate     = fmt->sampleRate();

    if(seekMs >= 0) {
        dec.seek(static_cast<uint64_t>(seekMs));
    }

    bool first       = true;
    uint64_t prevEnd = 0;
    while(true) {
        AudioBuffer b = dec.readBuffer(16384);
        if(!b.isValid()) {
            break;
        }
        if(first) {
            r.firstStart = b.startTime();
            first        = false;
        }
        else if(b.startTime() + 1 < prevEnd || b.startTime() > prevEnd + 2) {
            r.monotonic = false;
        }
        prevEnd   = b.endTime();
        r.lastEnd = prevEnd;
        if(b.format().sampleFormat() == SampleFormat::F64) {
            const size_t old = r.pcm64.size();
            r.pcm64.resize(old + static_cast<size_t>(b.sampleCount()));
            std::memcpy(r.pcm64.data() + old, b.data(), static_cast<size_t>(b.byteCount()));
        }
        else {
            const size_t old = r.pcm.size();
            r.pcm.resize(old + static_cast<size_t>(b.sampleCount()));
            std::memcpy(r.pcm.data() + old, b.data(), static_cast<size_t>(b.byteCount()));
        }
    }
    dec.stop();
    return r;
}

Result decodeAll(QFile& f, int subsong, int64_t seekMs = -1, AudioDecoder::DecoderOptions options = {})
{
    Track t(f.fileName(), subsong);
    return decodeAll(f, t, seekMs, options);
}

void resetSettings()
{
    FySettings s;
    s.setValue(QLatin1String{SettingAreaSelection}, static_cast<int>(AreaSelection::Both));
    s.setValue(QLatin1String{SettingSacdPcmRate}, DefaultSacdPcmRate);
    s.setValue(QLatin1String{SettingSacdUltrasonicLpf}, DefaultSacdUltrasonicLpf);
    s.setValue(QLatin1String{SettingSacdFloat64}, false);
    s.setValue(QLatin1String{SettingSacdGainDb}, 0.0);
    s.setValue(QLatin1String{SettingSacdGainWithRg}, false);
    s.setValue(QLatin1String{SettingSacdLfeDb}, 0.0);
    s.setValue(QLatin1String{SettingSacdLogOverloads}, false);
    s.setValue(QLatin1String{SettingSacdEditedMaster}, false);
    s.setValue(QLatin1String{SettingSacdTextLanguage}, QString{});
}
} // namespace

int main(int argc, char** argv)
{
    QTemporaryDir tempConfig;
    if(!tempConfig.isValid()) {
        qWarning() << "Failed to create temporary config dir";
        return 1;
    }
    qputenv("XDG_CONFIG_HOME", tempConfig.path().toUtf8());
    qputenv("XDG_DATA_HOME", tempConfig.filePath(QStringLiteral("data")).toUtf8());

    QCoreApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("fooyin-test"));
    QCoreApplication::setApplicationName(QStringLiteral("fooyin-test"));

    QString isoPath;
    QString psnPath;
    QString dstRawPath;
    QString layout31Path;
    QString layout51Path;
    QString stereoOnlyPath;
    QString multiOnlyPath;
    QString emasterPath;
    QString multisectorPath;

    for(int i = 1; i < argc; ++i) {
        const QString arg = QString::fromLocal8Bit(argv[i]);
        if(arg == QLatin1String("--psn") && i + 1 < argc) {
            psnPath = QString::fromLocal8Bit(argv[++i]);
        }
        else if(arg == QLatin1String("--dst-raw") && i + 1 < argc) {
            dstRawPath = QString::fromLocal8Bit(argv[++i]);
        }
        else if(arg == QLatin1String("--layout-31") && i + 1 < argc) {
            layout31Path = QString::fromLocal8Bit(argv[++i]);
        }
        else if(arg == QLatin1String("--layout-51") && i + 1 < argc) {
            layout51Path = QString::fromLocal8Bit(argv[++i]);
        }
        else if(arg == QLatin1String("--stereo-only") && i + 1 < argc) {
            stereoOnlyPath = QString::fromLocal8Bit(argv[++i]);
        }
        else if(arg == QLatin1String("--multi-only") && i + 1 < argc) {
            multiOnlyPath = QString::fromLocal8Bit(argv[++i]);
        }
        else if(arg == QLatin1String("--emaster") && i + 1 < argc) {
            emasterPath = QString::fromLocal8Bit(argv[++i]);
        }
        else if(arg == QLatin1String("--multisector") && i + 1 < argc) {
            multisectorPath = QString::fromLocal8Bit(argv[++i]);
        }
        else if(!arg.startsWith(QLatin1String("--")) && isoPath.isEmpty()) {
            isoPath = arg;
        }
        else {
            qWarning() << "Unknown or incomplete argument:" << arg;
            return 1;
        }
    }

    if(isoPath.isEmpty()) {
        qWarning() << "Usage: test_backend <basic.iso> [--psn <iso>] [--dst-raw <iso>] [--layout-31 <iso>] "
                      "[--layout-51 <iso>] [--stereo-only <iso>] [--multi-only <iso>] [--emaster <iso>] "
                      "[--multisector <iso>]";
        return 1;
    }

    int errors = 0;
    auto check = [&](bool cond, const QString& msg) {
        if(!cond) {
            qWarning().noquote() << "FAIL:" << msg;
            ++errors;
        }
    };

    resetSettings();

    // 1. Basic ISO: SacdReader metadata + discCopyright fallback + SACD_IGL genres
    QFile f(isoPath);
    if(!f.open(QIODevice::ReadOnly)) {
        qWarning() << "Cannot open:" << isoPath;
        return 2;
    }

    {
        SacdReader rd;
        AudioSource src;
        src.filepath = f.fileName();
        src.device   = &f;
        check(rd.init(src), QStringLiteral("SacdReader::init basic"));
        check(rd.subsongCount() == 3, QStringLiteral("SacdReader subsongCount == 3"));
        for(int i = 0; i < rd.subsongCount(); ++i) {
            Track t(f.fileName(), i);
            check(rd.readTrack(src, t), QStringLiteral("readTrack subsong %1").arg(i));
            check(t.sampleRate() == SacdDsdRate, QStringLiteral("subsong %1 sampleRate").arg(i));
            check(t.bitDepth() == 1, QStringLiteral("subsong %1 bitDepth").arg(i));
            check(t.bitrate() > 0, QStringLiteral("subsong %1 bitrate > 0").arg(i));
            check(t.extraTag(QStringLiteral("COPYRIGHT")) == QStringList{QStringLiteral("2026 Synthetic Disc Copyright")},
                  QStringLiteral("subsong %1 discCopyright fallback").arg(i));
        }
    }

    // 2. Basic decoding at all 8 supported PCM sample rates
    const std::vector<int> allRates = {44100, 48000, 88200, 96000, 176400, 192000, 352800, 384000};
    for(const int rate : allRates) {
        resetSettings();
        FySettings s;
        s.setValue(QLatin1String{SettingSacdPcmRate}, rate);
        check(sacdPcmRate() == rate, QStringLiteral("sacdPcmRate accepts %1").arg(rate));

        const auto r = decodeAll(f, 0);
        check(r.valid && r.rate == rate && r.channels == 2, QStringLiteral("decode @%1 Hz").arg(rate));
        check(r.monotonic, QStringLiteral("monotonic timestamps @%1 Hz").arg(rate));
        const size_t skip = static_cast<size_t>(rate / 20); // skip first 50 ms
        const double g0   = goertzel(r.pcm, 0, 2, 1000.0, rate, skip);
        const double g1   = goertzel(r.pcm, 1, 2, 2000.0, rate, skip);
        check(g0 > 0.44 && g0 < 0.56, QStringLiteral("ch0 1kHz @%1 Hz got %2").arg(rate).arg(g0));
        check(g1 > 0.44 && g1 < 0.56, QStringLiteral("ch1 2kHz @%1 Hz got %2").arg(rate).arg(g1));
    }

    // 3. 5.0 channel layout check (BL/BR, not SL/SR) + tone separation
    {
        resetSettings();
        const auto r = decodeAll(f, 2);
        using Pos    = AudioFormat::ChannelPosition;
        const AudioFormat::ChannelLayout expected50
            = {Pos::FrontLeft, Pos::FrontRight, Pos::FrontCenter, Pos::BackLeft, Pos::BackRight};
        check(r.valid && r.format.channelLayout() == expected50, QStringLiteral("5.0 layout uses BackLeft/BackRight"));
        for(int c = 0; c < 5; ++c) {
            const double g = goertzel(r.pcm, c, 5, 500.0 * (c + 1), r.rate, 2000);
            check(g > 0.44 && g < 0.56, QStringLiteral("5ch ch%1 tone got %2").arg(c).arg(g));
        }
    }

    // 4. Gain +6 dB, ReplayGain automatic bypass, SettingSacdGainWithRg override, and Overload logging
    {
        resetSettings();
        FySettings s;
        s.setValue(QLatin1String{SettingSacdGainDb}, 6.0);
        const auto boosted = decodeAll(f, 0);
        const double gBoost = goertzel(boosted.pcm, 0, 2, 1000.0, boosted.rate, 2000);
        check(gBoost > 0.90 && gBoost < 1.06, QStringLiteral("+6dB gain amplitude got %1").arg(gBoost));

        // Track with ReplayGain tag -> gain bypassed by default
        Track rgTrack(f.fileName(), 0);
        rgTrack.setRGTrackGain(-3.5F);
        const auto bypassed = decodeAll(f, rgTrack);
        const double gBypass = goertzel(bypassed.pcm, 0, 2, 1000.0, bypassed.rate, 2000);
        check(gBypass > 0.44 && gBypass < 0.56, QStringLiteral("RG bypass keeps 0dB got %1").arg(gBypass));

        // SettingSacdGainWithRg = true -> applies gain even when RG present
        s.setValue(QLatin1String{SettingSacdGainWithRg}, true);
        const auto forced = decodeAll(f, rgTrack);
        const double gForced = goertzel(forced.pcm, 0, 2, 1000.0, forced.rate, 2000);
        check(gForced > 0.90 && gForced < 1.06, QStringLiteral("GainWithRg applies +6dB got %1").arg(gForced));

        // NoSeeking (offline analysis/ReplayGain/DR scans) unconditionally bypasses manual SacdGainDb,
        // even when GainWithReplayGain is enabled; normal conversion (ForConversion) still applies it.
        s.setValue(QLatin1String{SettingSacdGainWithRg}, false);
        const auto scanNoRg = decodeAll(f, 0, -1, AudioDecoder::NoSeeking);
        const double gScanNoRg = goertzel(scanNoRg.pcm, 0, 2, 1000.0, scanNoRg.rate, 2000);
        check(gScanNoRg > 0.44 && gScanNoRg < 0.56,
              QStringLiteral("NoSeeking bypasses +6dB (GainWithRg=false) got %1").arg(gScanNoRg));

        const auto convOnly = decodeAll(f, 0, -1, AudioDecoder::ForConversion);
        const double gConvOnly = goertzel(convOnly.pcm, 0, 2, 1000.0, convOnly.rate, 2000);
        check(gConvOnly > 0.90 && gConvOnly < 1.06,
              QStringLiteral("ForConversion keeps +6dB manual gain got %1").arg(gConvOnly));

        const auto conv = decodeAll(f, 0, -1, AudioDecoder::ForConversion | AudioDecoder::NoLooping);
        const double gConv = goertzel(conv.pcm, 0, 2, 1000.0, conv.rate, 2000);
        check(gConv > 0.90 && gConv < 1.06,
              QStringLiteral("ForConversion|NoLooping keeps +6dB manual gain got %1").arg(gConv));

        s.setValue(QLatin1String{SettingSacdGainWithRg}, true);
        const auto scanForcedNoRg = decodeAll(f, 0, -1, AudioDecoder::NoSeeking);
        const double gScanForcedNoRg = goertzel(scanForcedNoRg.pcm, 0, 2, 1000.0, scanForcedNoRg.rate, 2000);
        check(gScanForcedNoRg > 0.44 && gScanForcedNoRg < 0.56,
              QStringLiteral("NoSeeking bypasses +6dB (GainWithRg=true, no RG) got %1").arg(gScanForcedNoRg));

        const auto scanForcedRg
            = decodeAll(f, rgTrack, -1, AudioDecoder::NoSeeking | AudioDecoder::NoInfiniteLooping);
        const double gScanForcedRg = goertzel(scanForcedRg.pcm, 0, 2, 1000.0, scanForcedRg.rate, 2000);
        check(gScanForcedRg > 0.44 && gScanForcedRg < 0.56,
              QStringLiteral("NoSeeking bypasses +6dB (GainWithRg=true, with RG) got %1").arg(gScanForcedRg));

        // Overload logging enabled with +12 dB gain (amplitude ~2.0 > 1.0) must not crash
        s.setValue(QLatin1String{SettingSacdGainDb}, 12.0);
        s.setValue(QLatin1String{SettingSacdLogOverloads}, true);
        const auto hot = decodeAll(f, 0);
        check(hot.valid && !hot.pcm.empty(), QStringLiteral("Overload logging completes cleanly"));
    }

    // 4b. Fooyin 0.16 AudioDecoder API: readAudio(), readBuffer() parity, takeWarnings(), requestAbort(), and I/O Error
    {
        resetSettings();

        // readAudio() -> DecodedAudio ... EndOfStream + exact sample parity with readBuffer()
        const auto ref = decodeAll(f, 0);
        SacdDecoder dec;
        AudioSource src{f.fileName(), &f};
        Track t(f.fileName(), 0);
        f.seek(0);
        check(dec.init(src, t, {}).has_value(), QStringLiteral("readAudio init"));

        std::vector<float> audioPcm;
        int decodedChunks = 0;
        bool sawEos       = false;
        bool sawError     = false;
        while(true) {
            const auto res = dec.readAudio(16384);
            if(res.status == AudioDecoder::ReadStatus::DecodedAudio) {
                check(res.buffer.isValid() && res.buffer.byteCount() > 0, QStringLiteral("readAudio DecodedAudio valid"));
                const auto* p = reinterpret_cast<const float*>(res.buffer.data());
                audioPcm.insert(audioPcm.end(), p, p + res.buffer.sampleCount());
                ++decodedChunks;
            }
            else if(res.status == AudioDecoder::ReadStatus::EndOfStream) {
                sawEos = true;
                break;
            }
            else {
                sawError = true;
                break;
            }
        }
        check(decodedChunks > 0 && sawEos && !sawError, QStringLiteral("readAudio yields DecodedAudio then EndOfStream"));
        check(dec.readAudio(16384).status == AudioDecoder::ReadStatus::EndOfStream,
              QStringLiteral("readAudio stays at EndOfStream after completion"));
        check(audioPcm == ref.pcm, QStringLiteral("readAudio() and readBuffer() produce identical PCM"));
        check(dec.takeWarnings().isEmpty(), QStringLiteral("no warnings on normal decode"));
        dec.stop();

        // takeWarnings() drains overload warnings when LogOverloads=true and +24 dB clips
        FySettings s;
        s.setValue(QLatin1String{SettingSacdGainDb}, 24.0);
        s.setValue(QLatin1String{SettingSacdLogOverloads}, true);
        f.seek(0);
        check(dec.init(src, t, {}).has_value(), QStringLiteral("takeWarnings init"));
        while(dec.readAudio(16384).status == AudioDecoder::ReadStatus::DecodedAudio) { }
        const QStringList warnings = dec.takeWarnings();
        check(!warnings.isEmpty() && warnings.size() <= 16,
              QStringLiteral("takeWarnings returns rate-limited overload warnings (got %1)").arg(warnings.size()));
        check(!warnings.isEmpty() && warnings.first().contains(QStringLiteral("overload"), Qt::CaseInsensitive),
              QStringLiteral("takeWarnings message describes overload"));
        check(dec.takeWarnings().isEmpty(), QStringLiteral("second takeWarnings() call returns empty"));
        dec.stop();

        // LogOverloads=false -> takeWarnings() stays empty even with +24 dB clipping
        s.setValue(QLatin1String{SettingSacdLogOverloads}, false);
        f.seek(0);
        check(dec.init(src, t, {}).has_value(), QStringLiteral("takeWarnings disabled init"));
        while(dec.readAudio(16384).status == AudioDecoder::ReadStatus::DecodedAudio) { }
        check(dec.takeWarnings().isEmpty(), QStringLiteral("takeWarnings empty when LogOverloads=false"));
        dec.stop();

        // requestAbort() stops readAudio() promptly before full track completion without Error
        resetSettings();
        SacdDecoder abortDec;
        f.seek(0);
        check(abortDec.init(src, t, {}).has_value(), QStringLiteral("abort init"));
        const auto firstChunk = abortDec.readAudio(4096);
        check(firstChunk.status == AudioDecoder::ReadStatus::DecodedAudio, QStringLiteral("abort first readAudio decoded"));
        abortDec.requestAbort();
        const auto afterAbort = abortDec.readAudio(4096);
        check(afterAbort.status == AudioDecoder::ReadStatus::EndOfStream && afterAbort.error.isEmpty(),
              QStringLiteral("readAudio returns EndOfStream without error after requestAbort()"));
        check(static_cast<size_t>(firstChunk.buffer.sampleCount()) < ref.pcm.size(),
              QStringLiteral("requestAbort() stopped before decoding full track"));
        abortDec.stop();

        // Fatal sector read I/O failure surfaces as ReadStatus::Error (not EndOfStream)
        class FailingReadBuffer : public QBuffer
        {
        public:
            using QBuffer::QBuffer;
            bool failReads{false};

        protected:
            qint64 readData(char* data, qint64 maxlen) override
            {
                if(failReads) {
                    return -1;
                }
                return QBuffer::readData(data, maxlen);
            }
        };

        f.seek(0);
        QByteArray isoBytes = f.readAll();
        FailingReadBuffer failBuf(&isoBytes);
        check(failBuf.open(QIODevice::ReadOnly), QStringLiteral("open FailingReadBuffer"));
        SacdDecoder errDec;
        AudioSource failSrc{f.fileName(), &failBuf};
        check(errDec.init(failSrc, t, {}).has_value(), QStringLiteral("FailingReadBuffer init"));
        failBuf.failReads = true;
        const auto errRes = errDec.readAudio(16384);
        check(errRes.status == AudioDecoder::ReadStatus::Error && !errRes.error.isEmpty(),
              QStringLiteral("sector read I/O failure returns ReadStatus::Error"));
        errDec.stop();
    }

    // 5. Seeking: normal seek + extreme UINT64_MAX seek (no UB / wraparound)
    {
        resetSettings();
        const auto s1 = decodeAll(f, 0, 200);
        check(s1.valid && s1.firstStart == 200 && s1.monotonic, QStringLiteral("seek 200ms valid & monotonic"));

        SacdDecoder dec;
        AudioSource src{f.fileName(), &f};
        Track t(f.fileName(), 0);
        f.seek(0);
        check(dec.init(src, t, {}).has_value(), QStringLiteral("init for extreme seek"));
        dec.seek(std::numeric_limits<uint64_t>::max());
        const AudioBuffer afterEnd = dec.readBuffer(16384);
        check(!afterEnd.isValid(), QStringLiteral("seek(UINT64_MAX) reaches EOF cleanly without wraparound"));
        dec.stop();
    }

    // 6. Optional 2064-byte PSN ISO playback
    if(!psnPath.isEmpty()) {
        resetSettings();
        QFile fp(psnPath);
        check(fp.open(QIODevice::ReadOnly), QStringLiteral("open PSN ISO"));
        const auto r = decodeAll(fp, 0);
        const double g0 = goertzel(r.pcm, 0, 2, 1000.0, r.rate, 2000);
        check(r.valid && r.monotonic && g0 > 0.44 && g0 < 0.56, QStringLiteral("2064 PSN decode tone got %1").arg(g0));
    }

    // 7. Optional DstCoded=0 ISO playback
    if(!dstRawPath.isEmpty()) {
        resetSettings();
        QFile fd(dstRawPath);
        check(fd.open(QIODevice::ReadOnly), QStringLiteral("open DST-raw ISO"));
        const auto r = decodeAll(fd, 0);
        const double g0 = goertzel(r.pcm, 0, 2, 1000.0, r.rate, 2000);
        check(r.valid && r.monotonic && g0 > 0.44 && g0 < 0.56, QStringLiteral("DST-raw decode tone got %1").arg(g0));
    }

    // 8. Optional 4ch 3.1 (loudspeaker_config=2) layout + LFE -10 dB / +10 dB
    if(!layout31Path.isEmpty()) {
        resetSettings();
        QFile f31(layout31Path);
        check(f31.open(QIODevice::ReadOnly), QStringLiteral("open 3.1 ISO"));
        const auto r0 = decodeAll(f31, 0);
        using Pos     = AudioFormat::ChannelPosition;
        const AudioFormat::ChannelLayout expected31 = {Pos::FrontLeft, Pos::FrontRight, Pos::FrontCenter, Pos::LFE};
        check(r0.valid && r0.format.channelLayout() == expected31, QStringLiteral("4ch config=2 maps to 3.1 (FL,FR,FC,LFE)"));

        FySettings s;
        s.setValue(QLatin1String{SettingSacdLfeDb}, -10.0);
        const auto rLfe = decodeAll(f31, 0);
        const double gFl  = goertzel(rLfe.pcm, 0, 4, 500.0, rLfe.rate, 2000);
        const double gLfe = goertzel(rLfe.pcm, 3, 4, 2000.0, rLfe.rate, 2000);
        // -10 dB => 0.5 * 10^(-10/20) ~= 0.158
        check(gFl > 0.44 && gFl < 0.56, QStringLiteral("3.1 LFE -10dB leaves FL untouched: %1").arg(gFl));
        check(gLfe > 0.13 && gLfe < 0.19, QStringLiteral("3.1 LFE -10dB attenuates ch3 (LFE): %1").arg(gLfe));
    }

    // 9. Optional 5.1 (loudspeaker_config=4) layout + LFE +10 dB
    if(!layout51Path.isEmpty()) {
        resetSettings();
        QFile f51(layout51Path);
        check(f51.open(QIODevice::ReadOnly), QStringLiteral("open 5.1 ISO"));
        FySettings s;
        s.setValue(QLatin1String{SettingSacdLfeDb}, 10.0);
        const auto r51 = decodeAll(f51, 0);
        using Pos      = AudioFormat::ChannelPosition;
        const AudioFormat::ChannelLayout expected51
            = {Pos::FrontLeft, Pos::FrontRight, Pos::FrontCenter, Pos::LFE, Pos::BackLeft, Pos::BackRight};
        check(r51.valid && r51.format.channelLayout() == expected51, QStringLiteral("5.1 layout matches"));
        const double gLfe = goertzel(r51.pcm, 3, 6, 2000.0, r51.rate, 2000);
        // +10 dB => 0.5 * 10^(10/20) ~= 1.581
        check(gLfe > 1.40 && gLfe < 1.75, QStringLiteral("5.1 LFE +10dB boosts ch3 (LFE): %1").arg(gLfe));
    }

    // 10. AreaSelection fallback: MultichannelOnly on stereo-only ISO & StereoOnly on MCH-only ISO
    if(!stereoOnlyPath.isEmpty()) {
        resetSettings();
        FySettings s;
        s.setValue(QLatin1String{SettingAreaSelection}, static_cast<int>(AreaSelection::MultichannelOnly));
        QFile fs(stereoOnlyPath);
        check(fs.open(QIODevice::ReadOnly), QStringLiteral("open stereo-only ISO"));
        SacdReader rd;
        AudioSource src{fs.fileName(), &fs};
        check(rd.init(src), QStringLiteral("init stereo-only ISO"));
        Track t(fs.fileName(), 0);
        check(rd.readTrack(src, t), QStringLiteral("MultichannelOnly falls back to Stereo when no MCH area exists"));
    }
    if(!multiOnlyPath.isEmpty()) {
        resetSettings();
        FySettings s;
        s.setValue(QLatin1String{SettingAreaSelection}, static_cast<int>(AreaSelection::StereoOnly));
        QFile fm(multiOnlyPath);
        check(fm.open(QIODevice::ReadOnly), QStringLiteral("open multi-only ISO"));
        SacdReader rd;
        AudioSource src{fm.fileName(), &fm};
        check(rd.init(src), QStringLiteral("init multi-only ISO"));
        Track t(fm.fileName(), 0);
        check(rd.readTrack(src, t), QStringLiteral("StereoOnly falls back to Multichannel when no Stereo area exists"));
    }

    // 11. Edited Master Playback (EMaster): includes pregap (track 0) and inter-track pause
    if(!emasterPath.isEmpty()) {
        resetSettings();
        QFile fe(emasterPath);
        check(fe.open(QIODevice::ReadOnly), QStringLiteral("open EMaster ISO"));
        const auto normal = decodeAll(fe, 0);

        FySettings s;
        s.setValue(QLatin1String{SettingSacdEditedMaster}, true);
        const auto emaster = decodeAll(fe, 0);
        check(normal.valid && emaster.valid, QStringLiteral("EMaster decode valid"));
        // Normal skips 10-frame pregap & 10-frame pause (30 frames = 400ms); EMaster plays 10 + 30 + 10 = 50 frames (~667ms)
        check(emaster.pcm.size() > normal.pcm.size() + static_cast<size_t>(normal.rate / 5) * 2,
              QStringLiteral("EMaster track 0 includes pregap + inter-track pause (%1 vs %2 samples)")
                  .arg(emaster.pcm.size())
                  .arg(normal.pcm.size()));

        SacdReader rd;
        fe.seek(0);
        AudioSource src{fe.fileName(), &fe};
        check(rd.init(src), QStringLiteral("EMaster reader init"));
        Track tEmaster(fe.fileName(), 0);
        check(rd.readTrack(src, tEmaster), QStringLiteral("EMaster readTrack track 0"));
        const uint64_t decodedMs0 = (static_cast<uint64_t>(emaster.pcm.size() / 2) * 1000ULL)
                                  / static_cast<uint64_t>(emaster.rate);
        check(tEmaster.duration() == 666,
              QStringLiteral("EMaster track 0 duration == 666 ms (50 frames), got %1 ms").arg(tEmaster.duration()));
        check(std::abs(static_cast<int64_t>(tEmaster.duration()) - static_cast<int64_t>(decodedMs0)) <= 1,
              QStringLiteral("EMaster track 0 reader duration (%1 ms) matches decoded duration (%2 ms)")
                  .arg(tEmaster.duration())
                  .arg(decodedMs0));

        const auto emaster1 = decodeAll(fe, 1);
        check(emaster1.valid, QStringLiteral("EMaster track 1 decode valid"));
        Track tEmaster1(fe.fileName(), 1);
        check(rd.readTrack(src, tEmaster1), QStringLiteral("EMaster readTrack track 1"));
        const uint64_t decodedMs1 = (static_cast<uint64_t>(emaster1.pcm.size() / 2) * 1000ULL)
                                  / static_cast<uint64_t>(emaster1.rate);
        check(tEmaster1.duration() == 400,
              QStringLiteral("EMaster track 1 duration == 400 ms (30 frames), got %1 ms").arg(tEmaster1.duration()));
        check(std::abs(static_cast<int64_t>(tEmaster1.duration()) - static_cast<int64_t>(decodedMs1)) <= 1,
              QStringLiteral("EMaster track 1 reader duration (%1 ms) matches decoded duration (%2 ms)")
                  .arg(tEmaster1.duration())
                  .arg(decodedMs1));
    }

    // 12. Edited Master shared boundary sector: next.startLsn starts both track 0's last frame (tc=4)
    //     and track 1's first frame (tc=5). SacdReader::readTrack() must use next.startFrame / info.startFrame
    //     (matching SacdDecoder::init()) instead of drifting by 1 frame via firstTimecode(next.startLsn).
    {
        resetSettings();
        FySettings s;
        s.setValue(QLatin1String{SettingSacdEditedMaster}, true);

        auto writeBe16 = [](uint8_t* p, uint16_t v) {
            p[0] = static_cast<uint8_t>((v >> 8) & 0xFF);
            p[1] = static_cast<uint8_t>(v & 0xFF);
        };
        auto writeBe32 = [](uint8_t* p, uint32_t v) {
            p[0] = static_cast<uint8_t>((v >> 24) & 0xFF);
            p[1] = static_cast<uint8_t>((v >> 16) & 0xFF);
            p[2] = static_cast<uint8_t>((v >> 8) & 0xFF);
            p[3] = static_cast<uint8_t>(v & 0xFF);
        };

        constexpr int TotalSectors = 545;
        QByteArray img(TotalSectors * SacdSectorSize, '\0');
        auto* base = reinterpret_cast<uint8_t*>(img.data());

        // Master TOC at LSN 510
        uint8_t* m = base + SacdMasterTocLsn * SacdSectorSize;
        std::memcpy(m, "SACDMTOC", 8);
        m[8] = 1;
        m[9] = 0x14;
        writeBe32(m + 64, 520);
        writeBe16(m + 84, 4); // hdr + SACDTTxt + SACDTRL1 + SACDTRL2

        // Area TOC at LSN 520
        uint8_t* at = base + 520 * SacdSectorSize;
        std::memcpy(at, "TWOCHTOC", 8);
        at[8] = 1;
        at[9] = 0x14;
        writeBe16(at + 10, 4);
        at[20] = 4;
        at[21] = 0; // DST
        at[32] = 2;
        at[33] = 0;
        at[69] = 2; // 2 tracks
        writeBe32(at + 72, 540);
        writeBe32(at + 76, 541);
        std::memcpy(at + 1 * SacdSectorSize, "SACDTTxt", 8);

        // SACDTRL1: Track 0 LSN 540 len 2, Track 1 LSN 541 len 1 (shares sector 541)
        uint8_t* trl1 = at + 2 * SacdSectorSize;
        std::memcpy(trl1, "SACDTRL1", 8);
        writeBe32(trl1 + 8 + 0, 540);
        writeBe32(trl1 + 8 + 255 * 4 + 0, 2);
        writeBe32(trl1 + 8 + 4, 541);
        writeBe32(trl1 + 8 + 255 * 4 + 4, 1);

        // SACDTRL2: Track 0 startFrame=2 dur=3 (tc 2..4), Track 1 startFrame=5 dur=2 (tc 5..6)
        uint8_t* trl2 = at + 3 * SacdSectorSize;
        std::memcpy(trl2, "SACDTRL2", 8);
        trl2[8 + 2]           = 2; // track 0 startFrame = 2 (pregap tc 0..1)
        trl2[8 + 255 * 4 + 2] = 3; // track 0 durationFrames = 3
        trl2[8 + 4 + 2]       = 5; // track 1 startFrame = 5
        trl2[8 + 255 * 4 + 6] = 2; // track 1 durationFrames = 2

        // Sector 540: starts frame tc=0 (pregap)
        uint8_t* sec540 = base + 540 * SacdSectorSize;
        sec540[0]       = static_cast<uint8_t>((1 << 5) | (1 << 2) | 1); // 1 pkt, 1 frameInfo, DST
        sec540[1]       = static_cast<uint8_t>((1 << 7) | (2 << 3));
        sec540[2]       = 10;
        sec540[5]       = 0; // tc = 0

        // Sector 541 (shared boundary): starts tc=4 (track 0 tail), tc=5 (track 1 start), tc=6 (track 1 end)
        uint8_t* sec541 = base + 541 * SacdSectorSize;
        sec541[0]       = static_cast<uint8_t>((3 << 5) | (3 << 2) | 1); // 3 pkts, 3 frameInfos, DST
        for(int p = 0; p < 3; ++p) {
            sec541[1 + p * 2]     = static_cast<uint8_t>((1 << 7) | (2 << 3));
            sec541[1 + p * 2 + 1] = 10;
        }
        // DST frame info = 4 bytes each
        sec541[7 + 0 * 4 + 2] = 4;
        sec541[7 + 1 * 4 + 2] = 5;
        sec541[7 + 2 * 4 + 2] = 6;

        QBuffer buf(&img);
        check(buf.open(QIODevice::ReadOnly), QStringLiteral("open shared-boundary EMaster QBuffer"));

        SacdReader rd;
        AudioSource src{QStringLiteral("shared_boundary.iso"), &buf};
        check(rd.init(src), QStringLiteral("init shared-boundary EMaster reader"));

        Track t0(QStringLiteral("shared_boundary.iso"), 0);
        check(rd.readTrack(src, t0), QStringLiteral("readTrack shared-boundary track 0"));
        // Frames 0..4 => 5 frames => 5 * 1000 / 75 = 66 ms (NOT 4 frames = 53 ms)
        check(t0.duration() == 66,
              QStringLiteral("EMaster shared-boundary track 0 duration == 66 ms, got %1 ms").arg(t0.duration()));

        Track t1(QStringLiteral("shared_boundary.iso"), 1);
        check(rd.readTrack(src, t1), QStringLiteral("readTrack shared-boundary track 1"));
        // Frames 5..6 => 2 frames => 2 * 1000 / 75 = 26 ms (NOT 3 frames = 40 ms)
        check(t1.duration() == 26,
              QStringLiteral("EMaster shared-boundary track 1 duration == 26 ms, got %1 ms").arg(t1.duration()));
    }

    // 13. area.copyright third fallback + track.extraMessage COMMENT handling
    {
        resetSettings();

        auto writeBe16 = [](uint8_t* p, uint16_t v) {
            p[0] = static_cast<uint8_t>((v >> 8) & 0xFF);
            p[1] = static_cast<uint8_t>(v & 0xFF);
        };
        auto writeBe32 = [](uint8_t* p, uint32_t v) {
            p[0] = static_cast<uint8_t>((v >> 24) & 0xFF);
            p[1] = static_cast<uint8_t>((v >> 16) & 0xFF);
            p[2] = static_cast<uint8_t>((v >> 8) & 0xFF);
            p[3] = static_cast<uint8_t>(v & 0xFF);
        };

        constexpr int TotalSectors = 545;
        QByteArray img(TotalSectors * SacdSectorSize, '\0');
        auto* base = reinterpret_cast<uint8_t*>(img.data());

        // Master TOC at LSN 510 (no SACDText -> albumCopyright and discCopyright are empty)
        uint8_t* m = base + SacdMasterTocLsn * SacdSectorSize;
        std::memcpy(m, "SACDMTOC", 8);
        m[8] = 1;
        m[9] = 0x14;
        writeBe32(m + 64, 520);
        writeBe16(m + 84, 4); // hdr + SACDTTxt + SACDTRL1 + SACDTRL2

        // Area TOC at LSN 520 with area.copyright at offset 0x100
        uint8_t* at = base + 520 * SacdSectorSize;
        std::memcpy(at, "TWOCHTOC", 8);
        at[8] = 1;
        at[9] = 0x14;
        writeBe16(at + 10, 4);
        at[20] = 4;
        at[21] = 3;
        at[32] = 2;
        at[69] = 3; // 3 tracks
        writeBe32(at + 72, 540);
        writeBe32(at + 76, 542);
        writeBe16(at + 146, 0x100);
        const char areaCopy[] = "Area Copyright Fallback";
        std::memcpy(at + 0x100, areaCopy, sizeof(areaCopy));

        // SACDTTxt:
        //   Track 0: extraMessage only
        //   Track 1: distinct message + extraMessage -> joined with "\n"
        //   Track 2: identical message + extraMessage -> deduplicated
        uint8_t* ttxt = at + 1 * SacdSectorSize;
        std::memcpy(ttxt, "SACDTTxt", 8);
        auto writeItem = [](uint8_t* dst, size_t& off, uint8_t type, const char* text) {
            dst[off++] = type;
            dst[off++] = 0x00;
            const size_t len = std::strlen(text) + 1;
            std::memcpy(dst + off, text, len);
            off += len;
        };

        size_t off = 0x100;
        writeBe16(ttxt + 8 + 0, static_cast<uint16_t>(off));
        ttxt[off] = 1;
        off += 4;
        writeItem(ttxt, off, 0x07, "Extra only");

        writeBe16(ttxt + 8 + 2, static_cast<uint16_t>(off));
        ttxt[off] = 2;
        off += 4;
        writeItem(ttxt, off, 0x06, "Main msg");
        writeItem(ttxt, off, 0x07, "Extra msg");

        writeBe16(ttxt + 8 + 4, static_cast<uint16_t>(off));
        ttxt[off] = 2;
        off += 4;
        writeItem(ttxt, off, 0x06, "Same msg");
        writeItem(ttxt, off, 0x07, "Same msg");

        uint8_t* trl1 = at + 2 * SacdSectorSize;
        std::memcpy(trl1, "SACDTRL1", 8);
        for(int i = 0; i < 3; ++i) {
            writeBe32(trl1 + 8 + i * 4, static_cast<uint32_t>(540 + i));
            writeBe32(trl1 + 8 + 255 * 4 + i * 4, 1);
        }

        uint8_t* trl2 = at + 3 * SacdSectorSize;
        std::memcpy(trl2, "SACDTRL2", 8);
        for(int i = 0; i < 3; ++i) {
            trl2[8 + i * 4 + 2]           = static_cast<uint8_t>(i * 10);
            trl2[8 + 255 * 4 + i * 4 + 2] = 10;
        }

        QBuffer buf(&img);
        check(buf.open(QIODevice::ReadOnly), QStringLiteral("open metadata fallback QBuffer"));

        SacdReader rd;
        AudioSource src{QStringLiteral("metadata_fallback.iso"), &buf};
        check(rd.init(src), QStringLiteral("init metadata fallback reader"));

        Track mt0(QStringLiteral("metadata_fallback.iso"), 0);
        check(rd.readTrack(src, mt0), QStringLiteral("readTrack metadata fallback track 0"));
        check(mt0.extraTag(QStringLiteral("COPYRIGHT")) == QStringList{QStringLiteral("Area Copyright Fallback")},
              QStringLiteral("area.copyright used as third COPYRIGHT fallback"));
        check(mt0.comment() == QStringLiteral("Extra only"),
              QStringLiteral("extraMessage used when message is empty, got '%1'").arg(mt0.comment()));

        Track mt1(QStringLiteral("metadata_fallback.iso"), 1);
        check(rd.readTrack(src, mt1), QStringLiteral("readTrack metadata fallback track 1"));
        check(mt1.comment() == QStringLiteral("Main msg\nExtra msg"),
              QStringLiteral("distinct message + extraMessage joined with newline, got '%1'").arg(mt1.comment()));

        Track mt2(QStringLiteral("metadata_fallback.iso"), 2);
        check(rd.readTrack(src, mt2), QStringLiteral("readTrack metadata fallback track 2"));
        check(mt2.comment() == QStringLiteral("Same msg"),
              QStringLiteral("identical message + extraMessage not duplicated, got '%1'").arg(mt2.comment()));
    }

    // 14. Ultrasonic LPF (Off vs 50 kHz / 30 kHz at 176.4 kHz and 352.8 kHz):
    //     settings validation, audible passband preservation, ultrasonic DSD noise attenuation,
    //     seek accuracy, and NoSeeking full-track frame count.
    {
        resetSettings();
        FySettings s;
        check(sacdUltrasonicLpfHz() == 0, QStringLiteral("default sacdUltrasonicLpfHz == 0"));
        for(const int hz : SupportedSacdUltrasonicLpfs) {
            s.setValue(QLatin1String{SettingSacdUltrasonicLpf}, hz);
            check(sacdUltrasonicLpfHz() == hz, QStringLiteral("sacdUltrasonicLpfHz accepts %1").arg(hz));
        }
        s.setValue(QLatin1String{SettingSacdUltrasonicLpf}, 45000);
        check(sacdUltrasonicLpfHz() == 0, QStringLiteral("sacdUltrasonicLpfHz rejects unsupported value"));

        struct LpfCase
        {
            int rate;
            std::vector<double> ultraFreqs;
        };
        const std::vector<LpfCase> lpfCases = {
            {176400, {62000.0, 66000.0, 70000.0, 74000.0, 78000.0, 82000.0}},
            {352800, {70000.0, 85000.0, 100000.0, 115000.0, 130000.0, 150000.0}},
        };

        for(const auto& lc : lpfCases) {
            resetSettings();
            s.setValue(QLatin1String{SettingSacdPcmRate}, lc.rate);
            const size_t skip             = static_cast<size_t>(lc.rate / 20); // skip first 50 ms
            const uint64_t expectedFrames = (static_cast<uint64_t>(lc.rate) * 30ULL) / SacdFrameRate; // 0.4 s

            const auto offRes = decodeAll(f, 0, -1, AudioDecoder::NoSeeking);
            check(offRes.valid && allFinite(offRes.pcm), QStringLiteral("LPF Off @%1 finite").arg(lc.rate));
            const double off1k    = goertzel(offRes.pcm, 0, 2, 1000.0, lc.rate, skip);
            const double off2k    = goertzel(offRes.pcm, 1, 2, 2000.0, lc.rate, skip);
            const double offUltra = bandEnergyRms(offRes.pcm, 0, 2, lc.ultraFreqs, lc.rate, skip);
            // Wideband DSD noise in a ~2.8 Hz Goertzel bin is ~1e-4 at 176.4 kHz and higher at 352.8 kHz.
            check(offUltra > 2e-5, QStringLiteral("LPF Off @%1 has measurable ultrasonic DSD noise (%2)")
                                       .arg(lc.rate)
                                       .arg(offUltra));

            const std::vector<double> midUltra = {40000.0, 44000.0, 48000.0};
            const double offMidUltra           = bandEnergyRms(offRes.pcm, 0, 2, midUltra, lc.rate, skip);

            for(const int lpfHz : {50000, 30000}) {
                s.setValue(QLatin1String{SettingSacdUltrasonicLpf}, lpfHz);
                const auto lpfRes = decodeAll(f, 0, -1, AudioDecoder::NoSeeking);
                check(lpfRes.valid && lpfRes.monotonic && allFinite(lpfRes.pcm),
                      QStringLiteral("LPF %1Hz @%2 valid & finite").arg(lpfHz).arg(lc.rate));

                const uint64_t outFrames = lpfRes.pcm.size() / 2;
                check(std::abs(static_cast<int64_t>(outFrames) - static_cast<int64_t>(expectedFrames)) <= 128,
                      QStringLiteral("LPF %1Hz @%2 NoSeeking frame count %3 vs expected %4")
                          .arg(lpfHz)
                          .arg(lc.rate)
                          .arg(outFrames)
                          .arg(expectedFrames));

                const double g1k      = goertzel(lpfRes.pcm, 0, 2, 1000.0, lc.rate, skip);
                const double g2k      = goertzel(lpfRes.pcm, 1, 2, 2000.0, lc.rate, skip);
                const double diff1kDb = 20.0 * std::log10(std::max(g1k, 1e-12) / std::max(off1k, 1e-12));
                const double diff2kDb = 20.0 * std::log10(std::max(g2k, 1e-12) / std::max(off2k, 1e-12));
                check(std::abs(diff1kDb) < 0.5 && std::abs(diff2kDb) < 0.5,
                      QStringLiteral("LPF %1Hz @%2 passband intact (1kHz %3 dB, 2kHz %4 dB)")
                          .arg(lpfHz)
                          .arg(lc.rate)
                          .arg(diff1kDb, 0, 'f', 3)
                          .arg(diff2kDb, 0, 'f', 3));

                const double lpfUltra = bandEnergyRms(lpfRes.pcm, 0, 2, lc.ultraFreqs, lc.rate, skip);
                const double attenDb  = 20.0 * std::log10(std::max(offUltra, 1e-12) / std::max(lpfUltra, 1e-12));
                check(attenDb > 20.0, QStringLiteral("LPF %1Hz @%2 ultrasonic attenuation %3 dB (off=%4 lpf=%5)")
                                          .arg(lpfHz)
                                          .arg(lc.rate)
                                          .arg(attenDb, 0, 'f', 1)
                                          .arg(offUltra)
                                          .arg(lpfUltra));

                if(lpfHz == 30000) {
                    const double lpfMid  = bandEnergyRms(lpfRes.pcm, 0, 2, midUltra, lc.rate, skip);
                    const double midAtten = 20.0 * std::log10(std::max(offMidUltra, 1e-12) / std::max(lpfMid, 1e-12));
                    check(midAtten > 15.0,
                          QStringLiteral("LPF 30kHz @%1 40-48kHz attenuation %2 dB").arg(lc.rate).arg(midAtten, 0, 'f', 1));
                }

                // Seek accuracy with LPF enabled
                const auto seekRes = decodeAll(f, 0, 200);
                check(seekRes.valid && seekRes.firstStart == 200 && seekRes.monotonic && allFinite(seekRes.pcm),
                      QStringLiteral("LPF %1Hz @%2 seek 200ms valid & monotonic").arg(lpfHz).arg(lc.rate));
                const double seek1k = goertzel(seekRes.pcm, 0, 2, 1000.0, lc.rate, skip / 2);
                check(seek1k > 0.44 && seek1k < 0.56,
                      QStringLiteral("LPF %1Hz @%2 seek 200ms 1kHz tone got %3").arg(lpfHz).arg(lc.rate).arg(seek1k));
            }
        }
    }

    // 15. SampleFormat::F64 (OutputFloat64=true) across 88.2 / 176.4 / 352.8 kHz, LPF, gain, LFE, and overloads
    {
        resetSettings();
        FySettings s;
        check(!sacdOutputFloat64(), QStringLiteral("default sacdOutputFloat64 == false"));

        for(const int rate : {88200, 176400, 352800}) {
            resetSettings();
            s.setValue(QLatin1String{SettingSacdPcmRate}, rate);
            const auto f32 = decodeAll(f, 0);

            s.setValue(QLatin1String{SettingSacdFloat64}, true);
            check(sacdOutputFloat64(), QStringLiteral("sacdOutputFloat64 == true"));
            const auto f64 = decodeAll(f, 0);

            check(f64.valid && f64.monotonic && f64.format.sampleFormat() == SampleFormat::F64
                      && f64.format.bytesPerSample() == 8,
                  QStringLiteral("F64 @%1 format & monotonic").arg(rate));
            check(allFinite(f64.pcm64) && f64.pcm64.size() == f32.pcm.size(),
                  QStringLiteral("F64 @%1 finite & sample count matches F32 (%2 vs %3)")
                      .arg(rate)
                      .arg(f64.pcm64.size())
                      .arg(f32.pcm.size()));

            double maxDiff = 0.0;
            const size_t n = std::min(f64.pcm64.size(), f32.pcm.size());
            for(size_t i = 0; i < n; ++i) {
                maxDiff = std::max(maxDiff, std::abs(f64.pcm64[i] - static_cast<double>(f32.pcm[i])));
            }
            check(maxDiff < 1e-4, QStringLiteral("F64 @%1 matches F32 closely (maxDiff=%2)").arg(rate).arg(maxDiff));
        }

        // F64 with Ultrasonic LPF enabled at 352.8 kHz
        resetSettings();
        s.setValue(QLatin1String{SettingSacdPcmRate}, 352800);
        s.setValue(QLatin1String{SettingSacdUltrasonicLpf}, 30000);
        const auto f32Lpf = decodeAll(f, 0);
        s.setValue(QLatin1String{SettingSacdFloat64}, true);
        const auto f64Lpf = decodeAll(f, 0);
        check(f64Lpf.valid && f64Lpf.format.sampleFormat() == SampleFormat::F64 && allFinite(f64Lpf.pcm64)
                  && f64Lpf.pcm64.size() == f32Lpf.pcm.size(),
              QStringLiteral("F64 + 30kHz LPF @352.8kHz valid & matches F32 size"));
        const double g64Lpf = goertzel(f64Lpf.pcm64, 0, 2, 1000.0, 352800.0, 352800 / 20);
        check(g64Lpf > 0.44 && g64Lpf < 0.56, QStringLiteral("F64 + 30kHz LPF 1kHz tone got %1").arg(g64Lpf));

        // F64 + manual gain (+6 dB)
        resetSettings();
        s.setValue(QLatin1String{SettingSacdFloat64}, true);
        s.setValue(QLatin1String{SettingSacdGainDb}, 6.0);
        const auto f64Boost = decodeAll(f, 0);
        const double gBoost = goertzel(f64Boost.pcm64, 0, 2, 1000.0, f64Boost.rate, 2000);
        check(f64Boost.valid && f64Boost.format.sampleFormat() == SampleFormat::F64 && gBoost > 0.90 && gBoost < 1.06,
              QStringLiteral("F64 +6dB gain got %1").arg(gBoost));

        // F64 + LFE adjust (-10 dB on 3.1 ISO)
        if(!layout31Path.isEmpty()) {
            resetSettings();
            s.setValue(QLatin1String{SettingSacdFloat64}, true);
            s.setValue(QLatin1String{SettingSacdLfeDb}, -10.0);
            QFile f31(layout31Path);
            check(f31.open(QIODevice::ReadOnly), QStringLiteral("F64 open 3.1 ISO"));
            const auto rLfe   = decodeAll(f31, 0);
            const double gFl  = goertzel(rLfe.pcm64, 0, 4, 500.0, rLfe.rate, 2000);
            const double gLfe = goertzel(rLfe.pcm64, 3, 4, 2000.0, rLfe.rate, 2000);
            check(rLfe.valid && rLfe.format.sampleFormat() == SampleFormat::F64 && gFl > 0.44 && gFl < 0.56
                      && gLfe > 0.13 && gLfe < 0.19,
                  QStringLiteral("F64 3.1 LFE -10dB FL=%1 LFE=%2").arg(gFl).arg(gLfe));
        }

        // F64 overload warning detection via takeWarnings()
        resetSettings();
        s.setValue(QLatin1String{SettingSacdFloat64}, true);
        s.setValue(QLatin1String{SettingSacdGainDb}, 24.0);
        s.setValue(QLatin1String{SettingSacdLogOverloads}, true);
        SacdDecoder dec;
        AudioSource src{f.fileName(), &f};
        Track t(f.fileName(), 0);
        f.seek(0);
        const auto fmt = dec.init(src, t, {});
        check(fmt.has_value() && fmt->sampleFormat() == SampleFormat::F64, QStringLiteral("F64 overload init"));
        while(dec.readAudio(16384).status == AudioDecoder::ReadStatus::DecodedAudio) { }
        const QStringList warnings = dec.takeWarnings();
        check(!warnings.isEmpty() && warnings.size() <= 16
                  && warnings.first().contains(QStringLiteral("overload"), Qt::CaseInsensitive),
              QStringLiteral("F64 takeWarnings returns rate-limited overload warnings (got %1)").arg(warnings.size()));
        dec.stop();
    }

    // 16. SettingSacdTextLanguage parsing, 3-letter locale rejection, and SacdReader language selection
    {
        resetSettings();
        FySettings s;
        check(sacdTextLanguage().isEmpty() && resolvedSacdTextLanguage().isEmpty(),
              QStringLiteral("default sacdTextLanguage is empty"));

        s.setValue(QLatin1String{SettingSacdTextLanguage}, QStringLiteral("auto"));
        check(sacdTextLanguage() == QLatin1String("auto"), QStringLiteral("sacdTextLanguage accepts 'auto'"));
        const QString resolvedAuto = resolvedSacdTextLanguage();
        check(resolvedAuto.isEmpty() || detail::isIso639_1(resolvedAuto),
              QStringLiteral("resolvedSacdTextLanguage('auto') returns empty or valid ISO 639-1"));

        // Verify locale subtag parsing rejects 3-letter ISO 639-2 codes instead of truncating to 2 chars.
        check(detail::iso639_1FromLocaleName(QStringLiteral("en_US")) == QLatin1String("en"),
              QStringLiteral("iso639_1FromLocaleName('en_US') == 'en'"));
        check(detail::iso639_1FromLocaleName(QStringLiteral("DE_DE")) == QLatin1String("de"),
              QStringLiteral("iso639_1FromLocaleName('DE_DE') == 'de'"));
        check(detail::iso639_1FromLocaleName(QStringLiteral("C")).isEmpty(),
              QStringLiteral("iso639_1FromLocaleName('C') is empty"));
        check(detail::iso639_1FromLocaleName(QStringLiteral("fil_PH")).isEmpty(),
              QStringLiteral("iso639_1FromLocaleName('fil_PH') rejects 3-letter code"));
        check(detail::iso639_1FromLocaleName(QStringLiteral("ast_ES")).isEmpty(),
              QStringLiteral("iso639_1FromLocaleName('ast_ES') rejects 3-letter code"));

        s.setValue(QLatin1String{SettingSacdTextLanguage}, QStringLiteral(" DE "));
        check(sacdTextLanguage() == QLatin1String("de") && resolvedSacdTextLanguage() == QLatin1String("de"),
              QStringLiteral("sacdTextLanguage normalizes ' DE ' -> 'de'"));

        for(const QString& bad : {QStringLiteral("english"), QStringLiteral("12"), QStringLiteral("fil")}) {
            s.setValue(QLatin1String{SettingSacdTextLanguage}, bad);
            check(sacdTextLanguage().isEmpty() && resolvedSacdTextLanguage().isEmpty(),
                  QStringLiteral("sacdTextLanguage rejects invalid value '%1'").arg(bad));
        }

        if(!multisectorPath.isEmpty()) {
            QFile fm(multisectorPath);
            check(fm.open(QIODevice::ReadOnly), QStringLiteral("open multisector ISO for language test"));
            AudioSource src{fm.fileName(), &fm};

            auto readFirstTitle = [&](const QString& langSetting) -> QString {
                s.setValue(QLatin1String{SettingSacdTextLanguage}, langSetting);
                fm.seek(0);
                SacdReader rd;
                if(!rd.init(src)) {
                    return {};
                }
                Track t(fm.fileName(), 0);
                return rd.readTrack(src, t) ? t.title() : QString{};
            };

            check(readFirstTitle(QString{}) == QLatin1String("Alpha tone"),
                  QStringLiteral("SacdReader default text language selects channel 1"));
            check(readFirstTitle(QStringLiteral("DE")) == QLatin1String("Alt Alpha tone"),
                  QStringLiteral("SacdReader honors SettingSacdTextLanguage='DE'"));
            check(readFirstTitle(QStringLiteral("fr")) == QLatin1String("Alpha tone"),
                  QStringLiteral("SacdReader falls back to channel 1 for unmatched language"));
        }
    }

    resetSettings();

    if(errors == 0) {
        qInfo() << "ALL BACKEND TESTS PASSED";
    }
    return errors;
}
