// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QProcess>
#include <QStringList>

namespace iput::test {

inline bool ffmpeg(const QStringList &args, QByteArray &error) {
    using namespace Qt::StringLiterals;
    QProcess process;
    process.start(u"ffmpeg"_s, QStringList{u"-nostdin"_s, u"-v"_s, u"error"_s} + args);
    if (!process.waitForStarted() || !process.waitForFinished(30000)) {
        error = process.errorString().toUtf8();
        if (process.state() != QProcess::NotRunning) {
            process.kill();
            process.waitForFinished();
        }
        return false;
    }
    error = process.readAllStandardError();
    return process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
}

inline bool videoFixture(const QString &path, QByteArray &error,
                         const QString &profile = QStringLiteral("baseline")) {
    using namespace Qt::StringLiterals;
    return ffmpeg({u"-f"_s,         u"lavfi"_s,
                   u"-i"_s,         u"testsrc2=size=96x64:rate=25:duration=2"_s,
                   u"-f"_s,         u"lavfi"_s,
                   u"-i"_s,         u"anullsrc=r=44100:cl=stereo"_s,
                   u"-shortest"_s,  u"-c:a"_s,
                   u"aac"_s,        u"-b:a"_s,
                   u"128k"_s,       u"-c:v"_s,
                   u"libx264"_s,    u"-profile:v"_s,
                   profile,         u"-level:v"_s,
                   u"3.0"_s,        u"-pix_fmt"_s,
                   u"yuv420p"_s,    u"-movie_timescale"_s,
                   u"1000"_s,       u"-movflags"_s,
                   u"+faststart"_s, u"-f"_s,
                   u"mp4"_s,        path},
                  error);
}

// A 10 fps H.264/AAC fixture from a filter graph ending in [v], with silent audio.
inline bool lavfiVideo(const QString &path, const QString &graph, int seconds, QByteArray &error) {
    using namespace Qt::StringLiterals;
    return ffmpeg({u"-f"_s,
                   u"lavfi"_s,
                   u"-i"_s,
                   u"anullsrc=r=44100:cl=stereo"_s,
                   u"-filter_complex"_s,
                   graph,
                   u"-map"_s,
                   u"[v]"_s,
                   u"-map"_s,
                   u"0:a"_s,
                   u"-t"_s,
                   QString::number(seconds),
                   u"-c:v"_s,
                   u"libx264"_s,
                   u"-preset"_s,
                   u"ultrafast"_s,
                   u"-g"_s,
                   u"10"_s,
                   u"-pix_fmt"_s,
                   u"yuv420p"_s,
                   u"-c:a"_s,
                   u"aac"_s,
                   u"-f"_s,
                   u"mp4"_s,
                   path},
                  error);
}

} // namespace iput::test
