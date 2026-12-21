// SPDX-License-Identifier: GPL-3.0-or-later
#include "browser.h"

#include <QtTest>

using namespace IPut::Client;
using namespace Qt::StringLiterals;

class LibraryPathTest : public QObject {
    Q_OBJECT

private slots:
    void libraryRelativePath_data() {
        QTest::addColumn<QString>("path");
        QTest::addColumn<QString>("shown");
        const auto home = u"/home/alex"_s;
        QTest::newRow("inside a folder") << home + u"/Music/03.mp3"_s << u"Music/03.mp3"_s;
        QTest::newRow("nested") << home + u"/Music/Kino/1988 - Gruppa krovi/03.mp3"_s
                                << u"Music/Kino/1988 - Gruppa krovi/03.mp3"_s;
        QTest::newRow("nested folder") << home + u"/Music/Russian Rock/1980s/Аквариум"_s
                                       << u"Music/Russian Rock/1980s/Аквариум"_s;
        QTest::newRow("innermost folder")
            << u"/mnt/NAS/Video/Clips/Lemon.m4v"_s << u"Clips/Lemon.m4v"_s;
        QTest::newRow("name prefix is not a folder")
            << home + u"/Musical/03.mp3"_s << u"~/Musical/03.mp3"_s;
        QTest::newRow("outside, in home")
            << home + u"/Downloads/03.mp3"_s << u"~/Downloads/03.mp3"_s;
        QTest::newRow("outside home") << u"/srv/media/03.mp3"_s << u"/srv/media/03.mp3"_s;
    }

    void libraryRelativePath() {
        QFETCH(QString, path);
        QFETCH(QString, shown);
        const QList<LibraryFolderName> folders{{u"/home/alex/Music"_s, u"Music"_s},
                                               {u"/mnt/NAS/Video"_s, u"Video"_s},
                                               {u"/mnt/NAS/Video/Clips/"_s, u"Clips"_s}};
        QCOMPARE(IPut::Client::libraryRelativePath(path, folders, u"/home/alex"_s), shown);
    }
};

QTEST_GUILESS_MAIN(LibraryPathTest)
#include "library-path-test.moc"
