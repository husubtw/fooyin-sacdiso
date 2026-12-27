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
 */

#pragma once

#include <core/coresettings.h>

#include <QLocale>
#include <QString>

#include <algorithm>
#include <array>

namespace Fooyin::SacdIso {
//! Which SACD audio areas are added to the library when an ISO is scanned.
enum class AreaSelection : int
{
    Both = 0,
    StereoOnly,
    MultichannelOnly,
};

constexpr auto SettingAreaSelection     = "SacdIso/AreaSelection";
constexpr auto SettingSacdPcmRate       = "SacdIso/SacdPcmRate";
constexpr auto SettingSacdUltrasonicLpf = "SacdIso/UltrasonicLpfHz";
constexpr auto SettingSacdFloat64       = "SacdIso/OutputFloat64";
constexpr auto SettingSacdGainDb        = "SacdIso/SacdGainDb";
constexpr auto SettingSacdGainWithRg    = "SacdIso/GainWithReplayGain";
constexpr auto SettingSacdLfeDb         = "SacdIso/LfeDb";
constexpr auto SettingSacdLogOverloads  = "SacdIso/LogOverloads";
constexpr auto SettingSacdEditedMaster  = "SacdIso/EditedMaster";
constexpr auto SettingSacdTextLanguage  = "SacdIso/TextLanguage";
constexpr auto SettingEditableTags      = "SacdIso/EditableTags";
constexpr auto SettingStoreTagsWithIso  = "SacdIso/StoreTagsWithIso";
constexpr auto SettingLinkedTags        = "SacdIso/LinkedTags";

constexpr int DefaultSacdPcmRate = 176400;
constexpr std::array<int, 8> SupportedSacdPcmRates
    = {44100, 48000, 88200, 96000, 176400, 192000, 352800, 384000};
constexpr int DefaultSacdUltrasonicLpf = 0;
constexpr std::array<int, 4> SupportedSacdUltrasonicLpfs = {0, 30000, 40000, 50000};

inline AreaSelection areaSelection()
{
    const FySettings settings;
    const int value = settings.value(QLatin1String{SettingAreaSelection}, static_cast<int>(AreaSelection::Both)).toInt();
    return static_cast<AreaSelection>(std::clamp(value, 0, 2));
}

//! PCM rate SACD (DSD) audio is converted to: 44.1k .. 384k Hz.
inline int sacdPcmRate()
{
    const FySettings settings;
    const int rate = settings.value(QLatin1String{SettingSacdPcmRate}, DefaultSacdPcmRate).toInt();
    if(std::find(SupportedSacdPcmRates.begin(), SupportedSacdPcmRates.end(), rate) != SupportedSacdPcmRates.end()) {
        return rate;
    }
    return DefaultSacdPcmRate;
}

//! Ultrasonic low-pass filter cutoff in Hz: 0 (Off), 30000, 40000, or 50000.
inline int sacdUltrasonicLpfHz()
{
    const FySettings settings;
    const int hz = settings.value(QLatin1String{SettingSacdUltrasonicLpf}, DefaultSacdUltrasonicLpf).toInt();
    if(std::find(SupportedSacdUltrasonicLpfs.begin(), SupportedSacdUltrasonicLpfs.end(), hz)
       != SupportedSacdUltrasonicLpfs.end()) {
        return hz;
    }
    return DefaultSacdUltrasonicLpf;
}

//! Whether to output 64-bit float PCM (SampleFormat::F64) instead of 32-bit float (SampleFormat::F32).
inline bool sacdOutputFloat64()
{
    const FySettings settings;
    return settings.value(QLatin1String{SettingSacdFloat64}, false).toBool();
}

//! Gain (dB) applied to SACD PCM output (-24.0 .. +24.0 dB).
inline double sacdGainDb()
{
    const FySettings settings;
    return std::clamp(settings.value(QLatin1String{SettingSacdGainDb}, 0.0).toDouble(), -24.0, 24.0);
}

//! When false (default), manual SacdGainDb is bypassed if the track already has ReplayGain info.
inline bool sacdGainWithRg()
{
    const FySettings settings;
    return settings.value(QLatin1String{SettingSacdGainWithRg}, false).toBool();
}

//! LFE channel adjustment in dB: -10.0, 0.0 (default), or +10.0.
inline double sacdLfeDb()
{
    const FySettings settings;
    const double value = settings.value(QLatin1String{SettingSacdLfeDb}, 0.0).toDouble();
    if(value <= -5.0) {
        return -10.0;
    }
    if(value >= 5.0) {
        return 10.0;
    }
    return 0.0;
}

//! Whether to emit rate-limited warnings when PCM output exceeds +/-1.0 full scale.
inline bool sacdLogOverloads()
{
    const FySettings settings;
    return settings.value(QLatin1String{SettingSacdLogOverloads}, false).toBool();
}

//! Edited Master Playback: include Track 1 pregap, inter-track pauses, and area outro.
inline bool sacdEditedMaster()
{
    const FySettings settings;
    return settings.value(QLatin1String{SettingSacdEditedMaster}, false).toBool();
}

namespace detail {
inline bool isIso639_1(const QString& code)
{
    return code.size() == 2 && code[0] >= QLatin1Char{'a'} && code[0] <= QLatin1Char{'z'}
        && code[1] >= QLatin1Char{'a'} && code[1] <= QLatin1Char{'z'};
}
inline QString iso639_1FromLocaleName(const QString& localeName)
{
    const QString lang = localeName.section(QLatin1Char{'_'}, 0, 0).trimmed().toLower();
    return isIso639_1(lang) ? lang : QString{};
}
} // namespace detail

//! Preferred Scarletbook text language: "" (disc default / channel 1), "auto" (system locale), or 2-letter ISO 639-1.
inline QString sacdTextLanguage()
{
    const FySettings settings;
    const QString lang = settings.value(QLatin1String{SettingSacdTextLanguage}).toString().trimmed().toLower();
    if(lang.isEmpty() || lang == QLatin1String{"auto"} || detail::isIso639_1(lang)) {
        return lang;
    }
    return {};
}

//! Resolves sacdTextLanguage() to "" (disc default) or a lowercase 2-letter ISO 639-1 code.
inline QString resolvedSacdTextLanguage()
{
    const QString lang = sacdTextLanguage();
    if(lang == QLatin1String{"auto"}) {
        return detail::iso639_1FromLocaleName(QLocale::system().name());
    }
    return lang;
}

//! Whether external XML metabase reading/writing is enabled (foo_input_sacd compatible).
inline bool sacdEditableTags()
{
    const FySettings settings;
    return settings.value(QLatin1String{SettingEditableTags}, true).toBool();
}

//! Whether to store the metabase XML next to the .iso instead of in the fooyin data directory.
inline bool sacdStoreTagsWithIso()
{
    const FySettings settings;
    return settings.value(QLatin1String{SettingStoreTagsWithIso}, false).toBool();
}

//! Whether to synchronize tags between stereo and multichannel areas when track counts match.
inline bool sacdLinkedTags()
{
    const FySettings settings;
    return settings.value(QLatin1String{SettingLinkedTags}, true).toBool();
}
} // namespace Fooyin::SacdIso
