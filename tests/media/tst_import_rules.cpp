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
    Rules{1, "0904f881e94ad44496168c02e3c59705d895604927018431e8983c983c04a372"},
};

QJsonObject audio(const QString &codec, const QString &profile = {}, int channels = 2,
                  int rate = 44100, int bitRate = 128000, int index = 0, bool isDefault = false) {
    return {
        {u"index"_s, index},
        {u"codec_type"_s, u"audio"_s},
        {u"codec_name"_s, codec},
        {u"profile"_s, profile},
        {u"channels"_s, channels},
        {u"sample_rate"_s, QString::number(rate)},
        {u"bit_rate"_s, QString::number(bitRate)},
        {u"disposition"_s, QJsonObject{{u"default"_s, int(isDefault)}, {u"attached_pic"_s, 0}}}};
}

QJsonObject video(const QString &codec, bool attached = false, int index = 5) {
    return {{u"index"_s, index},
            {u"codec_type"_s, u"video"_s},
            {u"codec_name"_s, codec},
            {u"disposition"_s, QJsonObject{{u"default"_s, 0}, {u"attached_pic"_s, int(attached)}}}};
}

QJsonObject answer(const QString &format, const QJsonArray &streams, const QString &duration,
                   const QString &brand = {}) {
    return {{u"format"_s, QJsonObject{{u"format_name"_s, format},
                                      {u"nb_streams"_s, streams.size()},
                                      {u"duration"_s, duration},
                                      {u"tags"_s, QJsonObject{{u"major_brand"_s, brand}}}}},
            {u"streams"_s, streams}};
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
                auto probe = parseProbeJson(
                    QJsonDocument(answer(format, streams, duration, brand)).toJson());
                for (const auto &name :
                     {u"a.mp3"_s, u"a.m4a"_s, u"a.m4p"_s, u"a.M4P"_s, u"a.wav"_s})
                    for (const auto ordinary :
                         {std::optional<bool>{}, std::optional(false), std::optional(true)})
                        for (const qint64 size : {0, 5000})
                            for (const auto kind : {MediaKind::Music, MediaKind::MusicVideo}) {
                                probe.inputPath = name;
                                probe.ordinaryUnencryptedMp4 = ordinary;
                                probe.sizeBytes = size;
                                const auto refusal = importRefusal(probe, kind);
                                hash.addData(!refusal ? "accepted\n"_ba
                                                      : refusal->reason.toUtf8() +
                                                            (refusal->certain ? "!\n" : "?\n"));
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
    void unknownIsNotANo_data();
    void unknownIsNotANo();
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
    auto probe =
        parseProbeJson(QJsonDocument(answer(format, {audio(codec, profile)}, u"2.5"_s)).toJson());
    probe.sizeBytes = 5000;
    probe.inputPath = name;
    probe.ordinaryUnencryptedMp4 = true;
    const auto refusal = importRefusal(probe, kind);
    QCOMPARE(refusal ? refusal->reason : QString{}, key);
    QVERIFY(!refusal || refusal->certain);
}

void ImportRulesTest::unknownIsNotANo_data() {
    QTest::addColumn<QJsonObject>("json");
    QTest::addColumn<QString>("name");
    QTest::addColumn<std::optional<bool>>("ordinary");
    QTest::addColumn<qint64>("size");
    QTest::addColumn<MediaKind>("kind");
    QTest::addColumn<bool>("certain");
    const auto mp4 = u"mov,mp4,m4a,3gp,3g2,mj2"_s, two = u"2.5"_s;
    const auto yes = std::optional(true);
    const auto music = MediaKind::Music, clip = MediaKind::MusicVideo;
    const auto lossless = audio(u"alac"_s), lc = audio(u"aac"_s, u"LC"_s);
    // `change` edits the answer of ffprobe for an Apple Lossless file, which is a clear no.
    const auto without = [&](auto change, QJsonObject stream) {
        auto json = answer(mp4, {stream}, two);
        auto format = json.value(u"format"_s).toObject();
        change(format, stream);
        json.insert(u"format"_s, format);
        json.insert(u"streams"_s, stream.isEmpty() ? QJsonArray{} : QJsonArray{stream});
        return json;
    };
    const auto drop = [&](const QString &key, const QJsonObject &stream) {
        return without([&](QJsonObject &, QJsonObject &s) { s.remove(key); }, stream);
    };
    const auto set = [&](const QString &key, const QJsonValue &value, const QJsonObject &stream) {
        return without([&](QJsonObject &, QJsonObject &s) { s.insert(key, value); }, stream);
    };
    const auto row = [&](const char *title, const QJsonObject &json, bool certain,
                         const QString &name = u"a.m4a"_s,
                         std::optional<bool> ordinary = std::optional(true), qint64 size = 5000,
                         MediaKind kind = MediaKind::Music) {
        QTest::newRow(title) << json << name << ordinary << size << kind << certain;
    };
    // Everything is known.
    row("Apple Lossless", answer(mp4, {lossless}, two), true);
    row("HE-AAC", answer(mp4, {audio(u"aac"_s, u"HE-AAC"_s)}, two), true);
    row("too many channels", answer(mp4, {audio(u"aac"_s, u"LC"_s, 6)}, two), true);
    row("too fast", answer(mp4, {audio(u"aac"_s, u"LC"_s, 2, 96000)}, two), true);
    row("moving video", answer(mp4, {lc, video(u"h264"_s)}, two), true);
    row("no audio", answer(mp4, {video(u"h264"_s)}, two), true);
    row("no clear audio", answer(mp4, {lc, audio(u"alac"_s, {}, 2, 44100, 128000, 1)}, two), true);
    row("protected by its name", answer(mp4, {lc}, two), true, u"a.m4p"_s);
    row("protected by its boxes", answer(mp4, {lc}, two), true, u"a.m4a"_s, false);
    row("WAV", answer(u"wav"_s, {audio(u"pcm_s16le"_s)}, two), true, u"a.wav"_s, std::nullopt);
    row("WAV as a video", answer(u"wav"_s, {audio(u"pcm_s16le"_s)}, two), true, u"a.wav"_s,
        std::nullopt, 5000, clip);

    // The container.
    row("container", answer({}, {lossless}, two), false);
    row("container of a protected name", answer({}, {lc}, two), false, u"a.m4p"_s);
    row("container of a video", answer({}, {lc}, two), false, u"a.mp4"_s, yes, 5000, clip);
    // The boxes couldn't be read: a usable song looks like this.
    row("boxes", answer(mp4, {lc}, two), false, u"a.m4a"_s, std::nullopt);
    // The list of streams.
    row("streams", answer(mp4, {}, two), false);
    row("number of streams",
        without([](QJsonObject &f, QJsonObject &) { f.remove(u"nb_streams"_s); }, lossless), false);
    row("a stream is missing",
        without([](QJsonObject &f, QJsonObject &) { f.insert(u"nb_streams"_s, 2); }, lossless),
        false);
    row(
        "the audio stream is missing",
        [&] {
            auto json = answer(mp4, {video(u"png"_s)}, two);
            auto format = json.value(u"format"_s).toObject();
            format.insert(u"nb_streams"_s, 2);
            json.insert(u"format"_s, format);
            return json;
        }(),
        false);
    // What a stream is.
    for (const char *key : {"index", "codec_type", "codec_name", "disposition"})
        row(key, drop(QString::fromLatin1(key), lossless), false);
    row("type of the only stream", drop(u"codec_type"_s, lc), false);
    row("default", set(u"disposition"_s, QJsonObject{{u"attached_pic"_s, 0}}, lossless), false);
    row("attached picture", set(u"disposition"_s, QJsonObject{{u"default"_s, 0}}, lossless), false);
    row(
        "a picture that may be attached",
        [&] {
            auto cover = video(u"mjpeg"_s);
            cover.remove(u"disposition"_s);
            return answer(mp4, {lc, cover}, two);
        }(),
        false);
    row(
        "a video without a codec",
        [&] {
            auto cover = video(u"h264"_s);
            cover.remove(u"codec_name"_s);
            return answer(mp4, {lc, cover}, two);
        }(),
        false);
    row("codec: unknown", set(u"codec_name"_s, u"unknown"_s, lossless), false);
    row("codec: none", set(u"codec_name"_s, u"none"_s, lossless), false);
    // The numbers of an AAC stream.
    for (const char *key : {"profile", "channels", "sample_rate", "bit_rate"})
        row(key, drop(QString::fromLatin1(key), lc), false);
    row("profile: unknown", set(u"profile"_s, u"unknown"_s, lc), false);
    row("profile: a number", set(u"profile"_s, 28, lc), false);
    row("rate: 0", set(u"sample_rate"_s, u"0"_s, lc), false);
    // Duration and size.
    row("duration of an AAC", answer(mp4, {lc}, u"0"_s), false);
    row("duration of an MP3", answer(u"mp3"_s, {audio(u"mp3"_s)}, u"0"_s), false, u"a.mp3"_s);
    row("duration of a video", answer(mp4, {lc, video(u"h264"_s)}, u"0"_s), false, u"a.mp4"_s, yes,
        5000, clip);
    row("size of an AAC", answer(mp4, {lc}, two), false, u"a.m4a"_s, yes, 0);
    row("size of an MP3", answer(u"mp3"_s, {audio(u"mp3"_s)}, two), false, u"a.mp3"_s, yes, 0);
    Q_UNUSED(music)
}

// A refusal may last only if every fact behind it was established. What ffprobe or iPut couldn't
// find out must not pass for a no: the next connection can find it out.
void ImportRulesTest::unknownIsNotANo() {
    QFETCH(QJsonObject, json);
    QFETCH(QString, name);
    QFETCH(std::optional<bool>, ordinary);
    QFETCH(qint64, size);
    QFETCH(MediaKind, kind);
    QFETCH(bool, certain);
    auto probe = parseProbeJson(QJsonDocument(json).toJson());
    probe.inputPath = name;
    probe.ordinaryUnencryptedMp4 = ordinary;
    probe.sizeBytes = size;
    const auto refusal = importRefusal(probe, kind);
    QVERIFY(refusal);
    QCOMPARE(refusal->certain, certain);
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
