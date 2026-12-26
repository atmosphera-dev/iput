// SPDX-License-Identifier: GPL-3.0-or-later
#include "cadence_fixture.h"
#include "ffmpeg_fixture.h"
#include "media/primary_stream.h"
#include "media/probe.h"
#include "media/probe_cache.h"

#include <QFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest>

using namespace iput::core;
using namespace Qt::StringLiterals;
using iput::test::frameRate;
using iput::test::packetRate;

namespace {

QByteArray box(const QByteArray &type, const QByteArray &payload) {
    QByteArray header(4, '\0');
    qToBigEndian<quint32>(quint32(8 + payload.size()), header.data());
    return header + type + payload;
}

QByteArray movie(char version, const QByteArray &sampleType) {
    const auto stsd = box("stsd", QByteArray::fromHex("0000000000000001") + box(sampleType, ""));
    const auto trak = box("trak", box("mdia", box("minf", box("stbl", stsd))));
    return box("moov", box("mvhd", QByteArray(1, version) + QByteArray(99, '\0')) + trak);
}

bool writeFile(const QString &path, const QByteArray &bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

} // namespace

class ProbeTest : public QObject {
    Q_OBJECT

private slots:
    void youtube() {
        QFile file(QFINDTESTDATA("../fixtures/probe/youtube-style.json"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto probe = parseProbeJson(file.readAll());
        QCOMPARE(probe.container, Container::Mp4);
        QCOMPARE(probe.durationMs, 252125);
        QCOMPARE(probe.sizeBytes, 123456789);
        QCOMPARE(probe.inputPath, u"/library/clip.mp4"_s);
        QCOMPARE(probe.streams.size(), 4);
        QVERIFY(probe.streams[2].auxiliaryStill);
        QVERIFY(!probe.streams[2].attachedPicture);
        const auto video = selectPrimaryStream(probe, StreamType::Video);
        QVERIFY(video);
        QCOMPARE(video->index, 0);
        QCOMPARE(video->rotationDegrees, -90);
        QCOMPARE(video->fieldOrder, FieldOrder::Progressive);
        QVERIFY(video->hasBFrames.value_or(false));
        QCOMPARE(video->maxFrameRate.denominator, 0);
        const auto audio = selectPrimaryStream(probe, StreamType::Audio);
        QVERIFY(audio);
        QCOMPARE(audio->sampleRate, 44100);
        QCOMPARE(audio->profile, u"LC"_s);
        QVERIFY(!probe.ordinaryUnencryptedMp4);
    }

    void mp3TimingFallback() {
        QFile file(QFINDTESTDATA("../fixtures/probe/mp3.json"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto probe = parseProbeJson(file.readAll());
        QCOMPARE(probe.container, Container::Mp3);
        QCOMPARE(probe.durationMs, 2000);
        QCOMPARE(probe.streams[0].mpegVersion, MpegVersion::Unknown);
        QVERIFY(!selectPrimaryStream(probe, StreamType::Video));
    }

    void skippedGeobDiagnostic_data() {
        QTest::addColumn<QString>("detail");
        QTest::addColumn<bool>("accepted");
        const auto bom = u"Incorrect BOM value: 0x6600"_s;
        const auto skipped = u"Error reading frame GEOB, skipped"_s;
        const auto prefix = u"[mp3 @ 0x557c82e66f40] "_s;
        const auto plain = bom + u'\n' + skipped;
        const auto prefixed = prefix + bom + u'\n' + prefix + skipped;
        QTest::newRow("FFmpeg 9.0") << plain << true;
        QTest::newRow("FFmpeg 9.0, two frames") << plain + u'\n' + plain << true;
        QTest::newRow("FFmpeg 9.0, CRLF") << bom + u"\r\n"_s + skipped << true;
        QTest::newRow("FFmpeg 9.1") << prefixed << true;
        QTest::newRow("FFmpeg 9.1, two frames") << prefixed + u'\n' + prefixed << true;
        QTest::newRow("FFmpeg 9.1, CRLF") << prefix + bom + u"\r\n"_s + prefix + skipped << true;

        const auto other = u"Header missing"_s;
        QTest::newRow("empty") << QString() << false;
        QTest::newRow("unpaired BOM") << bom << false;
        QTest::newRow("prefixed unpaired BOM") << prefix + bom << false;
        QTest::newRow("trailing unpaired BOM") << prefixed + u'\n' + prefix + bom << false;
        QTest::newRow("unpaired skip") << skipped << false;
        QTest::newRow("prefixed unpaired skip") << prefix + skipped << false;
        QTest::newRow("another frame")
            << prefix + bom + u'\n' + prefix + u"Error reading frame APIC, skipped"_s << false;
        QTest::newRow("another message") << plain + u'\n' + other << false;
        QTest::newRow("prefixed other message") << prefixed + u'\n' + prefix + other << false;
        QTest::newRow("message before") << prefix + other + u'\n' + prefixed << false;
        QTest::newRow("prefix alone") << prefix + u'\n' + prefixed << false;
        QTest::newRow("another component")
            << u"[mov @ 0x1] "_s + bom + u'\n' + u"[mov @ 0x1] "_s + skipped << false;
        QTest::newRow("two contexts")
            << prefix + bom + u'\n' + u"[mp3 @ 0x1] "_s + skipped << false;
    }

    void skippedGeobDiagnostic() {
        QFETCH(QString, detail);
        QFETCH(bool, accepted);
        QCOMPARE(onlySkippedGeobDiagnostic(detail), accepted);
    }

    void mp3WithSkippedGeob() {
        if (QStandardPaths::findExecutable(u"ffmpeg"_s).isEmpty() ||
            QStandardPaths::findExecutable(u"ffprobe"_s).isEmpty())
            QSKIP("ffmpeg and ffprobe are required for the malformed ID3 fixture");
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto audio = dir.filePath(u"audio.mp3"_s);
        QByteArray ffmpegError;
        QVERIFY2(
            iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=frequency=440:duration=1"_s,
                                u"-c:a"_s, u"libmp3lame"_s, u"-id3v2_version"_s, u"0"_s, audio},
                               ffmpegError),
            ffmpegError.constData());
        QFile file(audio);
        QVERIFY(file.open(QIODevice::ReadOnly));
        // ID3v2.3 with a valid MIME terminator but an invalid UTF-16 BOM in GEOB.
        const auto tag =
            QByteArray::fromHex("4944330300000000001347454f42000000090000017800660000000000");
        const auto path = dir.filePath(u"malformed-geob.mp3"_s);
        QVERIFY(writeFile(path, tag + file.readAll()));
        QString error;
        const auto probe = runProbe(path, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(probe.container, Container::Mp3);
        QVERIFY(probe.durationMs > 0);
        const auto stream = selectPrimaryStream(probe, StreamType::Audio);
        QVERIFY(stream);
        QCOMPARE(stream->sampleRate, 44100);
    }

    void invalidAndUnknown() {
        QCOMPARE(parseProbeJson("not JSON").container, Container::Unknown);
        const auto mov = R"({"format":{"format_name":"mov,mp4","tags":{"major_brand":"qt  "}}})";
        QCOMPARE(parseProbeJson(mov).container, Container::Other);
        QString error;
        QCOMPARE(runProbe(QString(), &error).container, Container::Unknown);
        QVERIFY(!error.isEmpty());
    }

    void cadence() {
        const auto a = QByteArray("frame|best_effort_timestamp=0|side_data|");
        const auto b = QByteArray("\nframe|best_effort_timestamp=");
        QCOMPARE(classifyFrameRate(frameRate(a + b + "33" + b + "66", {1, 1000})),
                 FrameRateLimit::WithinLimit);
        QCOMPARE(classifyFrameRate(frameRate(a + b + "40" + b + "51", {1, 1000})),
                 FrameRateLimit::AboveLimit);
        QCOMPARE(classifyFrameRate(frameRate(a + b + "N/A", {1, 1000})), FrameRateLimit::Unknown);
        QCOMPARE(classifyFrameRate(frameRate(a + b + "0", {1, 1000})), FrameRateLimit::Unknown);
    }

    void classicLayout() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath(u"test.m4v"_s);
        const auto mdat = box("mdat", "content");
        QVERIFY(writeFile(path, movie(0, "avc1") + mdat));
        QVERIFY(hasClassicMp4Layout(path));
        QVERIFY(writeFile(path, mdat + movie(0, "avc1")));
        QVERIFY(!hasClassicMp4Layout(path));
        QVERIFY(writeFile(path, movie(1, "avc1") + mdat));
        QVERIFY(!hasClassicMp4Layout(path));
        QVERIFY(writeFile(path, movie(0, "encv") + mdat));
        QVERIFY(!hasClassicMp4Layout(path));
        QVERIFY(writeFile(path, movie(0, "avc1") + box("moof", "") + mdat));
        QVERIFY(!hasClassicMp4Layout(path));
        QVERIFY(writeFile(path, movie(0, "avc1") + mdat.chopped(1)));
        QVERIFY(!hasClassicMp4Layout(path));
    }

    void packetCadence_data() {
        QTest::addColumn<int>("ticks");
        QTest::addColumn<int>("base");
        QTest::addColumn<int>("numerator");
        QTest::addColumn<int>("denominator");
        QTest::newRow("24") << 1000 << 24000 << 24 << 1;
        QTest::newRow("25") << 1000 << 25000 << 25 << 1;
        QTest::newRow("29.97") << 1001 << 30000 << 30000 << 1001;
        QTest::newRow("30") << 1000 << 30000 << 30 << 1;
        QTest::newRow("50") << 1000 << 50000 << 50 << 1;
        QTest::newRow("59.94") << 1001 << 60000 << 60000 << 1001;
    }

    void packetCadence() {
        QFETCH(int, ticks);
        QFETCH(int, base);
        QFETCH(int, numerator);
        QFETCH(int, denominator);
        QByteArray packets;
        for (const int n : {0, 3, 1, 2})
            packets += "packet|pts=" + QByteArray::number(n * ticks) +
                       "|dts=N/A|duration=" + QByteArray::number(ticks) + '\n';
        const auto rate = packetRate(packets, {1, base});
        QCOMPARE(rate.numerator, numerator);
        QCOMPARE(rate.denominator, denominator);
    }

    void variableAndMissingPacketCadence() {
        const auto vfr = "packet|pts=0|duration=40\npacket|pts=40|duration=40\n"
                         "packet|pts=50|duration=40\n";
        QCOMPARE(packetRate(vfr, {1, 1000}).numerator, 100);
        const auto dts = "packet|pts=N/A|dts=-40\npacket|dts=0|pts=N/A\n";
        QCOMPARE(packetRate(dts, {1, 1000}).numerator, 25);
        const auto durations = "packet|duration=40\npacket|duration=20\n";
        QCOMPARE(packetRate(durations, {1, 1000}).numerator, 50);
        const auto malformed = "packet|pts=garbage|duration=40\npacket|pts=80|duration=40\n";
        QCOMPARE(packetRate(malformed, {1, 1000}).denominator, 0);
        const auto repeated = "packet|pts=0|dts=0\npacket|pts=0|dts=40\n";
        QCOMPARE(packetRate(repeated, {1, 1000}).denominator, 0);
        const auto repeatedField = "packet|pts=0|dts=0|dts=0\npacket|pts=40|dts=40\n";
        QCOMPARE(packetRate(repeatedField, {1, 1000}).denominator, 0);
    }

    void probeCache() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto db = dir.filePath(u"cache/probe-cache.db"_s);
        const auto path = dir.filePath(u"source.mp4"_s);
        QVERIFY(writeFile(path, "one"));
        int calls = 0;
        const auto probe = [&calls](const QString &input) {
            ++calls;
            ProbeStream video;
            video.index = 1;
            video.type = StreamType::Video;
            video.codec = u"h264"_s;
            video.hasBFrames = false;
            video.maxFrameRate = {30000, 1001};
            video.bitRate = 9007199254740993LL;
            return ProbeResult{input, Container::Mp4, QFileInfo(input).size(), 2345, true, {video}};
        };
        QCOMPARE(cachedProbe(db, path, probe).sizeBytes, 3);
        QCOMPARE(calls, 1);
        const auto hit = cachedProbe(db, path, probe);
        QCOMPARE(calls, 1);
        QCOMPARE(hit.inputPath, path);
        QCOMPARE(hit.durationMs, 2345);
        QCOMPARE(hit.ordinaryUnencryptedMp4, std::optional<bool>(true));
        QCOMPARE(hit.streams.size(), 1);
        QCOMPARE(hit.streams.first().bitRate, 9007199254740993LL);
        QCOMPARE(hit.streams.first().hasBFrames, std::optional<bool>(false));
        QCOMPARE(hit.streams.first().maxFrameRate.denominator, 1001);
        QVERIFY(writeFile(path, "two more"));
        QCOMPARE(cachedProbe(db, path, probe).sizeBytes, 8);
        QCOMPARE(calls, 2);
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY(file.setFileTime(file.fileTime(QFileDevice::FileModificationTime).addSecs(5),
                                 QFileDevice::FileModificationTime));
        QCOMPARE(cachedProbe(db, path, probe).sizeBytes, 8);
        QCOMPARE(calls, 3);
        QVERIFY(writeFile(db, "corrupt database"));
        QCOMPARE(cachedProbe(db, path, probe).sizeBytes, 8);
        QCOMPARE(calls, 4);
    }

    void sameSizeAndMtimeReplacementMissesProbeCache() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath(u"source.mp4"_s);
        const auto next = dir.filePath(u"next.mp4"_s);
        const auto db = dir.filePath(u"probe.db"_s);
        QVERIFY(writeFile(path, "first"));
        QVERIFY(writeFile(next, "other"));
        QFile replacement(next);
        QVERIFY(replacement.open(QIODevice::ReadOnly));
        const auto old = QFileInfo(path).lastModified();
        QVERIFY(replacement.setFileTime(old, QFileDevice::FileModificationTime));
        replacement.close();
        int calls = 0;
        const auto probe = [&](const QString &input) {
            ProbeStream stream;
            stream.type = StreamType::Audio;
            return ProbeResult{input, Container::Mp3, QFileInfo(input).size(), ++calls,
                               {},    {stream}};
        };
        QCOMPARE(cachedProbe(db, path, probe).durationMs, 1);
        QCOMPARE(cachedProbe(db, path, probe).durationMs, 1);
        QVERIFY(QFile::rename(path, dir.filePath(u"old.mp4"_s)));
        QVERIFY(QFile::rename(next, path));
        QCOMPARE(QFileInfo(path).size(), 5);
        QCOMPARE(QFileInfo(path).lastModified(), old);
        QCOMPARE(cachedProbe(db, path, probe).durationMs, 2);
        QCOMPARE(cachedProbe(db, path, probe).durationMs, 2);
    }
};

QTEST_GUILESS_MAIN(ProbeTest)
#include "tst_probe.moc"
