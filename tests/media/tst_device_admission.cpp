// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/device_admission.h"

#include <QtEndian>
#include <QtTest>

using namespace iput::core;
using namespace Qt::StringLiterals;

namespace {
QByteArray pngChunk(const QByteArray &type, const QByteArray &payload) {
    QByteArray chunk(4, '\0');
    qToBigEndian(quint32(payload.size()), chunk.data());
    chunk += type + payload;
    quint32 crc = 0xffff'ffff;
    for (const unsigned char byte : QByteArrayView(chunk).sliced(4)) {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (crc & 1 ? 0xedb8'8320 : 0);
    }
    const auto end = chunk.size();
    chunk.resize(end + 4);
    qToBigEndian(~crc, chunk.data() + end);
    return chunk;
}

QByteArray pngHeader(quint32 width, quint32 height) {
    auto ihdr = QByteArray::fromHex("00000000000000000800000000"); // 8-bit grayscale
    qToBigEndian(width, ihdr.data());
    qToBigEndian(height, ihdr.data() + 4);
    return QByteArray::fromHex("89504e470d0a1a0a") + pngChunk("IHDR", ihdr);
}

QByteArray blackPng(quint32 width, quint32 height) {
    // Each grayscale row starts with a zero filter byte, followed by one byte per pixel.
    const QByteArray rows(qsizetype(width + 1) * height, '\0');
    return pngHeader(width, height) + pngChunk("IDAT", qCompress(rows).sliced(4)) +
           pngChunk("IEND", {});
}
} // namespace

class DeviceAdmissionTest : public QObject {
    Q_OBJECT

private slots:
    void coverDimensionsFromHeader_data() {
        QTest::addColumn<QByteArray>("bytes");
        QTest::addColumn<quint32>("width");
        QTest::addColumn<quint32>("height");
        QTest::newRow("PNG") << pngHeader(3000, 2000) << 3000u << 2000u;
        QTest::newRow("huge PNG") << pngHeader(70'000, 80'000) << 70'000u << 80'000u;
        QTest::newRow("JPEG with APP segments")
            << QByteArray::fromHex("ffd8ffe00006ffc00000ffe100040102ffffffc0000b080020003001011100")
            << 48u << 32u;
        QTest::newRow("huge progressive JPEG")
            << QByteArray::fromHex("ffd8ff01ffd0ffc2000b08ffffc35001011100") << 50'000u << 65'535u;
        QTest::newRow("truncated PNG") << pngHeader(3000, 2000).chopped(1) << 0u << 0u;
        QTest::newRow("not IHDR") << pngHeader(3000, 2000).replace("IHDR", "IDAT") << 0u << 0u;
        QTest::newRow("zero dimension PNG") << pngHeader(0, 2000) << 0u << 0u;
        QTest::newRow("truncated JPEG segment") << QByteArray::fromHex("ffd8ffe000") << 0u << 0u;
        QTest::newRow("overlong JPEG segment")
            << QByteArray::fromHex("ffd8ffe0ffffffc0000b080020003001011100") << 0u << 0u;
        QTest::newRow("truncated JPEG frame")
            << QByteArray::fromHex("ffd8ffc0000b0800200030010111") << 0u << 0u;
        QTest::newRow("JPEG without frame before scan")
            << QByteArray::fromHex("ffd8ffda0002ffc0000b080020003001011100") << 0u << 0u;
    }

    void coverDimensionsFromHeader() {
        QFETCH(QByteArray, bytes);
        QFETCH(quint32, width);
        QFETCH(quint32, height);
        const auto dimensions = coverDimensions(bytes);
        QCOMPARE(dimensions.has_value(), width != 0);
        if (dimensions) {
            QCOMPARE(dimensions->width, width);
            QCOMPARE(dimensions->height, height);
        }
    }

    void rejectsOversizedCoverBeforeDecode() {
        // One highly compressible scanline is enough for the too-wide fixture.
        const auto png = blackPng(10'001, 1);
        QCOMPARE(deviceArtworkAdmission(u"cover.png"_s, png),
                 u"Cover art is too large (10001 x 1); the limit is 10000 px per side"_s);
        // No pixels needed to reject a header whose area exceeds the limit.
        QCOMPARE(deviceArtworkAdmission(u"cover.png"_s, pngHeader(8001, 5000)),
                 u"Cover art is too large (8001 x 5000); the limit is 10000 px per side"_s);
    }

    void rejectsUnreadableHeader() {
        QCOMPARE(deviceArtworkAdmission(u"cover.png"_s, pngHeader(32, 32).chopped(1)),
                 u"Cover art could not be read"_s);
    }

    void stillRejectsUndecodableCover() {
        QCOMPARE(deviceArtworkAdmission(u"cover.png"_s, pngHeader(32, 32)),
                 u"Cannot decode cover art: cover.png"_s);
    }

    void admitsNormalCover() {
        QCOMPARE(deviceArtworkAdmission(u"cover.png"_s, blackPng(3000, 3000)), QString());
    }
};

QTEST_GUILESS_MAIN(DeviceAdmissionTest)
#include "tst_device_admission.moc"
