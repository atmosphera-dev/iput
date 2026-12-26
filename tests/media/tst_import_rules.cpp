// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/import_rules.h"
#include "media/probe.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest>

#include <array>

using namespace iput::core;
using namespace Qt::StringLiterals;

namespace {

// One row per version of the rules. A remembered refusal is only as good as the rules it was made
// by, so never edit a row: raise importRulesVersion and add one.
struct Rules {
    int version;
    QByteArrayView digest;
};
constexpr std::array history{
    Rules{1, "3dcec71b787519f8937bd6610973e1441f3a1246aaeb7cc59a39dcad0822c6d9"},
};

QJsonObject audio(const QString &codec, const QString &profile = {}, int channels = 2,
                  int rate = 44100, int bitRate = 128000, int index = 0, bool isDefault = false) {
    return {{u"index"_s, index},
            {u"codec_type"_s, u"audio"_s},
            {u"codec_name"_s, codec},
            {u"profile"_s, profile},
            {u"channels"_s, channels},
            {u"sample_rate"_s, QString::number(rate)},
            {u"bit_rate"_s, QString::number(bitRate)},
            {u"disposition"_s, QJsonObject{{u"default"_s, int(isDefault)}}}};
}

QJsonObject video(const QString &codec, bool attached = false, int index = 5) {
    return {{u"index"_s, index},
            {u"codec_type"_s, u"video"_s},
            {u"codec_name"_s, codec},
            {u"disposition"_s, QJsonObject{{u"attached_pic"_s, int(attached)}}}};
}

QList<QJsonArray> streamSets() {
    QList<QJsonArray> sets{{}, {video(u"h264"_s)}, {QJsonObject{{u"codec_type"_s, u"data"_s}}}};
    for (const auto &codec : {u"mp3"_s, u"mp2"_s, u"alac"_s, u"flac"_s, u"pcm_s16le"_s,
                              u"pcm_s16be"_s, u"ac3"_s, u"opus"_s, u"none"_s, QString{}})
        sets.append({audio(codec)});
    for (const auto &profile : {u"LC"_s, u"HE-AAC"_s, u"HE-AACv2"_s, u"Main"_s, QString{}})
        sets.append({audio(u"aac"_s, profile)});
    for (const int channels : {0, 1, 6})
        sets.append({audio(u"aac"_s, u"LC"_s, channels)});
    for (const int rate : {0, 7350, 8000, 48000, 88200, 96000})
        sets.append({audio(u"aac"_s, u"LC"_s, 2, rate)});
    for (const int bitRate : {0, 320000, 320001})
        sets.append({audio(u"aac"_s, u"LC"_s, 2, 44100, bitRate)});
    const auto lc = audio(u"aac"_s, u"LC"_s);
    for (const auto &codec : {u"h264"_s, u"mjpeg"_s, u"png"_s})
        for (const bool attached : {false, true})
            sets.append({lc, video(codec, attached)});
    sets.append({lc, audio(u"alac"_s, {}, 2, 44100, 128000, 1)}); // No clear primary stream.
    sets.append({lc, audio(u"alac"_s, {}, 2, 44100, 128000, 1, true)});
    return sets;
}

// Every answer of the rules for a wide choice of files, from the output of ffprobe on.
QByteArray rulesDigest() {
    const QList<std::pair<QString, QString>> formats{
        {u"mp3"_s, {}},  {u"mov,mp4,m4a,3gp,3g2,mj2"_s, u"M4A "_s},
        {{}, {}},        {u"mov,mp4,m4a,3gp,3g2,mj2"_s, u"qt  "_s},
        {u"wav"_s, {}},  {u"aiff"_s, {}},
        {u"flac"_s, {}}, {u"aac"_s, {}}};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    for (const auto &[format, brand] : formats)
        for (const auto &streams : streamSets())
            for (const auto &duration : {u"0"_s, u"2.5"_s}) {
                const QJsonObject json{
                    {u"format"_s, QJsonObject{{u"format_name"_s, format},
                                              {u"duration"_s, duration},
                                              {u"tags"_s, QJsonObject{{u"major_brand"_s, brand}}}}},
                    {u"streams"_s, streams}};
                auto probe = parseProbeJson(QJsonDocument(json).toJson());
                for (const auto &name :
                     {u"a.mp3"_s, u"a.m4a"_s, u"a.m4p"_s, u"a.M4P"_s, u"a.wav"_s})
                    for (const auto ordinary :
                         {std::optional<bool>{}, std::optional(false), std::optional(true)})
                        for (const qint64 size : {0, 5000})
                            for (const auto kind : {MediaKind::Music, MediaKind::MusicVideo}) {
                                probe.inputPath = name;
                                probe.ordinaryUnencryptedMp4 = ordinary;
                                probe.sizeBytes = size;
                                hash.addData(
                                    importRefusal(probe, kind).value_or(u"accepted"_s).toUtf8() +
                                    '\n');
                            }
            }
    return hash.result().toHex();
}

QByteArray box(const QByteArray &type, const QByteArray &payload) {
    QByteArray size(4, '\0');
    qToBigEndian(quint32(8 + payload.size()), size.data());
    return size + type + payload;
}

// An MP4 with one sample description, and nothing else that matters to iPut.
QByteArray mp4(const QByteArray &sample, const QByteArray &moovExtra = {},
               const QByteArray &end = {}) {
    const auto stsd = box("stsd", QByteArray(8, '\0') + box(sample, QByteArray(28, '\0')));
    const auto trak = box("trak", box("mdia", box("minf", box("stbl", stsd))));
    return box("ftyp", "M4A ") +
           box("moov", box("mvhd", QByteArray(100, '\0')) + trak + moovExtra) +
           box("mdat", "music") + end;
}

} // namespace

class ImportRulesTest : public QObject {
    Q_OBJECT
private slots:
    void newRulesHaveANewVersion();
    void refusals_data();
    void refusals();
    void protectedMp4_data();
    void protectedMp4();
};

void ImportRulesTest::newRulesHaveANewVersion() {
    for (std::size_t i = 0; i < history.size(); ++i)
        QCOMPARE(history[i].version, int(i) + 1);
    const auto digest = rulesDigest();
    QVERIFY2(digest == history.back().digest,
             "The import rules changed. Raise importRulesVersion and add a row with this digest: " +
                 digest);
    QCOMPARE(importRulesVersion, history.back().version);
}

void ImportRulesTest::refusals_data() {
    QTest::addColumn<QString>("format");
    QTest::addColumn<QString>("name");
    QTest::addColumn<QString>("codec");
    QTest::addColumn<QString>("profile");
    QTest::addColumn<MediaKind>("kind");
    QTest::addColumn<QString>("key"); // Empty when accepted.
    const auto mp4 = u"mov,mp4,m4a,3gp,3g2,mj2"_s;
    const auto music = MediaKind::Music;
    QTest::newRow("MP3") << u"mp3"_s << u"a.mp3"_s << u"mp3"_s << QString{} << music << QString{};
    QTest::newRow("AAC") << mp4 << u"a.m4a"_s << u"aac"_s << u"LC"_s << music << QString{};
    QTest::newRow("Apple Lossless")
        << mp4 << u"a.m4a"_s << u"alac"_s << QString{} << music << u"unsupported-codec"_s;
    QTest::newRow("HE-AAC") << mp4 << u"a.m4a"_s << u"aac"_s << u"HE-AAC"_s << music
                            << u"unsupported-codec"_s;
    QTest::newRow("protected") << mp4 << u"a.m4p"_s << u"aac"_s << u"LC"_s << music
                               << u"unsupported-codec"_s;
    QTest::newRow("AIFF") << u"aiff"_s << u"a.aif"_s << u"pcm_s16be"_s << QString{} << music
                          << u"unsupported-container"_s;
    QTest::newRow("WAV") << u"wav"_s << u"a.wav"_s << u"pcm_s16le"_s << QString{} << music
                         << u"unsupported-container"_s;
    QTest::newRow("WAV as a video") << u"wav"_s << u"a.wav"_s << u"pcm_s16le"_s << QString{}
                                    << MediaKind::MusicVideo << u"unreadable"_s;
}

void ImportRulesTest::refusals() {
    QFETCH(QString, format);
    QFETCH(QString, name);
    QFETCH(QString, codec);
    QFETCH(QString, profile);
    QFETCH(MediaKind, kind);
    QFETCH(QString, key);
    auto probe = parseProbeJson(
        QJsonDocument(QJsonObject{{u"format"_s, QJsonObject{{u"format_name"_s, format},
                                                            {u"duration"_s, u"2.5"_s},
                                                            {u"size"_s, u"5000"_s}}},
                                  {u"streams"_s, QJsonArray{audio(codec, profile)}}})
            .toJson());
    probe.inputPath = name;
    probe.ordinaryUnencryptedMp4 = true;
    QCOMPARE(importRefusal(probe, kind).value_or(QString{}), key);
}

void ImportRulesTest::protectedMp4_data() {
    QTest::addColumn<QByteArray>("bytes");
    QTest::addColumn<bool>("ordinary");
    QTest::newRow("plain") << mp4("mp4a") << true;
    for (const char *sample : {"drms", "drmi", "enca", "encv"})
        QTest::newRow(sample) << mp4(sample) << false;
    for (const char *extra : {"mvex", "pssh"})
        QTest::newRow(extra) << mp4("mp4a", box(extra, {})) << false;
    QTest::newRow("moof") << mp4("mp4a", {}, box("moof", {})) << false;
}

// What makes a probe say that an MP4 is protected or fragmented. A change here is a change of the
// rules, too.
void ImportRulesTest::protectedMp4() {
    QFETCH(QByteArray, bytes);
    QFETCH(bool, ordinary);
    const QTemporaryDir dir;
    const auto path = dir.filePath(u"a.m4a"_s);
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.flush());
    QCOMPARE(hasClassicMp4Layout(path), ordinary);
}

QTEST_GUILESS_MAIN(ImportRulesTest)
#include "tst_import_rules.moc"
