/*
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

#include "sacdmetabase.h"

#include <core/constants.h>
#include <utils/fypaths.h>

#include <QCoreApplication>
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
#include <optional>
#include <utility>
#include <vector>

Q_LOGGING_CATEGORY(SACD_MB, "fy.sacdiso.metabase")

using namespace Qt::StringLiterals;

namespace Fooyin::SacdIso {
namespace {
constexpr auto MetabaseDirName  = "sacd_metabase";
constexpr auto MetabaseType     = "SACD";
constexpr auto MetabaseVersion  = "1.2";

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

QString resolvePathWithMigration(const QString& targetPath, const QString& profilePath, bool storeWithIso,
                                 bool forWrite)
{
    if(targetPath.isEmpty()) {
        return {};
    }

    if(storeWithIso && !QFileInfo::exists(targetPath) && !profilePath.isEmpty() && QFileInfo::exists(profilePath)) {
        if(!QFile::copy(profilePath, targetPath)) {
            qCWarning(SACD_MB) << "Failed to copy SACD metabase from" << profilePath << "to" << targetPath;
            if(!forWrite) {
                return profilePath;
            }
        }
    }

    return targetPath;
}

bool parseXmlFile(const QString& path, const QString& expectedMd5, MetabaseDoc& doc)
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
                    }
                }
            }
            else if(currentTrackId == 0) {
                if(elem == "track"_L1) {
                    bool ok{false};
                    const int id = xml.attributes().value("id"_L1).toInt(&ok);
                    if(ok && id > 0) {
                        currentTrackId = id;
                        // Ensure track entry exists while reading its children
                        doc.tracks[currentTrackId];
                    }
                }
                else if(elem == "albumart"_L1) {
                    bool ok{false};
                    const int id = xml.attributes().value("id"_L1).toInt(&ok);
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

void buildStandardMeta(const Track& track, std::vector<TagEntry>& out)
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
}

void applyTrackUpdate(MetabaseDoc& doc, int trackId, const Track& track, AudioReader::WriteOptions options,
                      bool isLinked)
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
        buildStandardMeta(track, updated);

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
            rec.meta.push_back({.name = u"rating"_s, .value = QString::number(track.rating())});
        }
    }

    if(options & AudioReader::Playcount) {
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

SacdMetabase::SacdMetabase(const SacdDisc& disc, QString isoFilePath, SacdMetabaseOptions options)
    : m_disc{disc}
    , m_isoFilePath{std::move(isoFilePath)}
    , m_options{std::move(options)}
{ }

QString SacdMetabase::defaultMetabaseDir()
{
    const QString base = Utils::isPortable()
                             ? QCoreApplication::applicationDirPath() + u"/data"_s
                             : QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    return QDir::cleanPath(base + u'/' + QLatin1StringView{MetabaseDirName});
}

int SacdMetabase::xmlTrackIdForSubsong(int subsong)
{
    return subsong >= 0 ? subsong + 1 : 0;
}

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

int SacdMetabase::albumArtIdForCover(Track::Cover cover)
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

bool SacdMetabase::readTrack(Track& track) const
{
    const QString path = resolvePathWithMigration(xmlFilePath(), profileXmlFilePath(), m_options.storeTagsWithIso, false);
    if(path.isEmpty() || !QFileInfo::exists(path)) {
        return false;
    }

    MetabaseDoc doc;
    if(!parseXmlFile(path, m_disc.md5Hex, doc) || !doc.storeMatched) {
        return false;
    }

    const int trackId = xmlTrackIdForSubsong(track.subsong());
    const auto it     = doc.tracks.find(trackId);
    if(it == doc.tracks.end()) {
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
        else if(isRatingMetaName(lower)) {
            if(const auto rating = parseRatingValue(entry.value)) {
                track.setRating(*rating);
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
            extraMap[entry.name.toUpper()].append(splitMultiValue(entry.value));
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

QByteArray SacdMetabase::readCover(Track::Cover cover) const
{
    const QString path = resolvePathWithMigration(xmlFilePath(), profileXmlFilePath(), m_options.storeTagsWithIso, false);
    if(path.isEmpty() || !QFileInfo::exists(path)) {
        return {};
    }

    MetabaseDoc doc;
    if(!parseXmlFile(path, m_disc.md5Hex, doc) || !doc.storeMatched) {
        return {};
    }

    const int artId = albumArtIdForCover(cover);
    const auto it   = doc.albumArtBase64.find(artId);
    if(it == doc.albumArtBase64.end()) {
        return {};
    }
    return QByteArray::fromBase64(it->second.toLatin1());
}

bool SacdMetabase::writeTrack(const Track& track, AudioReader::WriteOptions options) const
{
    if(!(options & (AudioReader::Metadata | AudioReader::Rating | AudioReader::Playcount))) {
        return true;
    }

    const QString path = resolvePathWithMigration(xmlFilePath(), profileXmlFilePath(), m_options.storeTagsWithIso, true);
    const int trackId  = xmlTrackIdForSubsong(track.subsong());
    if(path.isEmpty() || trackId <= 0) {
        return false;
    }

    MetabaseDoc doc;
    if(QFileInfo::exists(path)) {
        if(!parseXmlFile(path, m_disc.md5Hex, doc)) {
            return false;
        }
        if(!doc.storeMatched && doc.hasForeignStore) {
            qCWarning(SACD_MB) << "Refusing to overwrite metabase XML with mismatched store id:" << path;
            return false;
        }
    }

    applyTrackUpdate(doc, trackId, track, options, false);

    if(m_options.linkedTags) {
        if(const int linkedId = linkedXmlTrackId(m_disc, trackId); linkedId > 0) {
            applyTrackUpdate(doc, linkedId, track, options, true);
        }
    }

    return saveXmlFile(path, m_disc.md5Hex.toUpper(), doc);
}

bool SacdMetabase::writeCovers(const TrackCovers& covers) const
{
    const QString path = resolvePathWithMigration(xmlFilePath(), profileXmlFilePath(), m_options.storeTagsWithIso, true);
    if(path.isEmpty()) {
        return false;
    }

    MetabaseDoc doc;
    if(QFileInfo::exists(path)) {
        if(!parseXmlFile(path, m_disc.md5Hex, doc)) {
            return false;
        }
        if(!doc.storeMatched && doc.hasForeignStore) {
            qCWarning(SACD_MB) << "Refusing to overwrite metabase XML with mismatched store id:" << path;
            return false;
        }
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
