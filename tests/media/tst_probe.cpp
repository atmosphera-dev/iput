// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/primary_stream.h"
#include "media/probe.h"

#include <QFile>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest>

using namespace iput::core;
using namespace Qt::StringLiterals;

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
        QCOMPARE(classifyFrameRate(measureFrameRate(a + b + "33" + b + "66", {1, 1000})),
                 FrameRateLimit::WithinLimit);
        QCOMPARE(classifyFrameRate(measureFrameRate(a + b + "40" + b + "51", {1, 1000})),
                 FrameRateLimit::AboveLimit);
        QCOMPARE(classifyFrameRate(measureFrameRate(a + b + "N/A", {1, 1000})),
                 FrameRateLimit::Unknown);
        QCOMPARE(classifyFrameRate(measureFrameRate(a + b + "0", {1, 1000})),
                 FrameRateLimit::Unknown);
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
};

QTEST_GUILESS_MAIN(ProbeTest)
#include "tst_probe.moc"
