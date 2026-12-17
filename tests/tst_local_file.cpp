// SPDX-License-Identifier: GPL-3.0-or-later
#include "local-file.h"

#include <QtTest>

class LocalFileTest : public QObject {
    Q_OBJECT
private slots:
    void coverName() {
        const LocalFile file;
        const QUrl picked(QStringLiteral("file:///covers/Live%20%231.png"));
        QCOMPARE(file.name(picked), QStringLiteral("Live #1.png"));
        QCOMPARE(file.path(picked), QStringLiteral("/covers/Live #1.png"));
        QVERIFY(file.path({}).isEmpty());
        QVERIFY(file.name({}).isEmpty());
    }
};

QTEST_GUILESS_MAIN(LocalFileTest)
#include "tst_local_file.moc"
