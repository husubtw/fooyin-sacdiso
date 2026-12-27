// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright © 2026, fooyin contributors

#include "sacdinput.h"
#include "sacdmetabase.h"
#include "sacdisosettings.h"

#include <core/constants.h>

#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

#include <atomic>
#include <cmath>
#include <optional>
#include <thread>
#include <vector>

using namespace Fooyin;
using namespace Fooyin::SacdIso;
using namespace Qt::StringLiterals;

namespace {
int g_failures = 0;

#define CHECK(cond, msg)                                                                                               \
    do {                                                                                                               \
        if(!(cond)) {                                                                                                  \
            qWarning() << "FAIL [" << __LINE__ << "]:" << (msg);                                                       \
            ++g_failures;                                                                                              \
            return;                                                                                                    \
        }                                                                                                              \
    } while(false)

SacdDisc makeTwoAreaDisc(int stereoTracks, int multiTracks, const QString& md5Hex)
{
    SacdDisc disc;
    disc.md5Hex = md5Hex;

    if(stereoTracks > 0) {
        SacdArea stereo;
        stereo.multichannel = false;
        stereo.channelCount = 2;
        for(int i = 0; i < stereoTracks; ++i) {
            SacdTrack t;
            t.number = i + 1;
            t.title  = u"TOC Stereo %1"_s.arg(i + 1);
            stereo.tracks.push_back(std::move(t));
        }
        disc.areas.push_back(std::move(stereo));
    }

    if(multiTracks > 0) {
        SacdArea multi;
        multi.multichannel = true;
        multi.channelCount = 6;
        for(int i = 0; i < multiTracks; ++i) {
            SacdTrack t;
            t.number = i + 1;
            t.title  = u"TOC Multi %1"_s.arg(i + 1);
            multi.tracks.push_back(std::move(t));
        }
        disc.areas.push_back(std::move(multi));
    }

    return disc;
}

void testDefaultSettings()
{
    CHECK(sacdEditableTags(), "default EditableTags == true");
    CHECK(!sacdStoreTagsWithIso(), "default StoreTagsWithIso == false");
    CHECK(sacdLinkedTags(), "default LinkedTags == true");
}

void testMissingFileReadDoesNotCreateXml()
{
    QTemporaryDir dir;
    CHECK(dir.isValid(), "temp dir valid");

    const SacdDisc disc = makeTwoAreaDisc(2, 2, u"C7D3E02E9653F4967F2FD1186B7B1902"_s);
    SacdMetabaseOptions opts;
    opts.metabaseDirOverride = dir.filePath(u"sacd_metabase"_s);

    const SacdMetabase mb{disc, dir.filePath(u"album.iso"_s), opts};
    CHECK(mb.profileXmlFilePath() == dir.filePath(u"sacd_metabase/C7D3E02E9653F4967F2FD1186B7B1902.xml"_s),
          "profile xml path matches <metabaseDir>/<MD5>.xml");

    Track t{dir.filePath(u"album.iso"_s), 0};
    t.setTitle(u"Original TOC Title"_s);
    CHECK(!mb.readTrack(t), "readTrack returns false when XML is missing");
    CHECK(t.title() == "Original TOC Title"_L1, "missing XML leaves TOC metadata intact");
    CHECK(!QFileInfo::exists(mb.xmlFilePath()), "missing XML read must not create an empty XML file");
    CHECK(mb.readCover(Track::Cover::Front).isEmpty(), "missing XML readCover returns empty");
}

void testParseRawFooInputSacdXmlAndPreserveUnknownNodes()
{
    QTemporaryDir dir;
    CHECK(dir.isValid(), "temp dir valid");

    const QString mbDir = dir.filePath(u"sacd_metabase"_s);
    CHECK(QDir().mkpath(mbDir), "create metabase dir");

    // Raw foo_input_sacd XML: lowercase MD5, double-escaped &#10;/&#13;, "album artist",
    // semicolon multi-values with leading space, untouched track id="2", unknown albumart id="2" & id="6".
    const QByteArray frontBytes = QByteArrayLiteral("\x89PNG\r\n\x1a\nFRONT");
    const QByteArray iconBytes  = QByteArrayLiteral("ICONDATA");
    const QByteArray discBytes  = QByteArrayLiteral("DISCDATA");

    const QString rawXml = uR"(<?xml version="1.0" encoding="utf-8"?>
<!--SACD metabase file-->
<root>
  <store id="c7d3e02e9653f4967f2fd1186b7b1902" type="SACD" version="1.2">
    <track id="1">
      <meta name="title" value="Track One; Part A"/>
      <meta name="artist" value="Artist A; Artist B;  Artist C"/>
      <meta name="album" value="Test Album"/>
      <meta name="album artist" value="Ensemble X; Soloist Y"/>
      <meta name="tracknumber" value="1"/>
      <meta name="totaltracks" value="2"/>
      <meta name="discnumber" value="1"/>
      <meta name="totaldiscs" value="2"/>
      <meta name="date" value="1999-05-20"/>
      <meta name="genre" value="Classical; Chamber"/>
      <meta name="composer" value="Bach; Mozart"/>
      <meta name="performer" value="Pianist A; Violinist B"/>
      <meta name="comment" value="Line 1&amp;#13;&amp;#10;Line 2&#10;Line 3"/>
      <meta name="CUSTOM_NOTE" value="Val1; Val2"/>
    </track>
    <track id="2">
      <meta name="title" value="Untouched Track Two"/>
    </track>
    <albumart id="2"><![CDATA[%1]]></albumart>
    <albumart id="3"><![CDATA[%2]]></albumart>
    <albumart id="6"><![CDATA[%3]]></albumart>
  </store>
</root>
)"_s.arg(QString::fromLatin1(iconBytes.toBase64()), QString::fromLatin1(frontBytes.toBase64()),
         QString::fromLatin1(discBytes.toBase64()));

    const QString xmlPath = mbDir + u"/C7D3E02E9653F4967F2FD1186B7B1902.xml"_s;
    {
        QFile f{xmlPath};
        CHECK(f.open(QIODevice::WriteOnly | QIODevice::Truncate), "write raw foo_input_sacd xml");
        f.write(rawXml.toUtf8());
    }

    const SacdDisc disc = makeTwoAreaDisc(2, 0, u"C7D3E02E9653F4967F2FD1186B7B1902"_s);
    SacdMetabaseOptions opts;
    opts.metabaseDirOverride = mbDir;
    const SacdMetabase mb{disc, dir.filePath(u"album.iso"_s), opts};

    Track t1{dir.filePath(u"album.iso"_s), 0};
    CHECK(mb.readTrack(t1), "readTrack parses raw foo_input_sacd XML with lowercase MD5");
    CHECK(t1.title() == "Track One; Part A"_L1, "scalar title preserves semicolons");
    CHECK(t1.artists() == (QStringList{u"Artist A"_s, u"Artist B"_s, u"Artist C"_s}),
          "multi-value artist splits on ';' and trims leading spaces");
    CHECK(t1.album() == "Test Album"_L1, "album parsed");
    CHECK(t1.albumArtists() == (QStringList{u"Ensemble X"_s, u"Soloist Y"_s}), "album artist parsed");
    CHECK(t1.trackNumber() == "1"_L1 && t1.trackTotal() == "2"_L1, "tracknumber/totaltracks parsed");
    CHECK(t1.discNumber() == "1"_L1 && t1.discTotal() == "2"_L1, "discnumber/totaldiscs parsed");
    CHECK(t1.date() == "1999-05-20"_L1 && t1.year() == 1999, "date/year parsed");
    CHECK(t1.genres() == (QStringList{u"Classical"_s, u"Chamber"_s}), "genres parsed");
    CHECK(t1.composers() == (QStringList{u"Bach"_s, u"Mozart"_s}), "composers parsed");
    CHECK(t1.performers() == (QStringList{u"Pianist A"_s, u"Violinist B"_s}), "performers parsed");
    CHECK(t1.comment() == "Line 1\r\nLine 2\nLine 3"_L1, "comment decodes both &#13;/&#10; and literal newlines");
    CHECK(t1.extraTag(u"CUSTOM_NOTE"_s) == (QStringList{u"Val1"_s, u"Val2"_s}), "custom extra tag parsed");
    CHECK(mb.readCover(Track::Cover::Front) == frontBytes, "front cover decoded from CDATA base64");

    // Edit Track 1 with multi-line comment & XML special chars and save atomically;
    // verify Track 1 round-trips, Track 2 and unknown albumart id="2" & id="6" are preserved,
    // and store/@id is written in uppercase.
    t1.setTitle(u"Track One & <Updated> \"Q\""_s);
    t1.setComment(u"Saved 1\r\nSaved 2\nSaved 3 & <ok>"_s);
    CHECK(mb.writeTrack(t1, AudioReader::Metadata), "writeTrack succeeds");

    Track t1Reload{dir.filePath(u"album.iso"_s), 0};
    CHECK(mb.readTrack(t1Reload), "readTrack reloads edited track 1");
    CHECK(t1Reload.title() == "Track One & <Updated> \"Q\""_L1, "XML special chars round-trip in title");
    CHECK(t1Reload.comment() == "Saved 1\r\nSaved 2\nSaved 3 & <ok>"_L1,
          "multi-line comment & special chars round-trip");

    Track t2{dir.filePath(u"album.iso"_s), 1};
    CHECK(mb.readTrack(t2), "readTrack for untouched track 2 succeeds after saving track 1");
    CHECK(t2.title() == "Untouched Track Two"_L1, "untouched track 2 preserved");
    CHECK(mb.readCover(Track::Cover::Front) == frontBytes, "front cover preserved after track save");

    QFile saved{xmlPath};
    CHECK(saved.open(QIODevice::ReadOnly), "open saved xml");
    const QString savedText = QString::fromUtf8(saved.readAll());
    CHECK(savedText.contains(u"id=\"C7D3E02E9653F4967F2FD1186B7B1902\""_s), "store/@id written uppercase");
    CHECK(savedText.contains(u"<albumart id=\"2\"><![CDATA[%1]]></albumart>"_s.arg(QString::fromLatin1(iconBytes.toBase64()))),
          "unknown albumart id=2 preserved");
    CHECK(savedText.contains(u"<albumart id=\"6\"><![CDATA[%1]]></albumart>"_s.arg(QString::fromLatin1(discBytes.toBase64()))),
          "unknown albumart id=6 preserved");
    CHECK(savedText.contains(u"name=\"album artist\""_s), "writes 'album artist' attribute name");
}

void testReplayGainWriteOptionsAndExtraTags()
{
    QTemporaryDir dir;
    CHECK(dir.isValid(), "temp dir valid");

    const SacdDisc disc = makeTwoAreaDisc(1, 0, u"11223344556677889900AABBCCDDEEFF"_s);
    SacdMetabaseOptions opts;
    opts.metabaseDirOverride = dir.filePath(u"sacd_metabase"_s);
    const SacdMetabase mb{disc, dir.filePath(u"rg.iso"_s), opts};

    // 1. Write metadata + ReplayGain + extraTags (including derived SACD_AREA which must NOT be persisted).
    Track t{dir.filePath(u"rg.iso"_s), 0};
    t.setTitle(u"RG Track"_s);
    t.setRGTrackGain(-5.42F);
    t.setRGTrackPeak(0.987654F);
    t.setRGAlbumGain(-6.10F);
    t.setRGAlbumPeak(1.0F);
    t.setRating(0.8F);    // must NOT be written when WriteFlag::Rating is not set
    t.setPlayCount(7);    // must NOT be written when WriteFlag::Playcount is not set
    t.addExtraTag(u"SACD_AREA"_s, u"Stereo"_s);
    t.addExtraTag(u"LABEL"_s, u"Test Records"_s);

    CHECK(mb.writeTrack(t, AudioReader::Metadata), "writeTrack Metadata succeeds");

    QFile f{mb.xmlFilePath()};
    CHECK(f.open(QIODevice::ReadOnly), "open written xml");
    const QString xmlText = QString::fromUtf8(f.readAll());
    CHECK(xmlText.contains(u"name=\"replaygain_track_gain\" value=\"-5.42 dB\""_s), "track gain formatted with dB");
    CHECK(xmlText.contains(u"name=\"replaygain_track_peak\" value=\"0.987654\""_s), "track peak formatted to 6 decimals");
    CHECK(xmlText.contains(u"name=\"replaygain_album_gain\" value=\"-6.10 dB\""_s), "album gain formatted with dB");
    CHECK(xmlText.contains(u"name=\"replaygain_album_peak\" value=\"1.000000\""_s), "album peak formatted");
    CHECK(!xmlText.contains(u"SACD_AREA"_s), "derived SACD_AREA not persisted");
    CHECK(!xmlText.contains(u"name=\"rating\""_s), "rating not written without WriteFlag::Rating");
    CHECK(!xmlText.contains(u"name=\"fmps_rating\""_s), "fmps_rating not written without WriteFlag::Rating");
    CHECK(!xmlText.contains(u"name=\"playcount\""_s), "playcount not written without WriteFlag::Playcount");

    // Read back and verify RG + extra tags + absence of rating/playcount.
    Track read1{dir.filePath(u"rg.iso"_s), 0};
    CHECK(mb.readTrack(read1), "readTrack succeeds");
    CHECK(read1.hasTrackGain() && std::abs(read1.rgTrackGain() - (-5.42F)) < 0.005F, "track gain round-trips");
    CHECK(read1.hasTrackPeak() && std::abs(read1.rgTrackPeak() - 0.987654F) < 1e-5F, "track peak round-trips");
    CHECK(read1.hasAlbumGain() && std::abs(read1.rgAlbumGain() - (-6.10F)) < 0.005F, "album gain round-trips");
    CHECK(read1.hasAlbumPeak() && std::abs(read1.rgAlbumPeak() - 1.0F) < 1e-5F, "album peak round-trips");
    CHECK(read1.rating() <= 0.0F, "rating absent");
    CHECK(read1.playCount() == 0, "playcount absent");
    CHECK(read1.extraTag(u"LABEL"_s) == (QStringList{u"Test Records"_s}), "custom extra tag round-trips");

    // 2. Write Rating-only: preserves existing <meta> and <replaygain>.
    Track ratingUpdate{dir.filePath(u"rg.iso"_s), 0};
    ratingUpdate.setTitle(u"SHOULD NOT OVERWRITE"_s);
    ratingUpdate.setRating(0.6F);
    CHECK(mb.writeTrack(ratingUpdate, AudioReader::Rating), "writeTrack Rating-only succeeds");

    {
        QFile rf{mb.xmlFilePath()};
        CHECK(rf.open(QIODevice::ReadOnly), "open xml after Rating-only");
        const QString rxml = QString::fromUtf8(rf.readAll());
        CHECK(rxml.contains(u"name=\"fmps_rating\" value=\"0.6\""_s), "writes normalized rating to fmps_rating");
        CHECK(!rxml.contains(u"name=\"rating\""_s), "does not write 0..1 float to foobar2000 rating attribute");
    }

    Track read2{dir.filePath(u"rg.iso"_s), 0};
    CHECK(mb.readTrack(read2), "readTrack after Rating-only");
    CHECK(read2.title() == "RG Track"_L1, "Rating-only preserves title");
    CHECK(read2.hasTrackGain() && std::abs(read2.rgTrackGain() - (-5.42F)) < 0.005F, "Rating-only preserves RG");
    CHECK(std::abs(read2.rating() - 0.6F) < 0.01F, "Rating persisted");
    CHECK(read2.playCount() == 0, "Rating-only does not touch playcount");

    // 3. Write Playcount-only: preserves existing <meta>, <replaygain>, and rating.
    Track pcUpdate{dir.filePath(u"rg.iso"_s), 0};
    pcUpdate.setPlayCount(12);
    CHECK(mb.writeTrack(pcUpdate, AudioReader::Playcount), "writeTrack Playcount-only succeeds");

    Track read3{dir.filePath(u"rg.iso"_s), 0};
    CHECK(mb.readTrack(read3), "readTrack after Playcount-only");
    CHECK(read3.title() == "RG Track"_L1, "Playcount-only preserves title");
    CHECK(read3.hasTrackGain() && std::abs(read3.rgTrackGain() - (-5.42F)) < 0.005F, "Playcount-only preserves RG");
    CHECK(std::abs(read3.rating() - 0.6F) < 0.01F, "Playcount-only preserves rating");
    CHECK(read3.playCount() == 12, "Playcount persisted");

    // 4. Clear ReplayGain with invalid sentinels while preserving rating/playcount.
    Track clearRg = read3;
    clearRg.setRGTrackGain(static_cast<float>(Constants::InvalidGain));
    clearRg.setRGTrackPeak(static_cast<float>(Constants::InvalidPeak));
    clearRg.setRGAlbumGain(static_cast<float>(Constants::InvalidGain));
    clearRg.setRGAlbumPeak(static_cast<float>(Constants::InvalidPeak));
    CHECK(mb.writeTrack(clearRg, AudioReader::Metadata), "writeTrack clearing RG succeeds");

    Track read4{dir.filePath(u"rg.iso"_s), 0};
    CHECK(mb.readTrack(read4), "readTrack after clearing RG");
    CHECK(!read4.hasRGInfo(), "RG cleared on invalid sentinel values");
    CHECK(std::abs(read4.rating() - 0.6F) < 0.01F, "Metadata-only write preserves existing rating");
    CHECK(read4.playCount() == 12, "Metadata-only write preserves existing playcount");

    // 5. Parse RG gain without " dB" suffix and "albumartist" (without space).
    const QString noDbXml = uR"(<?xml version="1.0" encoding="utf-8"?>
<root><store id="11223344556677889900AABBCCDDEEFF" type="SACD" version="1.2">
  <track id="1">
    <meta name="albumartist" value="No Space AA"/>
    <replaygain name="replaygain_track_gain" value="+1.25"/>
    <replaygain name="replaygain_track_peak" value="0.500000"/>
  </track>
</store></root>)"_s;
    {
        QFile wf{mb.xmlFilePath()};
        CHECK(wf.open(QIODevice::WriteOnly | QIODevice::Truncate), "write no-dB xml");
        wf.write(noDbXml.toUtf8());
    }
    Track read5{dir.filePath(u"rg.iso"_s), 0};
    CHECK(mb.readTrack(read5), "readTrack parses gain without dB and albumartist");
    CHECK(read5.albumArtists() == (QStringList{u"No Space AA"_s}), "albumartist parsed");
    CHECK(read5.hasTrackGain() && std::abs(read5.rgTrackGain() - 1.25F) < 0.005F, "gain without dB parsed");
    CHECK(read5.hasTrackPeak() && std::abs(read5.rgTrackPeak() - 0.5F) < 1e-5F, "peak parsed");
}

void testCoverWriteReplaceDelete()
{
    QTemporaryDir dir;
    CHECK(dir.isValid(), "temp dir valid");

    const SacdDisc disc = makeTwoAreaDisc(1, 0, u"AABBCCDDEEFF00112233445566778899"_s);
    SacdMetabaseOptions opts;
    opts.metabaseDirOverride = dir.filePath(u"sacd_metabase"_s);
    const SacdMetabase mb{disc, dir.filePath(u"cov.iso"_s), opts};

    const QByteArray front1 = QByteArrayLiteral("FRONT_IMG_1");
    const QByteArray back1  = QByteArrayLiteral("BACK_IMG_1");
    const QByteArray artist = QByteArrayLiteral("ARTIST_IMG");
    const QByteArray other  = QByteArrayLiteral("OTHER_IMG");

    TrackCovers covers;
    covers[Track::Cover::Front]  = {.mimeType = u"image/jpeg"_s, .data = front1};
    covers[Track::Cover::Back]   = {.mimeType = u"image/png"_s, .data = back1};
    covers[Track::Cover::Artist] = {.mimeType = u"image/png"_s, .data = artist};
    covers[Track::Cover::Other]  = {.mimeType = u"image/png"_s, .data = other};
    CHECK(mb.writeCovers(covers), "writeCovers add 4 covers succeeds");

    CHECK(mb.readCover(Track::Cover::Front) == front1, "front cover read back");
    CHECK(mb.readCover(Track::Cover::Back) == back1, "back cover read back");
    CHECK(mb.readCover(Track::Cover::Artist) == artist, "artist cover read back");
    CHECK(mb.readCover(Track::Cover::Other) == other, "other cover read back");

    {
        QFile covXml{mb.xmlFilePath()};
        CHECK(covXml.open(QIODevice::ReadOnly), "open cover xml");
        const QString txt = QString::fromUtf8(covXml.readAll());
        CHECK(txt.contains(u"<albumart id=\"0\">"_s), "Other mapped to albumart id=0");
        CHECK(txt.contains(u"<albumart id=\"3\">"_s), "Front mapped to albumart id=3");
        CHECK(txt.contains(u"<albumart id=\"4\">"_s), "Back mapped to albumart id=4");
        CHECK(txt.contains(u"<albumart id=\"8\">"_s), "Artist mapped to albumart id=8");
    }

    // Replace Front and delete Back
    const QByteArray front2 = QByteArrayLiteral("FRONT_IMG_2_REPLACED");
    TrackCovers update;
    update[Track::Cover::Front] = {.mimeType = u"image/jpeg"_s, .data = front2};
    update[Track::Cover::Back]  = {.mimeType = {}, .data = {}};
    CHECK(mb.writeCovers(update), "writeCovers replace+delete succeeds");

    CHECK(mb.readCover(Track::Cover::Front) == front2, "front cover replaced");
    CHECK(mb.readCover(Track::Cover::Back).isEmpty(), "back cover deleted");
    CHECK(mb.readCover(Track::Cover::Artist) == artist, "untouched artist cover preserved");
    CHECK(mb.readCover(Track::Cover::Other) == other, "untouched other cover preserved");
}

void testLinked2ChMchAndBugFixes()
{
    QTemporaryDir dir;
    CHECK(dir.isValid(), "temp dir valid");

    const QString mbDir = dir.filePath(u"sacd_metabase"_s);

    // Asymmetric disc (2 stereo, 1 multi) must NOT link.
    const SacdDisc asym = makeTwoAreaDisc(2, 1, u"0102030405060708090A0B0C0D0E0F10"_s);
    CHECK(SacdMetabase::linkedXmlTrackId(asym, 1) == 0, "asymmetric disc does not link");

    // Symmetric 2CH/MCH disc (2 stereo + 2 multi => id 1<->3, 2<->4).
    const SacdDisc sym = makeTwoAreaDisc(2, 2, u"FEDCBA9876543210FEDCBA9876543210"_s);
    CHECK(SacdMetabase::linkedXmlTrackId(sym, 1) == 3, "track 1 links to 3");
    CHECK(SacdMetabase::linkedXmlTrackId(sym, 2) == 4, "track 2 links to 4");
    CHECK(SacdMetabase::linkedXmlTrackId(sym, 3) == 1, "track 3 links to 1");
    CHECK(SacdMetabase::linkedXmlTrackId(sym, 4) == 2, "track 4 links to 2");

    SacdMetabaseOptions opts;
    opts.metabaseDirOverride = mbDir;
    opts.linkedTags          = false; // seed MCH track 3 independently first
    const SacdMetabase mbUnlinked{sym, dir.filePath(u"sym.iso"_s), opts};

    // Seed track 3 (MCH track 1) with its own ReplayGain and mixed-case DR tags.
    Track mch1{dir.filePath(u"sym.iso"_s), 2}; // subsong 2 => xml id 3
    mch1.setTitle(u"Old MCH Title"_s);
    mch1.setRGTrackGain(-3.50F);
    mch1.setRGTrackPeak(0.75F);
    mch1.addExtraTag(u"DYNAMIC RANGE"_s, u"12"_s);
    mch1.addExtraTag(u"ALBUM DYNAMIC RANGE"_s, u"11"_s);
    CHECK(mbUnlinked.writeTrack(mch1, AudioReader::Metadata), "seed MCH track 3");

    // Also rewrite mixed-case "album dynamic range" in raw XML to ensure case-insensitive matching on read/delete.
    {
        QFile f{mbUnlinked.xmlFilePath()};
        CHECK(f.open(QIODevice::ReadOnly), "read seeded xml");
        QString txt = QString::fromUtf8(f.readAll());
        f.close();
        txt.replace(u"name=\"ALBUM DYNAMIC RANGE\""_s, u"name=\"album dynamic range\""_s);
        CHECK(f.open(QIODevice::WriteOnly | QIODevice::Truncate), "rewrite mixed-case DR xml");
        f.write(txt.toUtf8());
    }

    // Now edit stereo track 1 (subsong 0 => xml id 1) with linkedTags=true.
    opts.linkedTags = true;
    const SacdMetabase mbLinked{sym, dir.filePath(u"sym.iso"_s), opts};

    Track st1{dir.filePath(u"sym.iso"_s), 0};
    st1.setTitle(u"Synced Title"_s);
    st1.setArtists({u"Synced Artist"_s});
    st1.setRGTrackGain(-7.25F);
    st1.setRGTrackPeak(0.99F);
    st1.addExtraTag(u"DYNAMIC RANGE"_s, u"14"_s);
    st1.addExtraTag(u"ALBUM DYNAMIC RANGE"_s, u"13"_s);
    st1.addExtraTag(u"CUSTOM"_s, u"Shared"_s);
    CHECK(mbLinked.writeTrack(st1, AudioReader::Metadata), "write stereo track 1 with linkedTags=true");

    // Verify stereo track 1 got its own RG and DR tags.
    Track readSt1{dir.filePath(u"sym.iso"_s), 0};
    CHECK(mbLinked.readTrack(readSt1), "read stereo track 1");
    CHECK(readSt1.title() == "Synced Title"_L1, "stereo title updated");
    CHECK(std::abs(readSt1.rgTrackGain() - (-7.25F)) < 0.005F, "stereo RG updated");
    CHECK(readSt1.extraTag(u"DYNAMIC RANGE"_s) == (QStringList{u"14"_s}), "stereo DR updated");

    // Verify linked MCH track 3 got synced normal tags, preserved its OWN DR/album DR and OWN ReplayGain!
    Track readMch1{dir.filePath(u"sym.iso"_s), 2};
    CHECK(mbLinked.readTrack(readMch1), "read linked MCH track 3");
    CHECK(readMch1.title() == "Synced Title"_L1, "linked MCH title synced");
    CHECK(readMch1.artists() == (QStringList{u"Synced Artist"_s}), "linked MCH artist synced");
    CHECK(readMch1.extraTag(u"CUSTOM"_s) == (QStringList{u"Shared"_s}), "linked MCH custom tag synced");
    CHECK(readMch1.extraTag(u"DYNAMIC RANGE"_s) == (QStringList{u"12"_s}),
          "linked MCH DYNAMIC RANGE preserved (bug 1 & 3 fix)");
    CHECK(readMch1.extraTag(u"ALBUM DYNAMIC RANGE"_s) == (QStringList{u"11"_s}),
          "linked MCH mixed-case album dynamic range preserved (bug 1 & 3 fix)");
    CHECK(readMch1.hasTrackGain() && std::abs(readMch1.rgTrackGain() - (-3.50F)) < 0.005F,
          "linked MCH ReplayGain gain NOT overwritten");
    CHECK(readMch1.hasTrackPeak() && std::abs(readMch1.rgTrackPeak() - 0.75F) < 1e-5F,
          "linked MCH ReplayGain peak NOT overwritten");

    // Playcount is per-stream: updating stereo track 1 playCount must NOT clobber MCH track 3 playCount.
    Track mchPc{dir.filePath(u"sym.iso"_s), 2};
    mchPc.setPlayCount(9);
    CHECK(mbUnlinked.writeTrack(mchPc, AudioReader::Playcount), "seed MCH playcount");
    Track stPc{dir.filePath(u"sym.iso"_s), 0};
    stPc.setPlayCount(2);
    CHECK(mbLinked.writeTrack(stPc, AudioReader::Playcount), "write stereo playcount with linkedTags=true");
    Track checkMchPc{dir.filePath(u"sym.iso"_s), 2};
    CHECK(mbLinked.readTrack(checkMchPc) && checkMchPc.playCount() == 9,
          "linked MCH playcount NOT overwritten by stereo playcount");

    // Bug 2 fix: empty <track id="2"> removal must remove ONLY id="2" and NEVER id="1".
    Track st2{dir.filePath(u"sym.iso"_s), 1}; // xml id 2
    st2.setTitle(u"Temp Track 2"_s);
    CHECK(mbUnlinked.writeTrack(st2, AudioReader::Metadata), "write track 2");

    Track emptySt2{dir.filePath(u"sym.iso"_s), 1}; // no meta, no RG
    CHECK(mbUnlinked.writeTrack(emptySt2, AudioReader::Metadata), "clear track 2");

    QFile f{mbUnlinked.xmlFilePath()};
    CHECK(f.open(QIODevice::ReadOnly), "open xml after clearing track 2");
    const QString xmlAfterClear = QString::fromUtf8(f.readAll());
    CHECK(!xmlAfterClear.contains(u"<track id=\"2\">"_s), "empty track id=2 removed");
    CHECK(xmlAfterClear.contains(u"<track id=\"1\">"_s), "track id=1 still present (bug 2 fix)");

    Track stillSt1{dir.filePath(u"sym.iso"_s), 0};
    CHECK(mbLinked.readTrack(stillSt1) && stillSt1.title() == "Synced Title"_L1, "track 1 metadata intact");
}

void testStoreTagsWithIsoOneWayCopy()
{
    QTemporaryDir dir;
    CHECK(dir.isValid(), "temp dir valid");

    const QString mbDir   = dir.filePath(u"sacd_metabase"_s);
    const QString isoPath = dir.filePath(u"My.Album.v2.iso"_s);
    const QString sidecar = dir.filePath(u"My.Album.v2.xml"_s);
    const SacdDisc disc   = makeTwoAreaDisc(1, 0, u"00112233445566778899AABBCCDDEEFF"_s);

    // 1. Write initial metadata to profile XML (storeTagsWithIso = false).
    SacdMetabaseOptions profileOpts;
    profileOpts.metabaseDirOverride = mbDir;
    profileOpts.storeTagsWithIso    = false;
    const SacdMetabase mbProfile{disc, isoPath, profileOpts};

    Track t{isoPath, 0};
    t.setTitle(u"From Profile"_s);
    CHECK(mbProfile.writeTrack(t, AudioReader::Metadata), "write to profile XML");
    CHECK(QFileInfo::exists(mbProfile.profileXmlFilePath()), "profile XML exists");
    CHECK(!QFileInfo::exists(sidecar), "sidecar XML does not exist yet");

    // 2. Enable storeTagsWithIso: resolves to My.Album.v2.xml, performs one-way copy from profile XML.
    SacdMetabaseOptions sidecarOpts;
    sidecarOpts.metabaseDirOverride = mbDir;
    sidecarOpts.storeTagsWithIso    = true;
    const SacdMetabase mbSidecar{disc, isoPath, sidecarOpts};
    CHECK(mbSidecar.xmlFilePath() == sidecar, "sidecar path preserves dots in completeBaseName");

    Track readSidecar{isoPath, 0};
    CHECK(mbSidecar.readTrack(readSidecar), "readTrack copies profile XML to sidecar and reads it");
    CHECK(readSidecar.title() == "From Profile"_L1, "copied metadata read from sidecar");
    CHECK(QFileInfo::exists(sidecar), "sidecar XML was created via one-way copy");
    CHECK(QFileInfo::exists(mbProfile.profileXmlFilePath()), "profile XML remains intact");

    // 3. Subsequent writes update ONLY sidecar XML, leaving profile XML untouched.
    readSidecar.setTitle(u"Edited In Sidecar"_s);
    CHECK(mbSidecar.writeTrack(readSidecar, AudioReader::Metadata), "write to sidecar XML");

    Track verifySidecar{isoPath, 0};
    CHECK(mbSidecar.readTrack(verifySidecar) && verifySidecar.title() == "Edited In Sidecar"_L1,
          "sidecar reflects edited title");

    Track verifyProfile{isoPath, 0};
    CHECK(mbProfile.readTrack(verifyProfile) && verifyProfile.title() == "From Profile"_L1,
          "profile XML still has original title");
}

void testSafetyGuardsAndStatClearing()
{
    QTemporaryDir dir;
    CHECK(dir.isValid(), "temp dir valid");

    const QString md5     = u"ABCDEF0123456789ABCDEF0123456789"_s;
    const SacdDisc disc   = makeTwoAreaDisc(1, 0, md5);
    const QString isoPath = dir.filePath(u"Guard.iso"_s);
    const QString xmlPath = dir.filePath(u"Guard.xml"_s);

    SacdMetabaseOptions opts;
    opts.metabaseDirOverride = dir.filePath(u"sacd_metabase"_s);
    opts.storeTagsWithIso    = true;
    const SacdMetabase mb{disc, isoPath, opts};

    Track t{isoPath, 0};
    t.setTitle(u"Attempted Write"_s);
    TrackCovers cov;
    cov[Track::Cover::Front] = {.mimeType = u"image/jpeg"_s, .data = QByteArrayLiteral("IMG")};

    const auto assertRefusedUntouched = [&](const QByteArray& content, const char* label) {
        {
            QFile f{xmlPath};
            CHECK(f.open(QIODevice::WriteOnly | QIODevice::Truncate), label);
            f.write(content);
        }
        CHECK(!mb.writeTrack(t, AudioReader::Metadata), label);
        CHECK(!mb.writeCovers(cov), label);
        QFile f{xmlPath};
        CHECK(f.open(QIODevice::ReadOnly) && f.readAll() == content, label);
    };

    // 1. Malformed XML
    assertRefusedUntouched(QByteArrayLiteral("<root><store id=\"broken"), "malformed XML refused without corruption");
    Track readMalformed{isoPath, 0};
    CHECK(!mb.readTrack(readMalformed), "readTrack returns false on malformed XML");

    // 2. Unrelated XML with no <store> element
    assertRefusedUntouched(QByteArrayLiteral("<?xml version=\"1.0\"?><album><title>Other App</title></album>"),
                           "unrelated XML without <store> refused");

    // 3. Foreign <store id="...">
    assertRefusedUntouched(
        QByteArrayLiteral("<?xml version=\"1.0\"?><root><store id=\"00000000000000000000000000000000\" "
                          "type=\"SACD\" version=\"1.2\"/></root>"),
        "foreign <store id> refused");

    // 4. Multi-store XML containing both matching and foreign <store>
    assertRefusedUntouched(
        QByteArrayLiteral("<?xml version=\"1.0\"?><root>"
                          "<store id=\"ABCDEF0123456789ABCDEF0123456789\" type=\"SACD\" version=\"1.2\"/>"
                          "<store id=\"00000000000000000000000000000000\" type=\"SACD\" version=\"1.2\"/>"
                          "</root>"),
        "multi-store XML refused");

    // 5. Clearing rating (0) and playCount (0) removes them from XML.
    QFile::remove(xmlPath);
    Track statTrack{isoPath, 0};
    statTrack.setTitle(u"Stats"_s);
    statTrack.setRating(0.8F);
    statTrack.setPlayCount(4);
    CHECK(mb.writeTrack(statTrack, AudioReader::Metadata | AudioReader::Rating | AudioReader::Playcount),
          "write metadata + rating + playcount");

    statTrack.setRating(0.0F);
    statTrack.setPlayCount(0);
    CHECK(mb.writeTrack(statTrack, AudioReader::Rating | AudioReader::Playcount), "clear rating + playcount");

    Track statReload{isoPath, 0};
    CHECK(mb.readTrack(statReload), "reload after clearing stats");
    CHECK(statReload.title() == "Stats"_L1, "title preserved after clearing stats");
    CHECK(statReload.rating() <= 0.0F, "rating cleared");
    CHECK(statReload.playCount() == 0, "playcount cleared");
}

void testRatingInterop()
{
    QTemporaryDir dir;
    CHECK(dir.isValid(), "temp dir valid");

    const QString md5     = u"1234567890ABCDEF1234567890ABCDEF"_s;
    const SacdDisc disc   = makeTwoAreaDisc(4, 4, md5);
    const QString isoPath = dir.filePath(u"RatingInterop.iso"_s);

    SacdMetabaseOptions opts;
    opts.metabaseDirOverride = dir.filePath(u"sacd_metabase"_s);
    opts.linkedTags          = true;
    const SacdMetabase mb{disc, isoPath, opts};

    // 1. Read compatibility for legacy/external rating scales (0..1, 1..5, 5..10, 10..100),
    //    fmps_rating, precedence (fmps_rating beats rating in either order), and fallback on invalid fmps_rating.
    const QString interopXml = uR"(<?xml version="1.0" encoding="utf-8"?>
<root><store id="1234567890ABCDEF1234567890ABCDEF" type="SACD" version="1.2">
  <track id="1">
    <meta name="title" value="Scale 1-5"/>
    <meta name="rating" value="4"/>
  </track>
  <track id="2">
    <meta name="rating" value="0.8"/>
  </track>
  <track id="3">
    <meta name="rating" value="7"/>
  </track>
  <track id="4">
    <meta name="rating" value="85"/>
  </track>
  <track id="5">
    <meta name="fmps_rating" value="0.9"/>
    <meta name="rating" value="3"/>
  </track>
  <track id="6">
    <meta name="rating" value="3"/>
    <meta name="FMPS_RATING" value="0.7"/>
  </track>
  <track id="7">
    <meta name="fmps_rating" value="invalid"/>
    <meta name="rating" value="4"/>
  </track>
  <track id="8">
    <meta name="title" value="Linked Legacy Rating"/>
    <meta name="rating" value="5"/>
  </track>
</store></root>)"_s;

    CHECK(QDir().mkpath(opts.metabaseDirOverride), "create metabase dir");
    {
        QFile f{mb.xmlFilePath()};
        CHECK(f.open(QIODevice::WriteOnly | QIODevice::Truncate), "write rating interop xml");
        f.write(interopXml.toUtf8());
    }

    auto readRating = [&](int subsong) -> std::optional<float> {
        Track t{isoPath, subsong};
        if(!mb.readTrack(t)) {
            return std::nullopt;
        }
        return t.rating();
    };
    auto hasRating = [&](int subsong, float expected) {
        const auto r = readRating(subsong);
        return r.has_value() && std::abs(*r - expected) < 0.005F;
    };

    CHECK(hasRating(0, 0.8F), "reads 1..5 rating=4 as 0.8");
    CHECK(hasRating(1, 0.8F), "reads 0..1 rating=0.8 as 0.8");
    CHECK(hasRating(2, 0.7F), "reads 5..10 rating=7 as 0.7");
    CHECK(hasRating(3, 0.85F), "reads 10..100 rating=85 as 0.85");
    CHECK(hasRating(4, 0.9F), "fmps_rating takes precedence over following rating");
    CHECK(hasRating(5, 0.7F), "FMPS_RATING takes precedence over preceding rating");
    CHECK(hasRating(6, 0.8F), "invalid fmps_rating falls back to valid rating");

    // 2. Updating rating on a track that previously stored name="rating" removes stale "rating"
    //    and writes name="fmps_rating" (preserving half-stars, e.g. 0.7 = 3.5 stars) on both linked tracks.
    Track upd{isoPath, 0}; // xml id 1, linked to xml id 5
    upd.setRating(0.7F);
    CHECK(mb.writeTrack(upd, AudioReader::Rating), "update rating on legacy track 1");

    CHECK(hasRating(0, 0.7F), "track 1 reloads updated half-star rating 0.7");
    CHECK(hasRating(4, 0.7F), "linked track 5 reloads updated half-star rating 0.7");

    {
        QFile f{mb.xmlFilePath()};
        CHECK(f.open(QIODevice::ReadOnly), "read updated xml");
        const QString xml = QString::fromUtf8(f.readAll());
        for(const int xmlId : {1, 5}) {
            const qsizetype pos = xml.indexOf(u"<track id=\"%1\">"_s.arg(xmlId));
            const qsizetype end = xml.indexOf(u"</track>"_s, pos);
            CHECK(pos >= 0 && end > pos, "locate updated track block");
            const QString block = xml.mid(pos, end - pos);
            CHECK(block.contains(u"name=\"fmps_rating\" value=\"0.7\""_s), "updated track wrote fmps_rating=0.7");
            CHECK(!block.contains(u"name=\"rating\""_s), "updated track removed stale rating attribute");
        }
    }

    // 3. Clearing rating on a track that previously stored legacy name="rating" (track 4 / linked track 8)
    //    removes stale rating from both tracks without leaving a residual value.
    Track clr{isoPath, 3}; // xml id 4, linked to xml id 8
    clr.setRating(0.0F);
    CHECK(mb.writeTrack(clr, AudioReader::Rating), "clear legacy rating on track 4");

    const auto cleared4 = readRating(3);
    CHECK(cleared4.has_value() && *cleared4 <= 0.0F, "track 4 legacy rating cleared");

    Track cleared8{isoPath, 7};
    CHECK(mb.readTrack(cleared8), "read linked track 8 after clearing rating");
    CHECK(cleared8.title() == "Linked Legacy Rating"_L1, "linked track 8 title preserved after clearing rating");
    CHECK(cleared8.rating() <= 0.0F, "linked track 8 legacy rating cleared");
}

void testSacdReaderRoundTrip(const QString& fixtureIsoPath)
{
    CHECK(!fixtureIsoPath.isEmpty() && QFileInfo::exists(fixtureIsoPath), "fixture ISO exists");

    QTemporaryDir dir;
    CHECK(dir.isValid(), "temp dir valid");

    const QString isoCopy = dir.filePath(u"Test.Disc.iso"_s);
    CHECK(QFile::copy(fixtureIsoPath, isoCopy), "copy fixture ISO into temp dir");

    FySettings settings;
    settings.setValue(QLatin1String{SettingAreaSelection}, static_cast<int>(AreaSelection::Both));
    settings.setValue(QLatin1String{SettingEditableTags}, true);
    settings.setValue(QLatin1String{SettingStoreTagsWithIso}, false);
    settings.setValue(QLatin1String{SettingLinkedTags}, true);

    QFile isoFile{isoCopy};
    CHECK(isoFile.open(QIODevice::ReadWrite), "open copied ISO ReadWrite");

    AudioSource src;
    src.filepath = isoCopy;
    src.device   = &isoFile;

    SacdReader reader;
    CHECK(reader.canReadCover(), "SacdReader::canReadCover() == true");
    CHECK(reader.canWriteMetaData(), "SacdReader::canWriteMetaData() == true when EditableTags=true");
    CHECK(reader.canWriteCover(), "SacdReader::canWriteCover() == true when EditableTags=true");
    CHECK(reader.init(src), "SacdReader::init succeeds");
    CHECK(reader.subsongCount() == 3, "basic_2048.iso has 3 subsongs");

    // Initial read: TOC metadata, empty cover (for folder cover fallback), no XML created yet.
    Track t0{isoCopy, 0};
    CHECK(reader.readTrack(src, t0), "initial readTrack succeeds");
    CHECK(t0.title() == "Alpha tone"_L1, "initial title comes from Scarletbook TOC");
    CHECK(reader.readCover(src, t0, Track::Cover::Front).isEmpty(), "initial readCover returns empty for fallback");

    // Write Metadata + ReplayGain + custom tag via SacdReader.
    Track edited = t0;
    edited.setTitle(u"Alpha Edited"_s);
    edited.setArtists({u"Artist One"_s, u"Artist Two"_s});
    edited.setRGTrackGain(-4.25F);
    edited.setRGTrackPeak(0.912345F);
    edited.addExtraTag(u"MOOD"_s, u"Calm"_s);
    CHECK(reader.writeTrack(src, edited, AudioReader::Metadata), "SacdReader::writeTrack(Metadata) succeeds");

    Track reread0{isoCopy, 0};
    CHECK(reader.readTrack(src, reread0), "readTrack after Metadata write succeeds");
    CHECK(reread0.title() == "Alpha Edited"_L1, "XML title overlays TOC");
    CHECK(reread0.artists() == (QStringList{u"Artist One"_s, u"Artist Two"_s}), "XML artists overlay TOC");
    CHECK(reread0.hasTrackGain() && std::abs(reread0.rgTrackGain() - (-4.25F)) < 0.005F, "XML RG gain read");
    CHECK(reread0.extraTag(u"MOOD"_s) == (QStringList{u"Calm"_s}), "XML extra tag read");
    CHECK(reread0.extraTag(u"SACD_AREA"_s) == (QStringList{u"Stereo"_s}), "derived SACD_AREA still present");
    CHECK(reread0.sampleRate() == SacdDsdRate, "technical sampleRate preserved");

    // Rating-only write preserves Metadata & RG.
    Track ratingTrack{isoCopy, 0};
    ratingTrack.setTitle(u"Ignored Title"_s);
    ratingTrack.setRating(0.8F);
    CHECK(reader.writeTrack(src, ratingTrack, AudioReader::Rating), "SacdReader::writeTrack(Rating) succeeds");

    Track reread1{isoCopy, 0};
    CHECK(reader.readTrack(src, reread1), "readTrack after Rating write");
    CHECK(reread1.title() == "Alpha Edited"_L1, "Rating write preserved title");
    CHECK(std::abs(reread1.rating() - 0.8F) < 0.01F, "Rating read back");

    // Playcount-only write preserves Metadata, RG, and Rating.
    Track pcTrack{isoCopy, 0};
    pcTrack.setPlayCount(5);
    CHECK(reader.writeTrack(src, pcTrack, AudioReader::Playcount), "SacdReader::writeTrack(Playcount) succeeds");

    Track reread2{isoCopy, 0};
    CHECK(reader.readTrack(src, reread2), "readTrack after Playcount write");
    CHECK(reread2.title() == "Alpha Edited"_L1, "Playcount write preserved title");
    CHECK(std::abs(reread2.rating() - 0.8F) < 0.01F, "Playcount write preserved rating");
    CHECK(reread2.playCount() == 5, "Playcount read back");

    // Clearing TOC-populated fields (date, LABEL, ISRC) must persist across reload instead of reverting to TOC.
    CHECK(!reread2.date().isEmpty(), "fixture ISO has TOC date");
    CHECK(!reread2.extraTag(u"ISRC"_s).isEmpty(), "fixture ISO has TOC ISRC");
    Track clearedToc = reread2;
    clearedToc.setDate({});
    clearedToc.setYear(0);
    clearedToc.setComment({});
    clearedToc.removeExtraTag(u"ISRC"_s);
    clearedToc.removeExtraTag(u"LABEL"_s);
    CHECK(reader.writeTrack(src, clearedToc, AudioReader::Metadata), "writeTrack clearing TOC fields succeeds");

    Track rereadCleared{isoCopy, 0};
    CHECK(reader.readTrack(src, rereadCleared), "readTrack after clearing TOC fields");
    CHECK(rereadCleared.title() == "Alpha Edited"_L1, "kept title intact after clearing TOC fields");
    CHECK(rereadCleared.date().isEmpty() && rereadCleared.year() == 0, "cleared TOC date stays empty on reload");
    CHECK(rereadCleared.comment().isEmpty(), "cleared TOC comment stays empty on reload");
    CHECK(rereadCleared.extraTag(u"ISRC"_s).isEmpty(), "cleared TOC ISRC stays empty on reload");
    CHECK(rereadCleared.extraTag(u"LABEL"_s).isEmpty(), "cleared TOC LABEL stays empty on reload");

    // writeCover: add, replace, delete.
    const QByteArray coverFront1 = QByteArrayLiteral("SACD_FRONT_1");
    const QByteArray coverBack1  = QByteArrayLiteral("SACD_BACK_1");
    TrackCovers addCovers;
    addCovers[Track::Cover::Front] = {.mimeType = u"image/jpeg"_s, .data = coverFront1};
    addCovers[Track::Cover::Back]  = {.mimeType = u"image/png"_s, .data = coverBack1};
    CHECK(reader.writeCover(src, reread2, addCovers, AudioReader::Metadata), "SacdReader::writeCover add succeeds");
    CHECK(reader.readCover(src, reread2, Track::Cover::Front) == coverFront1, "SacdReader::readCover Front");
    CHECK(reader.readCover(src, reread2, Track::Cover::Back) == coverBack1, "SacdReader::readCover Back");

    const QByteArray coverFront2 = QByteArrayLiteral("SACD_FRONT_2");
    TrackCovers modCovers;
    modCovers[Track::Cover::Front] = {.mimeType = u"image/jpeg"_s, .data = coverFront2};
    modCovers[Track::Cover::Back]  = {.mimeType = {}, .data = {}};
    CHECK(reader.writeCover(src, reread2, modCovers, AudioReader::Metadata), "SacdReader::writeCover replace/delete");
    CHECK(reader.readCover(src, reread2, Track::Cover::Front) == coverFront2, "Front replaced");
    CHECK(reader.readCover(src, reread2, Track::Cover::Back).isEmpty(), "Back deleted");

    // StoreTagsWithIso = true: migrates profile XML to Test.Disc.xml alongside ISO.
    settings.setValue(QLatin1String{SettingStoreTagsWithIso}, true);
    Track rereadSidecar{isoCopy, 0};
    CHECK(reader.readTrack(src, rereadSidecar), "readTrack with StoreTagsWithIso=true");
    CHECK(rereadSidecar.title() == "Alpha Edited"_L1, "migrated sidecar retains edited title");
    CHECK(QFileInfo::exists(dir.filePath(u"Test.Disc.xml"_s)), "Test.Disc.xml created next to ISO");

    // EditableTags = false: rejects writes and reads pure TOC without XML overlay.
    settings.setValue(QLatin1String{SettingEditableTags}, false);
    CHECK(reader.canReadCover(), "canReadCover remains true when EditableTags=false");
    CHECK(!reader.canWriteMetaData(), "canWriteMetaData == false when EditableTags=false");
    CHECK(!reader.canWriteCover(), "canWriteCover == false when EditableTags=false");

    Track blocked{isoCopy, 0};
    blocked.setTitle(u"Must Not Save"_s);
    CHECK(!reader.writeTrack(src, blocked, AudioReader::Metadata), "writeTrack rejected when EditableTags=false");
    CHECK(!reader.writeCover(src, blocked, addCovers, AudioReader::Metadata),
          "writeCover rejected when EditableTags=false");

    Track tocOnly{isoCopy, 0};
    CHECK(reader.readTrack(src, tocOnly), "readTrack succeeds when EditableTags=false");
    CHECK(tocOnly.title() == "Alpha tone"_L1, "TOC title returned when EditableTags=false");
    CHECK(reader.readCover(src, tocOnly, Track::Cover::Front).isEmpty(),
          "readCover returns empty when EditableTags=false");

    // Restore default settings
    settings.setValue(QLatin1String{SettingEditableTags}, true);
    settings.setValue(QLatin1String{SettingStoreTagsWithIso}, false);
}

void testConcurrentWritesNoLostUpdates()
{
    QTemporaryDir dir;
    CHECK(dir.isValid(), "temp dir valid");

    constexpr int TrackCount = 8;
    const SacdDisc disc      = makeTwoAreaDisc(TrackCount, 0, u"2233445566778899AABBCCDDEEFF0011"_s);
    const QString isoPath    = dir.filePath(u"Concurrent.iso"_s);

    SacdMetabaseOptions opts;
    opts.metabaseDirOverride = dir.filePath(u"sacd_metabase"_s);
    opts.linkedTags          = false;

    const QByteArray frontData = QByteArrayLiteral("CONCURRENT_FRONT_COVER");
    const QByteArray backData  = QByteArrayLiteral("CONCURRENT_BACK_COVER");

    constexpr int TotalThreads = TrackCount + 4; // 8 track writers + 2 cover writers + 2 readers
    std::atomic<int> ready{0};
    std::atomic<bool> go{false};
    std::atomic<int> writeErrors{0};

    auto waitForStart = [&]() {
        ready.fetch_add(1, std::memory_order_acq_rel);
        while(!go.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
    };

    std::vector<std::thread> threads;
    threads.reserve(TotalThreads);

    for(int i = 0; i < TrackCount; ++i) {
        threads.emplace_back([&, i]() {
            const SacdMetabase mb{disc, isoPath, opts};
            Track t{isoPath, i};
            t.setTitle(u"Concurrent Track %1"_s.arg(i + 1));
            t.setRGTrackGain(-1.0F - static_cast<float>(i));
            t.addExtraTag(u"WORKER"_s, u"W%1"_s.arg(i + 1));

            waitForStart();
            if(!mb.writeTrack(t, AudioReader::Metadata)) {
                writeErrors.fetch_add(1, std::memory_order_relaxed);
            }
        });
    }

    threads.emplace_back([&]() {
        const SacdMetabase mb{disc, isoPath, opts};
        TrackCovers c;
        c[Track::Cover::Front] = {.mimeType = u"image/png"_s, .data = frontData};
        waitForStart();
        if(!mb.writeCovers(c)) {
            writeErrors.fetch_add(1, std::memory_order_relaxed);
        }
    });

    threads.emplace_back([&]() {
        const SacdMetabase mb{disc, isoPath, opts};
        TrackCovers c;
        c[Track::Cover::Back] = {.mimeType = u"image/png"_s, .data = backData};
        waitForStart();
        if(!mb.writeCovers(c)) {
            writeErrors.fetch_add(1, std::memory_order_relaxed);
        }
    });

    for(int r = 0; r < 2; ++r) {
        threads.emplace_back([&, r]() {
            const SacdMetabase mb{disc, isoPath, opts};
            waitForStart();
            for(int iter = 0; iter < 8; ++iter) {
                Track t{isoPath, (r + iter) % TrackCount};
                (void)mb.readTrack(t);
                (void)mb.readCover(Track::Cover::Front);
            }
        });
    }

    while(ready.load(std::memory_order_acquire) < TotalThreads) {
        std::this_thread::yield();
    }
    go.store(true, std::memory_order_release);

    for(auto& th : threads) {
        th.join();
    }

    CHECK(writeErrors.load() == 0, "all concurrent writeTrack/writeCovers calls succeeded");

    const SacdMetabase verifyMb{disc, isoPath, opts};
    for(int i = 0; i < TrackCount; ++i) {
        Track t{isoPath, i};
        CHECK(verifyMb.readTrack(t), "readTrack succeeds after concurrent writes");
        CHECK(t.title() == u"Concurrent Track %1"_s.arg(i + 1), "no lost track title update");
        CHECK(t.hasTrackGain() && std::abs(t.rgTrackGain() - (-1.0F - static_cast<float>(i))) < 0.01F,
              "no lost ReplayGain update");
        CHECK(t.extraTag(u"WORKER"_s) == (QStringList{u"W%1"_s.arg(i + 1)}), "no lost extra tag update");
    }

    CHECK(verifyMb.readCover(Track::Cover::Front) == frontData, "no lost Front cover update");
    CHECK(verifyMb.readCover(Track::Cover::Back) == backData, "no lost Back cover update");
}

void testConcurrentMigrationDoesNotClobberSidecar()
{
    QTemporaryDir dir;
    CHECK(dir.isValid(), "temp dir valid");

    const SacdDisc disc = makeTwoAreaDisc(2, 0, u"33445566778899AABBCCDDEEFF001122"_s);

    // 1. Race first-time migration (reader vs writer) across multiple iterations.
    for(int iter = 0; iter < 20; ++iter) {
        const QString subDir  = dir.filePath(u"iter_%1"_s.arg(iter));
        const QString mbDir   = subDir + u"/metabase"_s;
        const QString isoPath = subDir + u"/Album.iso"_s;
        const QString sidecar = subDir + u"/Album.xml"_s;
        CHECK(QDir().mkpath(subDir), "create iteration dir");

        SacdMetabaseOptions profileOpts;
        profileOpts.metabaseDirOverride = mbDir;
        profileOpts.storeTagsWithIso    = false;
        const SacdMetabase mbProfile{disc, isoPath, profileOpts};

        Track p0{isoPath, 0};
        p0.setTitle(u"Stale Profile Title"_s);
        CHECK(mbProfile.writeTrack(p0, AudioReader::Metadata), "seed profile track 0");
        Track p1{isoPath, 1};
        p1.setTitle(u"Profile Track 2"_s);
        CHECK(mbProfile.writeTrack(p1, AudioReader::Metadata), "seed profile track 1");
        CHECK(!QFileInfo::exists(sidecar), "sidecar absent before migration race");

        SacdMetabaseOptions sidecarOpts;
        sidecarOpts.metabaseDirOverride = mbDir;
        sidecarOpts.storeTagsWithIso    = true;

        constexpr int ReaderThreads = 4;
        constexpr int TotalThreads  = ReaderThreads + 1;
        std::atomic<int> ready{0};
        std::atomic<bool> go{false};
        std::atomic<int> writeErrors{0};

        auto waitForStart = [&]() {
            ready.fetch_add(1, std::memory_order_acq_rel);
            while(!go.load(std::memory_order_acquire)) {
                std::this_thread::yield();
            }
        };

        std::vector<std::thread> threads;
        threads.reserve(TotalThreads);

        threads.emplace_back([&]() {
            const SacdMetabase mb{disc, isoPath, sidecarOpts};
            Track fresh{isoPath, 0};
            fresh.setTitle(u"Fresh Sidecar Title"_s);
            waitForStart();
            if(!mb.writeTrack(fresh, AudioReader::Metadata)) {
                writeErrors.fetch_add(1, std::memory_order_relaxed);
            }
        });

        for(int r = 0; r < ReaderThreads; ++r) {
            threads.emplace_back([&]() {
                const SacdMetabase mb{disc, isoPath, sidecarOpts};
                waitForStart();
                for(int k = 0; k < 5; ++k) {
                    Track t{isoPath, 0};
                    (void)mb.readTrack(t);
                    (void)mb.readCover(Track::Cover::Front);
                }
            });
        }

        while(ready.load(std::memory_order_acquire) < TotalThreads) {
            std::this_thread::yield();
        }
        go.store(true, std::memory_order_release);

        for(auto& th : threads) {
            th.join();
        }

        CHECK(writeErrors.load() == 0, "migration race writer succeeded");
        CHECK(QFileInfo::exists(sidecar), "sidecar exists after migration race");

        const SacdMetabase verifySidecar{disc, isoPath, sidecarOpts};
        Track check0{isoPath, 0};
        CHECK(verifySidecar.readTrack(check0), "read sidecar track 0");
        CHECK(check0.title() == "Fresh Sidecar Title"_L1, "fresh sidecar write never clobbered by stale profile");

        Track check1{isoPath, 1};
        CHECK(verifySidecar.readTrack(check1), "read sidecar track 1");
        CHECK(check1.title() == "Profile Track 2"_L1, "other profile track migrated cleanly");

        Track checkProf{isoPath, 0};
        CHECK(mbProfile.readTrack(checkProf) && checkProf.title() == "Stale Profile Title"_L1,
              "profile XML left untouched");
    }

    // 2. Existing sidecar must never be clobbered by stale profile XML under concurrent reads/writes.
    const QString existDir = dir.filePath(u"existing"_s);
    const QString mbDir    = existDir + u"/metabase"_s;
    const QString isoPath  = existDir + u"/Existing.iso"_s;
    CHECK(QDir().mkpath(existDir), "create existing sidecar dir");

    SacdMetabaseOptions profOpts;
    profOpts.metabaseDirOverride = mbDir;
    profOpts.storeTagsWithIso    = false;
    const SacdMetabase mbProf{disc, isoPath, profOpts};
    Track stale{isoPath, 0};
    stale.setTitle(u"Stale Profile"_s);
    CHECK(mbProf.writeTrack(stale, AudioReader::Metadata), "seed stale profile");

    SacdMetabaseOptions sideOpts;
    sideOpts.metabaseDirOverride = mbDir;
    sideOpts.storeTagsWithIso    = true;
    const SacdMetabase mbSide{disc, isoPath, sideOpts};
    Track existing{isoPath, 0};
    existing.setTitle(u"Existing Sidecar"_s);
    CHECK(mbSide.writeTrack(existing, AudioReader::Metadata), "seed existing sidecar");

    std::atomic<bool> go{false};
    std::atomic<int> ready{0};
    std::atomic<int> writeErrors{0};
    std::vector<std::thread> threads;
    for(int i = 0; i < 4; ++i) {
        threads.emplace_back([&, i]() {
            const SacdMetabase mb{disc, isoPath, sideOpts};
            ready.fetch_add(1, std::memory_order_acq_rel);
            while(!go.load(std::memory_order_acquire)) {
                std::this_thread::yield();
            }
            if(i == 0) {
                Track t1{isoPath, 1};
                t1.setTitle(u"Sidecar Track 2"_s);
                if(!mb.writeTrack(t1, AudioReader::Metadata)) {
                    writeErrors.fetch_add(1, std::memory_order_relaxed);
                }
            }
            else {
                for(int k = 0; k < 5; ++k) {
                    Track t0{isoPath, 0};
                    (void)mb.readTrack(t0);
                }
            }
        });
    }
    while(ready.load(std::memory_order_acquire) < 4) {
        std::this_thread::yield();
    }
    go.store(true, std::memory_order_release);
    for(auto& th : threads) {
        th.join();
    }

    CHECK(writeErrors.load() == 0, "existing sidecar concurrent write succeeded");
    Track verify0{isoPath, 0};
    Track verify1{isoPath, 1};
    CHECK(mbSide.readTrack(verify0) && verify0.title() == "Existing Sidecar"_L1, "existing sidecar not clobbered");
    CHECK(mbSide.readTrack(verify1) && verify1.title() == "Sidecar Track 2"_L1, "sidecar track 2 updated");
}

void testMetabaseCacheBehavior()
{
    QTemporaryDir dir;
    CHECK(dir.isValid(), "temp dir valid");

    const SacdDisc disc   = makeTwoAreaDisc(3, 0, u"445566778899AABBCCDDEEFF00112233"_s);
    const QString isoPath = dir.filePath(u"Cached.iso"_s);

    SacdMetabaseOptions opts;
    opts.metabaseDirOverride = dir.filePath(u"sacd_metabase"_s);
    opts.storeTagsWithIso    = true;
    opts.linkedTags          = true;

    const SacdMetabase mb{disc, isoPath, opts};

    for(int i = 0; i < 3; ++i) {
        Track t{isoPath, i};
        t.setTitle(u"Cached Track %1"_s.arg(i + 1));
        CHECK(mb.writeTrack(t, AudioReader::Metadata), "seed cached track");
    }

    const QByteArray frontImg = QByteArrayLiteral("CACHE_FRONT_IMG");
    const QByteArray backImg  = QByteArrayLiteral("CACHE_BACK_IMG");
    TrackCovers covers;
    covers[Track::Cover::Front] = {.mimeType = u"image/png"_s, .data = frontImg};
    covers[Track::Cover::Back]  = {.mimeType = u"image/png"_s, .data = backImg};
    CHECK(mb.writeCovers(covers), "seed cached covers");

    SacdMetabaseCache cache;

    // 1. Sequential readTrack calls across 3 subsongs parse XML exactly once (tracks-only).
    for(int i = 0; i < 3; ++i) {
        Track t{isoPath, i};
        CHECK(mb.readTrack(t, &cache), "cached readTrack succeeds");
        CHECK(t.title() == u"Cached Track %1"_s.arg(i + 1), "cached track title matches");
    }
    CHECK(cache.parseCount() == 1, "3 sequential readTrack calls perform exactly 1 XML parse");

    // 2. readCover upgrades tracks-only cache with covers cleanly (parseCount == 2).
    CHECK(mb.readCover(Track::Cover::Front, &cache) == frontImg, "readCover works after tracks-only cached read");
    CHECK(cache.parseCount() == 2, "readCover upgrades tracks-only cache in 1 additional parse");

    // 3. Subsequent readCover and readTrack both hit the upgraded cache (no re-parse).
    CHECK(mb.readCover(Track::Cover::Back, &cache) == backImg, "second readCover hits upgraded cache");
    Track tAgain{isoPath, 1};
    CHECK(mb.readTrack(tAgain, &cache) && tAgain.title() == "Cached Track 2"_L1,
          "readTrack still hits cache after cover upgrade");
    CHECK(cache.parseCount() == 2, "no re-parse for subsequent cached readCover/readTrack");

    // 4. External XML modification changing size invalidates cache immediately.
    const QString xmlPath = mb.xmlFilePath();
    {
        QFile f{xmlPath};
        CHECK(f.open(QIODevice::ReadOnly), "read xml for size-change edit");
        QString txt = QString::fromUtf8(f.readAll());
        f.close();
        txt.replace(u"Cached Track 1"_s, u"Externally Modified Track 1"_s);
        CHECK(f.open(QIODevice::WriteOnly | QIODevice::Truncate), "write size-changed xml");
        f.write(txt.toUtf8());
    }
    Track afterSizeEdit{isoPath, 0};
    CHECK(mb.readTrack(afterSizeEdit, &cache), "readTrack after external size change");
    CHECK(afterSizeEdit.title() == "Externally Modified Track 1"_L1, "external size change reflected immediately");
    CHECK(cache.parseCount() == 3, "external size change triggered re-parse");

    // 5. External XML modification keeping the exact same size but advancing mtime invalidates cache immediately.
    {
        const QDateTime oldMtime = QFileInfo{xmlPath}.lastModified();
        QFile f{xmlPath};
        CHECK(f.open(QIODevice::ReadOnly), "read xml for mtime-only edit");
        QString txt = QString::fromUtf8(f.readAll());
        f.close();
        txt.replace(u"Cached Track 2"_s, u"MtimeB Track 2"_s); // exact same length (14 chars)
        CHECK(f.open(QIODevice::WriteOnly | QIODevice::Truncate), "write same-size xml");
        f.write(txt.toUtf8());
        CHECK(f.flush(), "flush same-size xml");
        CHECK(f.setFileTime(oldMtime.addSecs(2), QFileDevice::FileModificationTime), "bump xml mtime");
    }
    Track afterMtimeEdit{isoPath, 1};
    CHECK(mb.readTrack(afterMtimeEdit, &cache), "readTrack after same-size mtime change");
    CHECK(afterMtimeEdit.title() == "MtimeB Track 2"_L1, "mtime change reflected immediately");
    CHECK(cache.parseCount() == 4, "mtime change triggered re-parse");

    // 6. Toggling write-only linkedTags keeps the read cache warm (no re-parse).
    SacdMetabaseOptions altOpts = opts;
    altOpts.linkedTags          = !opts.linkedTags;
    const SacdMetabase mbAlt{disc, isoPath, altOpts};
    Track afterOptChange{isoPath, 2};
    CHECK(mbAlt.readTrack(afterOptChange, &cache) && afterOptChange.title() == "Cached Track 3"_L1,
          "readTrack after linkedTags toggle");
    CHECK(cache.parseCount() == 4, "linkedTags toggle reuses read cache without re-parse");
}

void testExtraMessageAndAreaCopyrightTombstones()
{
    QTemporaryDir dir;
    CHECK(dir.isValid(), "temp dir valid");

    SacdDisc disc                     = makeTwoAreaDisc(1, 0, u"5566778899AABBCCDDEEFF0011223344"_s);
    disc.areas[0].copyright           = u"Area Only Copyright"_s;
    disc.areas[0].tracks[0].extraMessage = u"Extra Only Comment"_s;

    const QString isoPath = dir.filePath(u"Tombstones.iso"_s);
    SacdMetabaseOptions opts;
    opts.metabaseDirOverride = dir.filePath(u"sacd_metabase"_s);
    const SacdMetabase mb{disc, isoPath, opts};

    // Keep title so the <track> node is preserved while clearing comment and COPYRIGHT.
    Track cleared{isoPath, 0};
    cleared.setTitle(u"Kept Title"_s);
    CHECK(mb.writeTrack(cleared, AudioReader::Metadata), "writeTrack with cleared extraMessage and area.copyright");

    // Simulate reload from Scarletbook TOC followed by XML metabase overlay.
    Track reloaded{isoPath, 0};
    reloaded.setTitle(disc.areas[0].tracks[0].title);
    reloaded.setComment(disc.areas[0].tracks[0].extraMessage);
    reloaded.addExtraTag(u"COPYRIGHT"_s, disc.areas[0].copyright);
    CHECK(mb.readTrack(reloaded), "readTrack applies extraMessage and area.copyright tombstones");
    CHECK(reloaded.title() == "Kept Title"_L1, "non-cleared title preserved");
    CHECK(reloaded.comment().isEmpty(), "cleared comment sourced from extraMessage stays empty on reload");
    CHECK(reloaded.extraTag(u"COPYRIGHT"_s).isEmpty(),
          "cleared COPYRIGHT sourced from area.copyright stays empty on reload");
}

void testSacdReaderCache(const QString& fixtureIsoPath)
{
    CHECK(!fixtureIsoPath.isEmpty() && QFileInfo::exists(fixtureIsoPath), "fixture ISO exists");

    QTemporaryDir dir;
    CHECK(dir.isValid(), "temp dir valid");

    const QString isoCopy = dir.filePath(u"CacheTest.iso"_s);
    const QString xmlPath = dir.filePath(u"CacheTest.xml"_s);
    CHECK(QFile::copy(fixtureIsoPath, isoCopy), "copy fixture ISO");

    FySettings settings;
    settings.setValue(QLatin1String{SettingAreaSelection}, static_cast<int>(AreaSelection::Both));
    settings.setValue(QLatin1String{SettingEditableTags}, true);
    settings.setValue(QLatin1String{SettingStoreTagsWithIso}, true);
    settings.setValue(QLatin1String{SettingLinkedTags}, false);

    QFile isoFile{isoCopy};
    CHECK(isoFile.open(QIODevice::ReadOnly), "open copied ISO");

    AudioSource src;
    src.filepath = isoCopy;
    src.device   = &isoFile;

    SacdReader reader;
    CHECK(reader.init(src), "SacdReader::init succeeds");
    CHECK(reader.subsongCount() == 3, "fixture has 3 subsongs");

    // Seed all 3 subsongs and a Front cover.
    const QStringList initialTitles{u"Sub0_AAA"_s, u"Sub1_AAA"_s, u"Sub2_AAA"_s};
    for(int i = 0; i < 3; ++i) {
        Track t{isoCopy, i};
        t.setTitle(initialTitles[i]);
        CHECK(reader.writeTrack(src, t, AudioReader::Metadata), "seed subsong title");
    }
    const QByteArray coverA = QByteArrayLiteral("COVER_AAA");
    TrackCovers seedCovers;
    seedCovers[Track::Cover::Front] = {.mimeType = u"image/png"_s, .data = coverA};
    CHECK(reader.writeCover(src, Track{isoCopy, 0}, seedCovers, AudioReader::Metadata), "seed Front cover");

    // Re-init resets cache; sequential readTrack across all 3 subsongs returns accurate tags.
    CHECK(reader.init(src), "SacdReader::init resets cache");
    for(int i = 0; i < 3; ++i) {
        Track t{isoCopy, i};
        CHECK(reader.readTrack(src, t), "cached SacdReader::readTrack succeeds");
        CHECK(t.title() == initialTitles[i], "sequential readTrack returns accurate tag");
    }

    // readCover works cleanly immediately after tracks-only cached readTrack calls.
    CHECK(reader.readCover(src, Track{isoCopy, 0}, Track::Cover::Front) == coverA,
          "SacdReader::readCover succeeds after tracks-only cached reads");

    // writeTrack invalidates cache immediately (even for a same-length title within the same millisecond).
    Track updated0{isoCopy, 0};
    updated0.setTitle(u"Sub0_BBB"_s);
    CHECK(reader.writeTrack(src, updated0, AudioReader::Metadata), "writeTrack same-length update");

    Track verify0{isoCopy, 0};
    CHECK(reader.readTrack(src, verify0), "readTrack after writeTrack");
    CHECK(verify0.title() == "Sub0_BBB"_L1, "writeTrack invalidated SacdReader cache immediately");

    // writeCover invalidates cache immediately (even for a same-length cover within the same millisecond).
    const QByteArray coverB = QByteArrayLiteral("COVER_BBB");
    TrackCovers modCovers;
    modCovers[Track::Cover::Front] = {.mimeType = u"image/png"_s, .data = coverB};
    CHECK(reader.writeCover(src, verify0, modCovers, AudioReader::Metadata), "writeCover same-length update");
    CHECK(reader.readCover(src, verify0, Track::Cover::Front) == coverB,
          "writeCover invalidated SacdReader cache immediately");

    // External XML modification invalidates cache immediately.
    CHECK(QFileInfo::exists(xmlPath), "sidecar XML exists");
    {
        QFile f{xmlPath};
        CHECK(f.open(QIODevice::ReadOnly), "read sidecar XML for external edit");
        QString txt = QString::fromUtf8(f.readAll());
        f.close();
        txt.replace(u"Sub1_AAA"_s, u"Sub1_EXTERNAL_MODIFIED"_s);
        CHECK(f.open(QIODevice::WriteOnly | QIODevice::Truncate), "write externally modified sidecar XML");
        f.write(txt.toUtf8());
    }

    Track verify1{isoCopy, 1};
    CHECK(reader.readTrack(src, verify1), "readTrack after external XML edit");
    CHECK(verify1.title() == "Sub1_EXTERNAL_MODIFIED"_L1,
          "external XML modification invalidated SacdReader cache immediately");

    // Restore default settings.
    settings.setValue(QLatin1String{SettingStoreTagsWithIso}, false);
    settings.setValue(QLatin1String{SettingLinkedTags}, true);
}
} // namespace

int main(int argc, char** argv)
{
    QTemporaryDir tempEnv;
    if(!tempEnv.isValid()) {
        qWarning() << "Failed to create temp env dir";
        return 1;
    }
    qputenv("XDG_CONFIG_HOME", tempEnv.filePath(u"config"_s).toUtf8());
    qputenv("XDG_DATA_HOME", tempEnv.filePath(u"data"_s).toUtf8());

    QCoreApplication app(argc, argv);
    QCoreApplication::setOrganizationName(u"fooyin-test"_s);
    QCoreApplication::setApplicationName(u"fooyin-test"_s);

    const QString fixtureIso = (argc > 1) ? QString::fromLocal8Bit(argv[1]) : QString{};

    testDefaultSettings();
    testMissingFileReadDoesNotCreateXml();
    testParseRawFooInputSacdXmlAndPreserveUnknownNodes();
    testReplayGainWriteOptionsAndExtraTags();
    testCoverWriteReplaceDelete();
    testLinked2ChMchAndBugFixes();
    testStoreTagsWithIsoOneWayCopy();
    testSafetyGuardsAndStatClearing();
    testRatingInterop();
    testConcurrentWritesNoLostUpdates();
    testConcurrentMigrationDoesNotClobberSidecar();
    testMetabaseCacheBehavior();
    testExtraMessageAndAreaCopyrightTombstones();
    if(!fixtureIso.isEmpty()) {
        testSacdReaderRoundTrip(fixtureIso);
        testSacdReaderCache(fixtureIso);
    }

    if(g_failures > 0) {
        qWarning() << g_failures << "test(s) failed";
        return 1;
    }

    qInfo() << "test_metabase: ALL PASSED";
    return 0;
}
