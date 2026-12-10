// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright © 2026, fooyin contributors

#include "sacdinput.h"
#include "sacdisosettings.h"

#include <QCoreApplication>
#include <QDebug>
#include <QFile>
#include <QTemporaryDir>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

using namespace Fooyin;
using namespace Fooyin::SacdIso;

namespace {
double goertzel(const std::vector<float>& x, int ch, int channels, double freq, double rate, size_t skip)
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
        const double v  = x[i * uC + uCh];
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

struct Result
{
    std::vector<float> pcm;
    AudioFormat format;
    uint64_t firstStart{0};
    bool monotonic{true};
    uint64_t lastEnd{0};
    int channels{0};
    int rate{0};
    bool valid{false};
};

Result decodeAll(QFile& f, const Track& track, int64_t seekMs = -1)
{
    Result r;
    SacdDecoder dec;
    AudioSource src;
    src.filepath = f.fileName();
    src.device   = &f;
    f.seek(0);
    auto fmt = dec.init(src, track, {});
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
        prevEnd      = b.endTime();
        r.lastEnd    = prevEnd;
        const auto* p = reinterpret_cast<const float*>(b.data());
        r.pcm.insert(r.pcm.end(), p, p + b.sampleCount());
    }
    dec.stop();
    return r;
}

Result decodeAll(QFile& f, int subsong, int64_t seekMs = -1)
{
    Track t(f.fileName(), subsong);
    return decodeAll(f, t, seekMs);
}

void resetSettings()
{
    FySettings s;
    s.setValue(QLatin1String{SettingAreaSelection}, static_cast<int>(AreaSelection::Both));
    s.setValue(QLatin1String{SettingSacdPcmRate}, DefaultSacdPcmRate);
    s.setValue(QLatin1String{SettingSacdGainDb}, 0.0);
    s.setValue(QLatin1String{SettingSacdGainWithRg}, false);
    s.setValue(QLatin1String{SettingSacdLfeDb}, 0.0);
    s.setValue(QLatin1String{SettingSacdLogOverloads}, false);
    s.setValue(QLatin1String{SettingSacdEditedMaster}, false);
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
                      "[--layout-51 <iso>] [--stereo-only <iso>] [--multi-only <iso>] [--emaster <iso>]";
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

        // Overload logging enabled with +12 dB gain (amplitude ~2.0 > 1.0) must not crash
        s.setValue(QLatin1String{SettingSacdGainDb}, 12.0);
        s.setValue(QLatin1String{SettingSacdLogOverloads}, true);
        const auto hot = decodeAll(f, 0);
        check(hot.valid && !hot.pcm.empty(), QStringLiteral("Overload logging completes cleanly"));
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
        check(rd.readTrack(src, tEmaster), QStringLiteral("EMaster readTrack"));
        check(tEmaster.duration() >= 600,
              QStringLiteral("EMaster readTrack duration includes pregap+pause (%1 ms)").arg(tEmaster.duration()));
    }

    if(errors == 0) {
        qInfo() << "ALL BACKEND TESTS PASSED";
    }
    return errors;
}
