// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/ffmpeg_fixture.h"
#include "open-gate.h"
#include "preview-session.h"
#include "qml-warning-test.h"

#include <QDir>
#include <QFile>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest>

using namespace Qt::StringLiterals;
using namespace iput::preview;

namespace iput::preview {
struct PreviewSessionTestAccess {
    // Before the watch registers and looks for the first time.
    static void holdWatch(PreviewSession &session, const std::shared_ptr<OpenGate> &gate) {
        session.m_beforeWatchRegistration = [gate] { gate->wait(); };
    }
    // After each look at the file, before the watch reports it.
    static void holdLook(PreviewSession &session, const std::shared_ptr<OpenGate> &gate) {
        session.m_afterWatchLook = [gate] { gate->wait(); };
    }
};
} // namespace iput::preview

class PreviewSourceOrderTest : public iput::test::QmlWarningTest {
    Q_OBJECT

protected:
    void setUpTestCase() override;

private slots:
    void sourceEventOrder_data();
    void sourceEventOrder();

private:
    QTemporaryDir m_scratch;
    QString m_song;
};

void PreviewSourceOrderTest::setUpTestCase() {
    QVERIFY(m_scratch.isValid());
    m_song = m_scratch.filePath(u"song.wav"_s);
    QByteArray error;
    QVERIFY2(
        iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=30"_s, m_song}, error),
        error.constData());
}

// Every order of: the file goes ("remove") and comes back ("restore"), the preview
// opens it ("open"), the watch looks for the first time ("look") and may report what it
// saw ("report"). Only a file that was missing after the open stops the preview.
void PreviewSourceOrderTest::sourceEventOrder_data() {
    QTest::addColumn<bool>("present");
    QTest::addColumn<QString>("order");
    QTest::addColumn<QString>("outcome");
    const auto row = [](bool present, const char *order, const char *outcome) {
        QTest::addRow("%s: %s", present ? "present" : "absent", order)
            << present << QString::fromLatin1(order) << QString::fromLatin1(outcome);
    };
    // The absence was over before the open.
    for (const auto *order :
         {"look report restore open", "look restore report open", "look restore open report",
          "restore look report open", "restore look open report", "restore open look report"})
        row(false, order, "plays");
    for (const auto *order : {"remove look report restore open", "remove look restore report open",
                              "remove look restore open report", "remove restore look report open",
                              "remove restore look open report", "remove restore open look report"})
        row(true, order, "plays");
    // Back before anyone looked.
    row(true, "open remove restore look report", "plays");
    // Gone after the open.
    for (const auto *order :
         {"open remove look report", "open look remove report", "open look report remove",
          "look open remove report", "look report open remove", "look open report remove",
          "open remove look restore report"})
        row(true, order, "stops");
    for (const auto *order : {"look restore open remove report", "look report restore open remove",
                              "restore open remove look report"})
        row(false, order, "stops");
    // Never opened: the error stays.
    for (const auto *order : {"look report open", "look open report", "open look report"})
        row(false, order, "fails");
    row(true, "remove look open report", "fails");
    // The watch itself sees the file go, which always stops the preview.
    row(true, "look remove open report", "stops");
    row(true, "look report remove open", "stops");
}

void PreviewSourceOrderTest::sourceEventOrder() {
    QFETCH(bool, present);
    QFETCH(QString, order);
    QFETCH(QString, outcome);
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const auto away = scratch.filePath(u"away.wav"_s);
    QVERIFY(QFile::copy(m_song, away));
    QVERIFY(QDir(scratch.path()).mkdir(u"music"_s));
    const auto path = scratch.filePath(u"music/song.wav"_s);
    if (present)
        QVERIFY(QFile::rename(away, path));
    const auto watchGate = std::make_shared<OpenGate>(std::chrono::seconds(30));
    const auto reportGate = std::make_shared<OpenGate>(std::chrono::seconds(30));
    const auto openGate = std::make_shared<OpenGate>(std::chrono::seconds(30));
    const auto release = qScopeGuard([&] {
        watchGate->release();
        reportGate->release();
        openGate->release();
    });
    PreviewSession player(nullptr, [openGate](const QString &source) {
        openGate->wait();
        return std::make_unique<QFile>(source);
    });
    PreviewSessionTestAccess::holdWatch(player, watchGate);
    PreviewSessionTestAccess::holdLook(player, reportGate);
    player.playFrom(u"test/songs"_s, {{.id = u"song"_s, .path = path, .playable = true}}, 0);
    QVERIFY(watchGate->waitEntered(1));
    QVERIFY(openGate->waitEntered(1));
    for (const auto &step : order.split(u' ')) {
        if (step == u"remove") {
            QVERIFY(QFile::rename(path, away));
        } else if (step == u"restore") {
            QVERIFY(QFile::rename(away, path));
        } else if (step == u"open") {
            openGate->release();
            QTRY_VERIFY(!player.loading());
        } else if (step == u"look") {
            watchGate->release();
            QVERIFY(reportGate->waitEntered(1));
        } else {
            reportGate->release();
        }
    }
    if (outcome == u"stops") {
        QTRY_VERIFY(player.source().isEmpty());
        return;
    }
    if (outcome == u"fails") {
        QTest::qWait(100); // Nothing may clear the error afterwards.
        QCOMPARE(player.source(), path);
        QVERIFY(!player.errorText().isEmpty());
        return;
    }
    // It plays on after everything the watch had to say.
    const auto position = player.positionMs();
    QTRY_VERIFY(player.source().isEmpty() || player.positionMs() > position + 100);
    QCOMPARE(player.source(), path);
    QVERIFY(player.playing());
}

QTEST_MAIN(PreviewSourceOrderTest)
#include "tst_preview_source_order.moc"
