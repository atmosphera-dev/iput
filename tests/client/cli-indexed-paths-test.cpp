// SPDX-License-Identifier: GPL-3.0-or-later
#include "daemon-launch.h"
#include "../media/ffmpeg_fixture.h"

#include <QDir>
#include <QFile>
#include <QtTest>

using namespace Qt::StringLiterals;

namespace {
bool runCli(const QStringList &args, QByteArray &output, QByteArray &error) {
    QProcess cli;
    cli.start(QString::fromUtf8(IPUT_INDEXED_CLI), args);
    const bool finished = cli.waitForStarted() && cli.waitForFinished();
    output = cli.readAllStandardOutput();
    error = cli.readAllStandardError();
    if (!finished)
        error.append(cli.errorString().toUtf8());
    return finished && cli.exitStatus() == QProcess::NormalExit && cli.exitCode() == 0;
}

void checkPaths(const QString &view, const QString &path, const QByteArray &kind) {
    QByteArray output, error;
    QVERIFY2(runCli({u"browse"_s, u"library"_s, view, u"--paths"_s}, output, error),
             error.constData());
    auto lines = output.split('\n');
    if (lines.last().isEmpty())
        lines.removeLast();
    QCOMPARE(lines.size(), 2);
    const auto header = lines.first().split('\t');
    const auto row = lines.last().split('\t');
    QCOMPARE(header.size(), 6);
    QCOMPARE(header.last(), QByteArray("PATH"));
    QCOMPARE(row.size(), 6);
    QVERIFY(row.first().startsWith(kind + ':'));
    QCOMPARE(QString::fromUtf8(row.last()), path);
}
} // namespace

class CliIndexedPathsTest : public QObject {
    Q_OBJECT

private slots:
    void listsTrackAndPlaylistPaths();
};

void CliIndexedPathsTest::listsTrackAndPlaylistPaths() {
    const auto music = QDir::home().filePath(u"Music"_s);
    QVERIFY(QDir().mkpath(music));
    const auto track = QDir(music).filePath(u"Indexed.mp3"_s);
    const auto playlist = QDir(music).filePath(u"Indexed.m3u8"_s);
    QByteArray output, error;
    QVERIFY2(
        iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=0.2"_s, track}, error),
        error.constData());
    QFile file(playlist);
    QVERIFY(file.open(QIODevice::WriteOnly));
    const QByteArray member("Indexed.mp3\n");
    QCOMPARE(file.write(member), member.size());
    file.close();

    auto daemon = iput::test::launchDaemon({QString::fromUtf8(IPUT_INDEXED_SERVICE)},
                                           QProcessEnvironment::systemEnvironment());
    QVERIFY(!daemon.owner().isEmpty());
    QVERIFY2(runCli({u"browse"_s, u"library"_s, u"songs"_s}, output, error), error.constData());
    QVERIFY2(runCli({u"library"_s, u"add"_s, music, u"--kind"_s, u"music"_s}, output, error),
             error.constData());
    checkPaths(u"songs"_s, track, "song");
    checkPaths(u"playlists"_s, playlist, "playlist");
}

QTEST_GUILESS_MAIN(CliIndexedPathsTest)
#include "cli-indexed-paths-test.moc"
