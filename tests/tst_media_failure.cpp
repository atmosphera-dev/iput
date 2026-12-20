// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/media_failure.h"
#include "media/process_runner.h"
#include "media/probe.h"
#include "media/tag_writer.h"

#include <QtTest>

using namespace iput::core;
using namespace Qt::StringLiterals;

class MediaFailureTest : public QObject {
    Q_OBJECT

private slots:
    void mapping() {
        for (int value = int(MediaFailure::MissingTool); value <= int(MediaFailure::Io); ++value) {
            const auto kind = MediaFailure(value);
            QCOMPARE(mediaFailureFromKey(mediaFailureKey(kind)), std::optional(kind));
            QVERIFY(!userReason(kind, MediaOperation::Inspect).isEmpty());
        }
        QVERIFY(!mediaFailureFromKey(u"unknown"));
        const auto reason = u"Cannot identify a readable MP3 or AAC/M4A container"_s;
        QCOMPARE(userReason(MediaFailure::Unreadable, MediaOperation::ImportMusic), reason);
        QCOMPARE(userReason(MediaFailure::UnsupportedContainer, MediaOperation::ImportMusic),
                 reason);
    }

    void processStatus() {
        const ProcessRequest request{.tool = u"ffprobe"_s};
        const ProcessResult result{.status = ProcessStatus::ExitFailure,
                                   .err = "MissingExecutable IPUT-STDERR-MARKER"};
        const auto error = processFailure(result, request, MediaFailure::Unreadable);
        QCOMPARE(error.kind, MediaFailure::Unreadable);
        QVERIFY(error.diagnostic.contains(u"IPUT-STDERR-MARKER"_s));
        QVERIFY(!userReason(error.kind, MediaOperation::Inspect).contains(u"IPUT-STDERR-MARKER"_s));
        QCOMPARE(processFailure({ProcessStatus::MissingExecutable}, request, error.kind).kind,
                 MediaFailure::MissingTool);
        QCOMPARE(processFailure({ProcessStatus::IdleTimeout}, request, error.kind).kind,
                 MediaFailure::TimedOut);
        QCOMPARE(processFailure({ProcessStatus::Cancelled}, request, error.kind).kind,
                 MediaFailure::Cancelled);
    }

    void invalidInput() {
        std::optional<MediaError> error;
        QCOMPARE(probeMedia({}, error).container, Container::Unknown);
        QVERIFY(error);
        QCOMPARE(error->kind, MediaFailure::Unreadable);
        const auto failedWrite = writeMediaTags({}, {}, {});
        QVERIFY(failedWrite);
        QCOMPARE(failedWrite->kind, MediaFailure::TagWriteFailed);
    }
};

QTEST_GUILESS_MAIN(MediaFailureTest)
#include "tst_media_failure.moc"
