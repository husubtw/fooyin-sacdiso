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
 * Clean-room Qt6 XML metabase implementation compatible with the XML schema,
 * album art IDs, tag-linking rules, and sidecar migration semantics of
 * foo_input_sacd (sacd_metabase.cpp / sacd_albumart.cpp, Copyright (c)
 * 2011-2025 Maxim V. Anisiutkin; LGPL-2.1-or-later).
 */

#include "sacdmetabase.h"

#include <utils/fypaths.h>

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QSaveFile>
#include <QStandardPaths>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

Q_LOGGING_CATEGORY(SACD_MB, "fy.sacdiso.metabase")

using namespace Qt::StringLiterals;

namespace Fooyin::SacdIso {
namespace {
constexpr auto MetabaseDirName = "sacd_metabase";
constexpr auto MetabaseType    = "SACD";
constexpr auto MetabaseVersion = "1.2";

struct TagEntry
{
    QString name;
    QString value;
};

struct TrackRecord
{
    std::vector<TagEntry> meta;
    std::vector<TagEntry> replayGain;

    [[nodiscard]] bool isEmpty() const
    {
        return meta.empty() && replayGain.empty();
    }
};

struct MetabaseDoc
{
    bool storeMatched{false};
    bool hasForeignStore{false};
    std::map<int, TrackRecord> tracks;
    std::map<int, QString> albumArtBase64;
};

QString defaultMetabaseDir()
{
    const QString base = Utils::isPortable() ? QCoreApplication::applicationDirPath() + u"/data"_s
                                             : QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    return QDir::cleanPath(base + u'/' + QLatin1StringView{MetabaseDirName});
}

int xmlTrackIdForSubsong(int subsong)
{
    return subsong >= 0 ? subsong + 1 : 0;
}

int albumArtIdForCover(Track::Cover cover)
{
    switch(cover) {
        case Track::Cover::Other:
            return 0;
        case Track::Cover::Front:
            return 3;
        case Track::Cover::Back:
            return 4;
        case Track::Cover::Artist:
            return 8;
    }
    return 0;
}

// Normalize non-existent paths consistently by canonicalizing the deepest existing ancestor.
QString normalizeLockKey(const QString& path)
{
    const QString abs = QDir::cleanPath(QFileInfo{path}.absoluteFilePath());
    if(abs.isEmpty()) {
        return {};
    }

    QString probe = abs;
    QStringList tail;
    while(!probe.isEmpty()) {
        const QString canonical = QFileInfo{probe}.canonicalFilePath();
        if(!canonical.isEmpty()) {
            if(tail.isEmpty()) {
                return QDir::cleanPath(canonical);
            }
            std::reverse(tail.begin(), tail.end());
            return QDir::cleanPath(canonical + u'/' + tail.join(u'/'));
        }
        const QFileInfo fi{probe};
        const QString parent = QDir::cleanPath(fi.path());
        const QString name   = fi.fileName();
        if(parent == probe || name.isEmpty()) {
            break;
        }
        tail.push_back(name);
        probe = parent;
    }

    return abs;
}

struct PathLock
{
    // Declaration order ensures `lock` unlocks before `mutex` is released.
    std::shared_ptr<std::mutex> mutex;
    std::unique_lock<std::mutex> lock;
};

PathLock lockPath(const QString& path)
{
    static std::mutex tableMutex;
    static std::map<QString, std::weak_ptr<std::mutex>> table;

    const QString key = normalizeLockKey(path);
    std::shared_ptr<std::mutex> mtx;
    {
        std::lock_guard guard{tableMutex};
        auto& weak = table[key];
        mtx        = weak.lock();
        if(!mtx) {
            mtx  = std::make_shared<std::mutex>();
            weak = mtx;
            if(table.size() > 64) {
                std::erase_if(table, [](const auto& kv) { return kv.second.expired(); });
            }
        }
    }

    std::unique_lock lock{*mtx};
    return {.mutex = std::move(mtx), .lock = std::move(lock)};
}

QString decodeXmlNewlines(QString value)
{
    value.replace(u"&#13;"_s, u"\r"_s);
    value.replace(u"&#10;"_s, u"\n"_s);
    return value;
}

QStringList splitMultiValue(const QString& raw)
{
    QStringList result;
    const QStringList parts = raw.split(u';');
    for(QString part : parts) {
        while(part.startsWith(u' ')) {
            part.remove(0, 1);
        }
        if(!part.isEmpty()) {
            result.append(std::move(part));
        }
    }
    return result;
}

QString joinMultiValue(const QStringList& values)
{
    QStringList nonEmpty;
    nonEmpty.reserve(values.size());
    for(const QString& v : values) {
        if(!v.isEmpty()) {
            nonEmpty.append(v);
        }
    }
    return nonEmpty.join(u';');
}

bool isDerivedReadOnlyTag(const QString& name)
{
    return name.compare(u"SACD_AREA"_s, Qt::CaseInsensitive) == 0;
}

bool isLinkableTag(const QString& name)
{
    return name.compare(u"dynamic range"_s, Qt::CaseInsensitive) != 0
        && name.compare(u"album dynamic range"_s, Qt::CaseInsensitive) != 0;
}

bool isRatingMetaName(const QString& name)
{
    return name.compare(u"rating"_s, Qt::CaseInsensitive) == 0
        || name.compare(u"fmps_rating"_s, Qt::CaseInsensitive) == 0;
}

bool isPlaycountMetaName(const QString& name)
{
    return name.compare(u"playcount"_s, Qt::CaseInsensitive) == 0
        || name.compare(u"fmps_playcount"_s, Qt::CaseInsensitive) == 0;
}

bool isReservedStandardMetaName(const QString& name)
{
    const QString lower = name.toLower();
    return lower == "title"_L1 || lower == "artist"_L1 || lower == "album"_L1 || lower == "album artist"_L1
        || lower == "albumartist"_L1 || lower == "tracknumber"_L1 || lower == "totaltracks"_L1
        || lower == "discnumber"_L1 || lower == "totaldiscs"_L1 || lower == "date"_L1 || lower == "genre"_L1
        || lower == "composer"_L1 || lower == "performer"_L1 || lower == "comment"_L1 || isRatingMetaName(lower)
        || isPlaycountMetaName(lower) || lower.startsWith("replaygain_"_L1);
}

QString formatRgGain(float gain)
{
    const float cleaned = (std::abs(gain) < 0.005F) ? 0.0F : gain;
    return QString::number(cleaned, 'f', 2) + u" dB"_s;
}

QString formatRgPeak(float peak)
{
    return QString::number(peak, 'f', 6);
}

std::optional<float> parseRgGain(QString value)
{
    value = value.trimmed();
    if(value.endsWith("db"_L1, Qt::CaseInsensitive)) {
        value.chop(2);
        value = value.trimmed();
    }
    bool ok{false};
    const float parsed = value.toFloat(&ok);
    if(!ok || !std::isfinite(parsed)) {
        return std::nullopt;
    }
    return parsed;
}

std::optional<float> parseRgPeak(const QString& value)
{
    bool ok{false};
    const float parsed = value.trimmed().toFloat(&ok);
    if(!ok || !std::isfinite(parsed) || parsed < 0.0F) {
        return std::nullopt;
    }
    return parsed;
}

std::optional<float> parseRatingValue(const QString& value)
{
    bool ok{false};
    const float parsed = value.trimmed().toFloat(&ok);
    if(!ok || !std::isfinite(parsed) || parsed <= 0.0F) {
        return std::nullopt;
    }
    if(parsed <= 1.0F) {
        return parsed;
    }
    if(parsed <= 5.0F) {
        return parsed / 5.0F;
    }
    if(parsed <= 10.0F) {
        return parsed / 10.0F;
    }
    if(parsed <= 100.0F) {
        return parsed / 100.0F;
    }
    return std::nullopt;
}

void buildReplayGain(const Track& track, std::vector<TagEntry>& out)
{
    if(track.hasTrackGain()) {
        out.push_back({.name = u"replaygain_track_gain"_s, .value = formatRgGain(track.rgTrackGain())});
    }
    if(track.hasTrackPeak()) {
        out.push_back({.name = u"replaygain_track_peak"_s, .value = formatRgPeak(track.rgTrackPeak())});
    }
    if(track.hasAlbumGain()) {
        out.push_back({.name = u"replaygain_album_gain"_s, .value = formatRgGain(track.rgAlbumGain())});
    }
    if(track.hasAlbumPeak()) {
        out.push_back({.name = u"replaygain_album_peak"_s, .value = formatRgPeak(track.rgAlbumPeak())});
    }
}

void eraseMetaMatching(std::vector<TagEntry>& entries, const auto& predicate)
{
    entries.erase(std::remove_if(entries.begin(), entries.end(), predicate), entries.end());
}

bool atomicCopyFile(const QString& srcPath, const QString& dstPath)
{
    QFile src{srcPath};
    if(!src.open(QIODevice::ReadOnly)) {
        return false;
    }

    const QFileInfo dstInfo{dstPath};
    if(!QDir().mkpath(dstInfo.absolutePath())) {
        return false;
    }

    QSaveFile dst{dstPath};
    if(!dst.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }

    const QByteArray payload = src.readAll();
    if(src.error() != QFile::NoError || dst.write(payload) != payload.size()) {
        dst.cancelWriting();
        return false;
    }

    return dst.commit();
}

bool parseXmlFile(const QString& path, const QString& expectedMd5, MetabaseDoc& doc, bool loadTracks, bool loadCovers)
{
    QFile file{path};
    if(!file.exists()) {
        return false;
    }
    if(!file.open(QIODevice::ReadOnly)) {
        qCWarning(SACD_MB) << "Failed to open metabase XML for reading:" << path;
        return false;
    }

    QXmlStreamReader xml{&file};
    bool inRoot{false};
    bool inMatchingStore{false};
    int currentTrackId{0};

    while(!xml.atEnd()) {
        const auto token = xml.readNext();
        if(token == QXmlStreamReader::StartElement) {
            const auto elem = xml.name();
            if(!inRoot) {
                if(elem == "root"_L1) {
                    inRoot = true;
                }
            }
            else if(!inMatchingStore) {
                if(elem == "store"_L1) {
                    const auto attrs   = xml.attributes();
                    const QString id   = attrs.value("id"_L1).toString();
                    const QString type = attrs.value("type"_L1).toString();
                    if(id.compare(expectedMd5, Qt::CaseInsensitive) == 0
                       && type.compare(QLatin1StringView{MetabaseType}, Qt::CaseInsensitive) == 0) {
                        inMatchingStore  = true;
                        doc.storeMatched = true;
                    }
                    else {
                        doc.hasForeignStore = true;
                        xml.skipCurrentElement();
                    }
                }
            }
            else if(currentTrackId == 0) {
                if(elem == "track"_L1) {
                    if(!loadTracks) {
                        xml.skipCurrentElement();
                        continue;
                    }
                    bool ok{false};
                    const int id = xml.attributes().value("id"_L1).toInt(&ok);
                    if(ok && id > 0) {
                        currentTrackId = id;
                        doc.tracks[currentTrackId];
                    }
                }
                else if(elem == "albumart"_L1) {
                    if(!loadCovers) {
                        xml.skipCurrentElement();
                        continue;
                    }
                    bool ok{false};
                    const int id      = xml.attributes().value("id"_L1).toInt(&ok);
                    const QString b64 = xml.readElementText(QXmlStreamReader::IncludeChildElements).trimmed();
                    if(ok && id >= 0 && !b64.isEmpty()) {
                        doc.albumArtBase64[id] = b64;
                    }
                }
            }
            else {
                if(elem == "meta"_L1) {
                    const auto attrs = xml.attributes();
                    if(attrs.hasAttribute("name"_L1) && attrs.hasAttribute("value"_L1)) {
                        doc.tracks[currentTrackId].meta.push_back(
                            {.name  = attrs.value("name"_L1).toString(),
                             .value = decodeXmlNewlines(attrs.value("value"_L1).toString())});
                    }
                }
                else if(elem == "replaygain"_L1) {
                    const auto attrs = xml.attributes();
                    if(attrs.hasAttribute("name"_L1) && attrs.hasAttribute("value"_L1)) {
                        doc.tracks[currentTrackId].replayGain.push_back(
                            {.name  = attrs.value("name"_L1).toString(),
                             .value = attrs.value("value"_L1).toString().trimmed()});
                    }
                }
            }
        }
        else if(token == QXmlStreamReader::EndElement) {
            const auto elem = xml.name();
            if(currentTrackId > 0 && elem == "track"_L1) {
                if(doc.tracks[currentTrackId].isEmpty()) {
                    doc.tracks.erase(currentTrackId);
                }
                currentTrackId = 0;
            }
            else if(inMatchingStore && elem == "store"_L1) {
                inMatchingStore = false;
            }
            else if(inRoot && elem == "root"_L1) {
                inRoot = false;
            }
        }
    }

    if(xml.hasError()) {
        qCWarning(SACD_MB) << "XML parse error in" << path << ":" << xml.errorString();
        return false;
    }

    return true;
}

bool loadDocForWrite(const QString& path, const QString& expectedMd5, MetabaseDoc& doc)
{
    if(!QFileInfo::exists(path)) {
        return true;
    }

    if(!parseXmlFile(path, expectedMd5, doc, true, true)) {
        return false;
    }

    // Refuse to overwrite any existing XML that is unrelated (no matching store) or holds other discs' stores.
    if(!doc.storeMatched || doc.hasForeignStore) {
        qCWarning(SACD_MB) << "Refusing to overwrite unrelated or multi-store XML:" << path;
        return false;
    }

    return true;
}

bool saveXmlFile(const QString& path, const QString& md5Upper, const MetabaseDoc& doc)
{
    const QFileInfo info{path};
    if(!QDir().mkpath(info.absolutePath())) {
        qCWarning(SACD_MB) << "Failed to create metabase directory:" << info.absolutePath();
        return false;
    }

    QSaveFile file{path};
    if(!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        qCWarning(SACD_MB) << "Failed to open metabase XML for writing:" << path << file.errorString();
        return false;
    }

    QXmlStreamWriter xml{&file};
    xml.setAutoFormatting(true);
    xml.setAutoFormattingIndent(2);
    xml.writeStartDocument(u"1.0"_s);
    xml.writeComment(u"SACD metabase file"_s);
    xml.writeStartElement(u"root"_s);
    xml.writeStartElement(u"store"_s);
    xml.writeAttribute(u"id"_s, md5Upper);
    xml.writeAttribute(u"type"_s, QString::fromLatin1(MetabaseType));
    xml.writeAttribute(u"version"_s, QString::fromLatin1(MetabaseVersion));

    for(const auto& [trackId, record] : doc.tracks) {
        if(record.isEmpty()) {
            continue;
        }
        xml.writeStartElement(u"track"_s);
        xml.writeAttribute(u"id"_s, QString::number(trackId));
        for(const auto& entry : record.meta) {
            xml.writeEmptyElement(u"meta"_s);
            xml.writeAttribute(u"name"_s, entry.name);
            xml.writeAttribute(u"value"_s, entry.value);
        }
        for(const auto& entry : record.replayGain) {
            xml.writeEmptyElement(u"replaygain"_s);
            xml.writeAttribute(u"name"_s, entry.name);
            xml.writeAttribute(u"value"_s, entry.value);
        }
        xml.writeEndElement(); // track
    }

    for(const auto& [artId, base64] : doc.albumArtBase64) {
        if(base64.isEmpty()) {
            continue;
        }
        xml.writeStartElement(u"albumart"_s);
        xml.writeAttribute(u"id"_s, QString::number(artId));
        xml.writeCDATA(base64);
        xml.writeEndElement(); // albumart
    }

    xml.writeEndElement(); // store
    xml.writeEndElement(); // root
    xml.writeEndDocument();

    if(xml.hasError()) {
        file.cancelWriting();
        qCWarning(SACD_MB) << "XML write error for" << path;
        return false;
    }

    if(!file.commit()) {
        qCWarning(SACD_MB) << "Failed to commit metabase XML:" << path << file.errorString();
        return false;
    }

    return true;
}

void buildStandardMeta(const Track& track, const SacdDisc& disc, int subsong, std::vector<TagEntry>& out)
{
    const auto addScalar = [&out](const QString& name, const QString& val) {
        if(!val.isEmpty()) {
            out.push_back({.name = name, .value = val});
        }
    };
    const auto addMulti = [&out](const QString& name, const QStringList& vals) {
        const QString joined = joinMultiValue(vals);
        if(!joined.isEmpty()) {
            out.push_back({.name = name, .value = joined});
        }
    };

    addScalar(u"title"_s, track.title());
    addMulti(u"artist"_s, track.artists());
    addScalar(u"album"_s, track.album());
    addMulti(u"album artist"_s, track.albumArtists());
    addScalar(u"tracknumber"_s, track.trackNumber());
    addScalar(u"totaltracks"_s, track.trackTotal());
    addScalar(u"discnumber"_s, track.discNumber());
    addScalar(u"totaldiscs"_s, track.discTotal());
    addScalar(u"date"_s, track.date());
    addMulti(u"genre"_s, track.genres());
    addMulti(u"composer"_s, track.composers());
    addMulti(u"performer"_s, track.performers());
    addScalar(u"comment"_s, track.comment());

    const auto extras = track.extraTags();
    for(const auto& [key, values] : extras) {
        if(isDerivedReadOnlyTag(key) || isReservedStandardMetaName(key) || !Track::isExtraTag(key)) {
            continue;
        }
        addMulti(key, values);
    }

    // If the track was completely cleared (no tags at all), leave `out` empty so the `<track>` node is removed.
    if(out.empty()) {
        return;
    }

    // Emit explicit empty tombstones for TOC-populated fields that the user cleared,
    // so they do not reappear from the Scarletbook TOC on the next reload.
    int areaIndex{0};
    int trackIndex{0};
    if(!resolveSacdSubsong(disc, subsong, areaIndex, trackIndex)) {
        return;
    }

    const auto& area = disc.areas[static_cast<size_t>(areaIndex)];
    const auto& info = area.tracks[static_cast<size_t>(trackIndex)];

    const auto addClearedIf = [&out](const QString& name, bool hadTocValue, bool isNowEmpty) {
        if(hadTocValue && isNowEmpty) {
            out.push_back({.name = name, .value = {}});
        }
    };

    const bool hasTocAlbum       = !disc.albumTitle.isEmpty() || !disc.discTitle.isEmpty();
    const bool hasTocAlbumArtist = !disc.albumArtist.isEmpty() || !disc.discArtist.isEmpty();
    const bool hasTocArtist      = !info.performer.isEmpty() || hasTocAlbumArtist;
    const bool hasTocGenre       = !disc.genres.isEmpty() || !info.genre.isEmpty();
    const bool hasTocDiscSet     = disc.albumSetSize > 1;

    addClearedIf(u"artist"_s, hasTocArtist, joinMultiValue(track.artists()).isEmpty());
    addClearedIf(u"album"_s, hasTocAlbum, track.album().isEmpty());
    addClearedIf(u"album artist"_s, hasTocAlbumArtist, joinMultiValue(track.albumArtists()).isEmpty());
    addClearedIf(u"discnumber"_s, hasTocDiscSet, track.discNumber().isEmpty());
    addClearedIf(u"totaldiscs"_s, hasTocDiscSet, track.discTotal().isEmpty());
    addClearedIf(u"date"_s, disc.year > 0, track.date().isEmpty());
    addClearedIf(u"genre"_s, hasTocGenre, joinMultiValue(track.genres()).isEmpty());
    addClearedIf(u"composer"_s, !info.composer.isEmpty(), joinMultiValue(track.composers()).isEmpty());
    addClearedIf(u"comment"_s, !info.message.isEmpty(), track.comment().isEmpty());

    const auto hasNonEmptyExtra = [&extras](const QString& key) {
        const auto* values = extras.find(key);
        return values != nullptr && !joinMultiValue(*values).isEmpty();
    };

    addClearedIf(u"LYRICIST"_s, !info.songwriter.isEmpty(), !hasNonEmptyExtra(u"LYRICIST"_s));
    addClearedIf(u"ARRANGER"_s, !info.arranger.isEmpty(), !hasNonEmptyExtra(u"ARRANGER"_s));
    addClearedIf(u"ISRC"_s, !info.isrc.isEmpty(), !hasNonEmptyExtra(u"ISRC"_s));
    addClearedIf(u"LABEL"_s, !disc.albumPublisher.isEmpty() || !disc.discPublisher.isEmpty(),
                 !hasNonEmptyExtra(u"LABEL"_s));
    addClearedIf(u"CATALOGNUMBER"_s, !disc.albumCatalog.isEmpty() || !disc.discCatalog.isEmpty(),
                 !hasNonEmptyExtra(u"CATALOGNUMBER"_s));
    addClearedIf(u"COPYRIGHT"_s, !disc.albumCopyright.isEmpty() || !disc.discCopyright.isEmpty(),
                 !hasNonEmptyExtra(u"COPYRIGHT"_s));
}

void applyTrackUpdate(MetabaseDoc& doc, const SacdDisc& disc, int trackId, int subsong, const Track& track,
                      AudioReader::WriteOptions options, bool isLinked)
{
    TrackRecord& rec = doc.tracks[trackId];

    if(options & AudioReader::Metadata) {
        std::vector<TagEntry> preserved;
        for(const auto& entry : rec.meta) {
            const bool keepStat      = isRatingMetaName(entry.name) || isPlaycountMetaName(entry.name);
            const bool keepNonLinked = isLinked && !isLinkableTag(entry.name);
            if(keepStat || keepNonLinked) {
                preserved.push_back(entry);
            }
        }

        std::vector<TagEntry> updated;
        buildStandardMeta(track, disc, subsong, updated);

        rec.meta.clear();
        for(auto& entry : updated) {
            if(!isLinked || isLinkableTag(entry.name)) {
                rec.meta.push_back(std::move(entry));
            }
        }
        rec.meta.insert(rec.meta.end(), preserved.begin(), preserved.end());

        if(!isLinked) {
            rec.replayGain.clear();
            buildReplayGain(track, rec.replayGain);
        }
    }

    if(options & AudioReader::Rating) {
        eraseMetaMatching(rec.meta, [](const TagEntry& e) { return isRatingMetaName(e.name); });
        if(track.rating() > 0.0F) {
            const float clamped = std::clamp(track.rating(), 0.0F, 1.0F);
            rec.meta.push_back({.name = u"fmps_rating"_s, .value = QString::number(clamped)});
        }
    }

    // Play count is a per-stream playback statistic; never overwrite the linked area's count.
    if(!isLinked && (options & AudioReader::Playcount)) {
        eraseMetaMatching(rec.meta, [](const TagEntry& e) { return isPlaycountMetaName(e.name); });
        if(track.playCount() > 0) {
            rec.meta.push_back({.name = u"playcount"_s, .value = QString::number(track.playCount())});
        }
    }

    if(rec.isEmpty()) {
        doc.tracks.erase(trackId);
    }
}
} // namespace

struct SacdMetabaseCache::State
{
    bool valid{false};
    QString resolvedPath;
    QString md5Upper;
    qint64 mtimeMs{0};
    qint64 fileSize{-1};
    bool storeTagsWithIso{false};
    bool linkedTags{true};
    bool hasTracks{false};
    bool hasCovers{false};
    MetabaseDoc doc;
    uint64_t parseCount{0};

    void clear()
    {
        valid = false;
        resolvedPath.clear();
        md5Upper.clear();
        mtimeMs   = 0;
        fileSize  = -1;
        hasTracks = false;
        hasCovers = false;
        doc       = {};
    }

    static const MetabaseDoc* loadForRead(const QString& path, const QString& md5Upper,
                                          const SacdMetabaseOptions& options, bool needTracks, bool needCovers,
                                          State* st, MetabaseDoc& localDoc)
    {
        const QFileInfo info{path};
        if(path.isEmpty() || !info.exists()) {
            if(st) {
                st->clear();
            }
            return nullptr;
        }

        if(!st) {
            if(!parseXmlFile(path, md5Upper, localDoc, needTracks, needCovers) || !localDoc.storeMatched) {
                return nullptr;
            }
            return &localDoc;
        }

        const qint64 mtimeMs = info.lastModified().toMSecsSinceEpoch();
        const qint64 size    = info.size();
        const bool keyMatch  = st->valid && st->resolvedPath == path && st->md5Upper == md5Upper
                            && st->mtimeMs == mtimeMs && st->fileSize == size
                            && st->storeTagsWithIso == options.storeTagsWithIso
                            && st->linkedTags == options.linkedTags;

        if(keyMatch && (!needTracks || st->hasTracks) && (!needCovers || st->hasCovers)) {
            return &st->doc;
        }

        if(keyMatch) {
            const bool loadTracks = needTracks && !st->hasTracks;
            const bool loadCovers = needCovers && !st->hasCovers;
            MetabaseDoc delta;
            if(!parseXmlFile(path, md5Upper, delta, loadTracks, loadCovers) || !delta.storeMatched) {
                st->clear();
                return nullptr;
            }
            ++st->parseCount;
            if(loadTracks) {
                st->doc.tracks = std::move(delta.tracks);
                st->hasTracks  = true;
            }
            if(loadCovers) {
                st->doc.albumArtBase64 = std::move(delta.albumArtBase64);
                st->hasCovers          = true;
            }
            return &st->doc;
        }

        MetabaseDoc fresh;
        if(!parseXmlFile(path, md5Upper, fresh, needTracks, needCovers) || !fresh.storeMatched) {
            st->clear();
            return nullptr;
        }

        st->valid            = true;
        st->resolvedPath     = path;
        st->md5Upper         = md5Upper;
        st->mtimeMs          = mtimeMs;
        st->fileSize         = size;
        st->storeTagsWithIso = options.storeTagsWithIso;
        st->linkedTags       = options.linkedTags;
        st->hasTracks        = needTracks;
        st->hasCovers        = needCovers;
        st->doc              = std::move(fresh);
        ++st->parseCount;
        return &st->doc;
    }
};

SacdMetabaseCache::SacdMetabaseCache()
    : m_state{std::make_unique<State>()}
{ }

SacdMetabaseCache::~SacdMetabaseCache() = default;

void SacdMetabaseCache::clear()
{
    m_state->clear();
}

uint64_t SacdMetabaseCache::parseCount() const
{
    return m_state->parseCount;
}

SacdMetabase::SacdMetabase(const SacdDisc& disc, QString isoFilePath, SacdMetabaseOptions options)
    : m_disc{disc}
    , m_isoFilePath{std::move(isoFilePath)}
    , m_options{std::move(options)}
{ }

int SacdMetabase::linkedXmlTrackId(const SacdDisc& disc, int xmlTrackId)
{
    if(disc.areas.size() != 2 || xmlTrackId <= 0) {
        return 0;
    }

    const auto& area0 = disc.areas[0];
    const auto& area1 = disc.areas[1];
    if(area0.multichannel || !area1.multichannel) {
        return 0;
    }

    const int count = static_cast<int>(area0.tracks.size());
    if(count <= 0 || count != static_cast<int>(area1.tracks.size())) {
        return 0;
    }

    if(xmlTrackId <= count) {
        return xmlTrackId + count;
    }
    if(xmlTrackId <= count * 2) {
        return xmlTrackId - count;
    }
    return 0;
}

QString SacdMetabase::profileXmlFilePath() const
{
    if(m_disc.md5Hex.isEmpty()) {
        return {};
    }
    const QString dir = m_options.metabaseDirOverride.isEmpty() ? defaultMetabaseDir() : m_options.metabaseDirOverride;
    return QDir::cleanPath(dir + u'/' + m_disc.md5Hex.toUpper() + u".xml"_s);
}

QString SacdMetabase::xmlFilePath() const
{
    if(m_disc.md5Hex.isEmpty()) {
        return {};
    }

    if(m_options.storeTagsWithIso && !m_isoFilePath.isEmpty()) {
        const QFileInfo info{m_isoFilePath};
        const QString base = info.completeBaseName();
        if(!base.isEmpty()) {
            return QDir::cleanPath(info.dir().filePath(base + u".xml"_s));
        }
    }

    return profileXmlFilePath();
}

QString SacdMetabase::resolvePathWithMigrationLocked(const QString& targetPath, bool forWrite) const
{
    if(m_options.storeTagsWithIso && !QFileInfo::exists(targetPath)) {
        const QString profilePath = profileXmlFilePath();
        if(!profilePath.isEmpty() && QFileInfo::exists(profilePath)) {
            if(!atomicCopyFile(profilePath, targetPath)) {
                qCWarning(SACD_MB) << "Failed to migrate SACD metabase from" << profilePath << "to" << targetPath;
                return forWrite ? QString{} : profilePath;
            }
        }
    }

    return targetPath;
}

bool SacdMetabase::readTrack(Track& track, SacdMetabaseCache* cache) const
{
    const QString targetPath = xmlFilePath();
    if(targetPath.isEmpty()) {
        if(cache) {
            cache->clear();
        }
        return false;
    }

    MetabaseDoc localDoc;
    const MetabaseDoc* docPtr{nullptr};
    {
        const auto lock    = lockPath(targetPath);
        const QString path = resolvePathWithMigrationLocked(targetPath, false);
        docPtr = SacdMetabaseCache::State::loadForRead(path, m_disc.md5Hex.toUpper(), m_options, true, false,
                                                       cache ? cache->m_state.get() : nullptr, localDoc);
    }
    if(!docPtr) {
        return false;
    }

    const int trackId = xmlTrackIdForSubsong(track.subsong());
    const auto it     = docPtr->tracks.find(trackId);
    if(it == docPtr->tracks.end()) {
        return true;
    }

    const TrackRecord& rec = it->second;

    QStringList artists;
    QStringList albumArtists;
    QStringList genres;
    QStringList composers;
    QStringList performers;
    bool hasArtists{false};
    bool hasAlbumArtists{false};
    bool hasGenres{false};
    bool hasComposers{false};
    bool hasPerformers{false};
    bool hasFmpsRating{false};
    std::map<QString, QStringList> extraMap;

    for(const auto& entry : rec.meta) {
        const QString lower = entry.name.toLower();
        if(lower == "title"_L1) {
            track.setTitle(entry.value);
        }
        else if(lower == "artist"_L1) {
            hasArtists = true;
            artists.append(splitMultiValue(entry.value));
        }
        else if(lower == "album"_L1) {
            track.setAlbum(entry.value);
        }
        else if(lower == "album artist"_L1 || lower == "albumartist"_L1) {
            hasAlbumArtists = true;
            albumArtists.append(splitMultiValue(entry.value));
        }
        else if(lower == "tracknumber"_L1) {
            track.setTrackNumber(entry.value);
        }
        else if(lower == "totaltracks"_L1) {
            track.setTrackTotal(entry.value);
        }
        else if(lower == "discnumber"_L1) {
            track.setDiscNumber(entry.value);
        }
        else if(lower == "totaldiscs"_L1) {
            track.setDiscTotal(entry.value);
        }
        else if(lower == "date"_L1) {
            track.setDate(entry.value);
            if(entry.value.isEmpty()) {
                track.setYear(0);
            }
        }
        else if(lower == "genre"_L1) {
            hasGenres = true;
            genres.append(splitMultiValue(entry.value));
        }
        else if(lower == "composer"_L1) {
            hasComposers = true;
            composers.append(splitMultiValue(entry.value));
        }
        else if(lower == "performer"_L1) {
            hasPerformers = true;
            performers.append(splitMultiValue(entry.value));
        }
        else if(lower == "comment"_L1) {
            track.setComment(entry.value);
        }
        else if(lower == "fmps_rating"_L1) {
            if(const auto rating = parseRatingValue(entry.value)) {
                track.setRating(*rating);
                hasFmpsRating = true;
            }
        }
        else if(lower == "rating"_L1) {
            if(!hasFmpsRating) {
                if(const auto rating = parseRatingValue(entry.value)) {
                    track.setRating(*rating);
                }
            }
        }
        else if(isPlaycountMetaName(lower)) {
            bool ok{false};
            const int count = entry.value.trimmed().toInt(&ok);
            if(ok && count > 0) {
                track.setPlayCount(count);
            }
        }
        else if(!isDerivedReadOnlyTag(entry.name)) {
            auto& list = extraMap[entry.name.toUpper()];
            list.append(splitMultiValue(entry.value));
        }
    }

    if(hasArtists) {
        track.setArtists(artists);
    }
    if(hasAlbumArtists) {
        track.setAlbumArtists(albumArtists);
    }
    if(hasGenres) {
        track.setGenres(genres);
    }
    if(hasComposers) {
        track.setComposers(composers);
    }
    if(hasPerformers) {
        track.setPerformers(performers);
    }
    for(const auto& [key, values] : extraMap) {
        track.replaceExtraTag(key, values);
    }

    for(const auto& entry : rec.replayGain) {
        const QString lower = entry.name.toLower();
        if(lower == "replaygain_track_gain"_L1) {
            if(const auto v = parseRgGain(entry.value)) {
                track.setRGTrackGain(*v);
            }
        }
        else if(lower == "replaygain_track_peak"_L1) {
            if(const auto v = parseRgPeak(entry.value)) {
                track.setRGTrackPeak(*v);
            }
        }
        else if(lower == "replaygain_album_gain"_L1) {
            if(const auto v = parseRgGain(entry.value)) {
                track.setRGAlbumGain(*v);
            }
        }
        else if(lower == "replaygain_album_peak"_L1) {
            if(const auto v = parseRgPeak(entry.value)) {
                track.setRGAlbumPeak(*v);
            }
        }
    }

    return true;
}

QByteArray SacdMetabase::readCover(Track::Cover cover, SacdMetabaseCache* cache) const
{
    const QString targetPath = xmlFilePath();
    if(targetPath.isEmpty()) {
        if(cache) {
            cache->clear();
        }
        return {};
    }

    MetabaseDoc localDoc;
    const MetabaseDoc* docPtr{nullptr};
    {
        const auto lock    = lockPath(targetPath);
        const QString path = resolvePathWithMigrationLocked(targetPath, false);
        docPtr = SacdMetabaseCache::State::loadForRead(path, m_disc.md5Hex.toUpper(), m_options, false, true,
                                                       cache ? cache->m_state.get() : nullptr, localDoc);
    }
    if(!docPtr) {
        return {};
    }

    const int artId = albumArtIdForCover(cover);
    const auto it   = docPtr->albumArtBase64.find(artId);
    if(it == docPtr->albumArtBase64.end()) {
        return {};
    }
    return QByteArray::fromBase64(it->second.toLatin1());
}

bool SacdMetabase::writeTrack(const Track& track, AudioReader::WriteOptions options) const
{
    if(!(options & (AudioReader::Metadata | AudioReader::Rating | AudioReader::Playcount))) {
        return true;
    }

    const QString targetPath = xmlFilePath();
    const int trackId        = xmlTrackIdForSubsong(track.subsong());
    if(targetPath.isEmpty() || trackId <= 0) {
        return false;
    }

    const auto lock    = lockPath(targetPath);
    const QString path = resolvePathWithMigrationLocked(targetPath, true);
    if(path.isEmpty()) {
        return false;
    }

    MetabaseDoc doc;
    if(!loadDocForWrite(path, m_disc.md5Hex, doc)) {
        return false;
    }

    applyTrackUpdate(doc, m_disc, trackId, track.subsong(), track, options, false);

    if(m_options.linkedTags) {
        if(const int linkedId = linkedXmlTrackId(m_disc, trackId); linkedId > 0) {
            applyTrackUpdate(doc, m_disc, linkedId, linkedId - 1, track, options, true);
        }
    }

    return saveXmlFile(path, m_disc.md5Hex.toUpper(), doc);
}

bool SacdMetabase::writeCovers(const TrackCovers& covers) const
{
    const QString targetPath = xmlFilePath();
    if(targetPath.isEmpty()) {
        return false;
    }

    const auto lock    = lockPath(targetPath);
    const QString path = resolvePathWithMigrationLocked(targetPath, true);
    if(path.isEmpty()) {
        return false;
    }

    MetabaseDoc doc;
    if(!loadDocForWrite(path, m_disc.md5Hex, doc)) {
        return false;
    }

    for(const auto& [coverType, image] : covers) {
        const int artId = albumArtIdForCover(coverType);
        if(image.data.isEmpty()) {
            doc.albumArtBase64.erase(artId);
        }
        else {
            doc.albumArtBase64[artId] = QString::fromLatin1(image.data.toBase64());
        }
    }

    return saveXmlFile(path, m_disc.md5Hex.toUpper(), doc);
}
} // namespace Fooyin::SacdIso
