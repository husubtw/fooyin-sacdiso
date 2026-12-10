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
 * XML metabase schema and behavior are compatible with foo_input_sacd
 * (Copyright (c) 2011-2025 Maxim V. Anisiutkin; LGPL-2.1-or-later).
 */

#pragma once

#include "sacdimage.h"

#include <core/engine/audioinput.h>
#include <core/track.h>

#include <QByteArray>
#include <QString>

namespace Fooyin::SacdIso {
struct SacdMetabaseOptions
{
    bool storeTagsWithIso{false};
    bool linkedTags{true};
    QString metabaseDirOverride;
};

class SacdMetabase
{
public:
    SacdMetabase(const SacdDisc& disc, QString isoFilePath, SacdMetabaseOptions options = {});

    [[nodiscard]] static int linkedXmlTrackId(const SacdDisc& disc, int xmlTrackId);

    [[nodiscard]] QString profileXmlFilePath() const;
    [[nodiscard]] QString xmlFilePath() const;

    bool readTrack(Track& track) const;
    [[nodiscard]] QByteArray readCover(Track::Cover cover) const;
    bool writeTrack(const Track& track, AudioReader::WriteOptions options) const;
    bool writeCovers(const TrackCovers& covers) const;

private:
    [[nodiscard]] QString resolvePathWithMigration(bool forWrite) const;

    const SacdDisc& m_disc;
    QString m_isoFilePath;
    SacdMetabaseOptions m_options;
};
} // namespace Fooyin::SacdIso
