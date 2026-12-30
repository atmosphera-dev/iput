// SPDX-License-Identifier: GPL-3.0-or-later
#include "logic.h"
#include "presentation.h"
#include "settings.h"
#include "work.h"
#include "history/play_history.h"

#include <QDateTime>
#include <QTemporaryDir>
#include <QtTest>
#include <algorithm>

using namespace iput::daemon;
using namespace Qt::StringLiterals;

namespace {
QVariantMap track(const QString &name, uint plays, qint64 last, qint64 added,
                  const QString &kind = u"song"_s) {
    return {{u"id"_s, name},     {u"title"_s, name},       {u"artist"_s, name},
            {u"album"_s, name},  {u"albumArtist"_s, name}, {u"kind"_s, kind},
            {u"plays"_s, plays}, {u"lastPlayed"_s, last},  {u"added"_s, added}};
}
QStringList titles(const Rows &rows) {
    QStringList result;
    for (const auto &row : rows)
        result.append(row.value(u"title"_s).toString());
    return result;
}
} // namespace

class ListOrderTest : public QObject {
    Q_OBJECT
private slots:
    void queries() {
        for (const auto &sort : sortOrders()) {
            const QVariantMap query{{u"sort"_s, sort}};
            QVERIFY(validQuery(query));
            for (const auto &view : {u"songs"_s, u"music-videos"_s, u"artists"_s, u"albums"_s}) {
                QVERIFY(validItemRequest(view, query, false, true));
                QVERIFY(validItemRequest(view, query, true, false));
            }
            QVERIFY(validItemRequest(u"files"_s, query, true, true));
            QVERIFY(!validItemRequest(u"files"_s, query, false, true));
            for (const auto &view : {u"playlists"_s, u"folders"_s, u"members"_s})
                QVERIFY(!validItemRequest(view, query, true, true));
            for (const auto &scope :
                 {QVariantMap{{u"groupKind"_s, u"album"_s}, {u"groupId"_s, u"x"_s}},
                  QVariantMap{{u"parent"_s, u"x"_s}}}) {
                auto scoped = query;
                scoped.insert(scope);
                QVERIFY(!validQuery(scoped, true));
            }
            QVERIFY(validAppSettings({{u"librarySort"_s, sort}, {u"deviceSort"_s, sort}}));
        }
        QVERIFY(validAppSettings({}));
        QCOMPARE(effectiveAppSettings({}).value(u"librarySort"_s).toString(), u"name"_s);
        QCOMPARE(effectiveAppSettings({}).value(u"deviceSort"_s).toString(), u"name"_s);
        QVERIFY(!validQuery({{u"sort"_s, 1u}}));
        QVERIFY(!validQuery({{u"sort"_s, u"bad"_s}}));
        QVERIFY(!validAppSettings({{u"librarySort"_s, u"bad"_s}}));
        QVERIFY(!validAppSettings({{u"deviceSort"_s, 1}}));
    }

    void orders_data() {
        QTest::addColumn<QString>("view");
        QTest::addColumn<QString>("sort");
        for (const auto &view :
             {u"songs"_s, u"music-videos"_s, u"artists"_s, u"albums"_s, u"files"_s})
            for (const auto &sort : sortOrders())
                QTest::newRow(qPrintable(view + u"/"_s + sort)) << view << sort;
    }
    void orders() {
        QFETCH(QString, view);
        QFETCH(QString, sort);
        const auto kind = view == u"music-videos"_s ? u"music-video"_s : u"song"_s;
        Rows tracks{track(u"Track 10"_s, 0, 0, 0, kind), track(u"Track 3"_s, 7, 300, 300, kind),
                    track(u"Track 2"_s, 7, 300, 300, kind), track(u"Track 1"_s, 2, 100, 100, kind)};
        const bool files = view == u"files"_s;
        Rows folders;
        QVariantMap query{{u"sort"_s, sort}};
        if (files) {
            folders = {{{u"id"_s, u"/library"_s}, {u"available"_s, false}}};
            for (auto &row : tracks)
                row.insert(u"path"_s, u"/library/"_s + row.value(u"title"_s).toString());
            query.insert(u"path"_s, u"/library"_s);
        }
        const QStringList name{u"Track 1"_s, u"Track 2"_s, u"Track 3"_s, u"Track 10"_s};
        const QStringList numeric{u"Track 2"_s, u"Track 3"_s, u"Track 1"_s, u"Track 10"_s};
        const auto expected = sort != u"name"_s ? numeric
                              : view == u"albums"_s
                                  ? titles(itemView(tracks, {}, folders, view, {}, true))
                                  : name;
        QCOMPARE(titles(itemView(tracks, {}, folders, view, query, true)), expected);
        query.insert(u"offset"_s, 1u);
        query.insert(u"limit"_s, 2u);
        QCOMPARE(titles(itemView(tracks, {}, folders, view, query, true)), expected.mid(1, 2));
        if (view == u"songs"_s || view == u"music-videos"_s)
            QCOMPARE(titles(itemView(tracks, {}, {}, view, {}, true)), titles(tracks));
    }

    void albumNamePreservesArtistOrder() {
        auto z = track(u"Z album"_s, 0, 0, 0);
        auto a = track(u"A album"_s, 0, 0, 0);
        z.insert(u"albumArtist"_s, u"A artist"_s);
        a.insert(u"albumArtist"_s, u"Z artist"_s);
        const auto before = itemView({a, z}, {}, {}, u"albums"_s, {}, true);
        QCOMPARE(titles(itemView({a, z}, {}, {}, u"albums"_s, {{u"sort"_s, u"name"_s}}, true)),
                 titles(before));
        QCOMPARE(titles(before), QStringList({u"Z album"_s, u"A album"_s}));
    }

    void filesUseDisplayedNamesForEveryTie() {
        auto a = track(u"Zulu title"_s, 7, 100, 100);
        auto b = track(u"Alpha title"_s, 7, 100, 100);
        auto c = track(u"Middle title"_s, 7, 100, 100);
        auto child = track(u"Child"_s, 7, 100, 100);
        a.insert(u"path"_s, u"/library/Track 2.mp3"_s);
        b.insert(u"path"_s, u"/library/Track 10.mp3"_s);
        c.insert(u"path"_s, u"/library/track 1.mp3"_s);
        child.insert(u"path"_s, u"/library/Album 2/Child.mp3"_s);
        const Rows tracks{a, b, c, child};
        const Rows folders{{{u"id"_s, u"/library"_s}, {u"available"_s, false}}};
        const QVariantMap scope{{u"path"_s, u"/library"_s}};
        const auto baseline = itemView(tracks, {}, folders, u"files"_s, scope, true);
        QCOMPARE(titles(baseline),
                 QStringList({u"Album 2"_s, u"Middle title"_s, u"Zulu title"_s, u"Alpha title"_s}));
        for (const auto &sort : sortOrders()) {
            auto query = scope;
            query.insert(u"sort"_s, sort);
            QCOMPARE(itemView(tracks, {}, folders, u"files"_s, query, true), baseline);
            query.insert(u"offset"_s, 1u);
            query.insert(u"limit"_s, 2u);
            QCOMPARE(itemView(tracks, {}, folders, u"files"_s, query, true), baseline.mid(1, 2));
        }
    }

    void cachedNameKeysMatchNaturalLess() {
        const QStringList names{u"track 10"_s, u"Track 2"_s, u"track 2"_s, u"Track 02"_s,
                                u"Track-2"_s,  u"Track 1"_s, u"Album"_s,   u"album"_s,
                                u"ALBUM"_s,    u""_s,        u"!Track"_s,  u"Track 100"_s};
        auto expected = names;
        std::stable_sort(expected.begin(), expected.end(), naturalLess);
        for (const auto &view : {u"songs"_s, u"files"_s}) {
            for (const auto &sort : sortOrders()) {
                Rows rows;
                for (const auto &name : names) {
                    auto row = track(name, 5, 100, 100);
                    row.insert(u"fileName"_s, name);
                    rows.append(row);
                }
                sortItemRows(rows, view, sort, true);
                QCOMPARE(titles(rows), expected);
            }
        }
    }

    void aggregateAndPending() {
        auto a = track(u"A"_s, 5, 100, 80);
        auto b = track(u"B"_s, 7, 200, 60);
        b.insert(u"artist"_s, u"A"_s);
        b.insert(u"album"_s, u"A"_s);
        b.insert(u"albumArtist"_s, u"A"_s);
        a.insert(u"path"_s, u"/library/sub/A"_s);
        b.insert(u"path"_s, u"/library/sub/B"_s);
        const Rows folders{{{u"id"_s, u"/library"_s}, {u"available"_s, false}}};
        for (const auto &view : {u"artists"_s, u"albums"_s, u"files"_s}) {
            const auto rows = itemView({a, b}, {}, folders, view, {}, true);
            QCOMPARE(rows.size(), 1);
            QCOMPARE(rows.first().value(u"plays"_s).toUInt(), 12u);
            QCOMPARE(rows.first().value(u"lastPlayed"_s).toLongLong(), 200);
            QCOMPARE(rows.first().value(u"added"_s).toLongLong(), 80);
        }
        a.insert(u"state"_s, u"added"_s);
        a.insert(u"dbid"_s, quint64(1));
        a.insert(u"pendingAdded"_s, false);
        b.insert(u"state"_s, u"will-be-added"_s);
        b.insert(u"pendingAdded"_s, true);
        const QVariantMap query{{u"sort"_s, u"added"_s}};
        QCOMPARE(titles(itemView({a, b}, {}, {}, u"songs"_s, query)),
                 QStringList({u"B"_s, u"A"_s}));
        QCOMPARE(titles(itemView({a, b}, {}, {}, u"songs"_s, query, true)),
                 QStringList({u"A"_s, u"B"_s}));
        b.insert(u"kind"_s, u"directory"_s);
        a.insert(u"added"_s, qint64(500));
        Rows mixed{a, b};
        for (const auto &sort : sortOrders()) {
            sortItemRows(mixed, u"files"_s, sort, true);
            QCOMPARE(mixed.first().value(u"kind"_s).toString(), u"directory"_s);
        }
    }

    void addedOrderUsesRecordedIdentity_data() {
        QTest::addColumn<QString>("state");
        QTest::addColumn<bool>("copyAfterJoin");
        QTest::newRow("before-copy") << u"none"_s << false;
        QTest::newRow("copying-before-join") << u"copying"_s << false;
        QTest::newRow("converting-before-join") << u"converting"_s << false;
        QTest::newRow("pending-state-with-record") << u"will-be-added"_s << false;
        QTest::newRow("copying-after-join") << u"none"_s << true;
    }

    void addedOrderUsesRecordedIdentity() {
        QFETCH(QString, state);
        QFETCH(bool, copyAfterJoin);
        const QTemporaryDir dir;
        iput::core::PlayHistory history(dir.filePath(u"plays.db"_s));
        iput::core::DatabaseTrack recent, existing;
        recent.dbid = 1;
        recent.tags = {.title = u"Recent"_s, .artists = {u"Artist"_s}};
        recent.durationMs = 1000;
        recent.plays.added = 200;
        existing = recent;
        existing.dbid = 2;
        existing.tags.title = u"Existing"_s;
        existing.plays.added = 100;
        QVERIFY(history.observe(u"one"_s, {recent, existing}, {}, 300));
        const auto snapshot = history.snapshot();
        QVERIFY(snapshot);
        auto recentRow = trackRow(u"recent"_s, recent.tags, 1, 1000);
        recentRow.insert(u"dbid"_s, recent.dbid);
        auto existingRow = trackRow(u"existing"_s, existing.tags, 1, 1000);
        existingRow.insert(u"dbid"_s, existing.dbid);
        existingRow.insert(u"state"_s, state);
        auto newTags = recent.tags;
        newTags.title = u"New"_s;
        auto newRow = trackRow(u"new"_s, newTags, 1, 1000);
        newRow.insert(u"state"_s, u"will-be-added"_s);
        auto rows = withPlayStats({recentRow, existingRow, newRow}, *snapshot, u"one"_s);
        if (copyAfterJoin)
            rows = withSyncRows(std::move(rows), u"existing"_s, {});
        rows = withSyncRows(std::move(rows), u"new"_s, {});
        const auto sorted = itemView(rows, {}, {}, u"songs"_s, {{u"sort"_s, u"added"_s}});
        QCOMPARE(titles(sorted), QStringList({u"New"_s, u"Recent"_s, u"Existing"_s}));
        QVERIFY(!rows.at(1).value(u"pendingAdded"_s).toBool());
        QVERIFY(rows.at(2).value(u"pendingAdded"_s).toBool());
    }

    void localDates() {
        const auto now = QDateTime(QDate(2027, 1, 1), QTime(0, 1), Qt::LocalTime);
        const auto yesterday = now.addSecs(-120).toSecsSinceEpoch();
        auto row = track(u"Song"_s, 1, yesterday, yesterday);
        auto shown = presentPlayRows({row}, {}, now).first();
        QCOMPARE(shown.value(u"playsText"_s).toString(), u"1 play"_s);
        QCOMPARE(shown.value(u"playsDetail"_s).toString(), u"Yesterday"_s);
        shown = presentPlayRows({row}, u"added"_s, now).first();
        QCOMPARE(shown.value(u"playsDetail"_s).toString(), u"Added yesterday"_s);
        const auto beforeMidnight = now.addSecs(-120);
        QCOMPARE(presentPlayRows({row}, {}, beforeMidnight).first().value(u"playsDetail"_s),
                 QVariant(u"Today"_s));
        row.insert(u"lastPlayed"_s, now.addDays(2).toSecsSinceEpoch());
        row.insert(u"added"_s, now.toSecsSinceEpoch());
        row.insert(u"plays"_s, 42u);
        shown = presentPlayRows({row}, u"added"_s, now).first();
        QCOMPARE(shown.value(u"playsText"_s).toString(), u"42 plays"_s);
        QCOMPARE(shown.value(u"playsDetail"_s).toString(), u"Added today"_s);
        QCOMPARE(presentPlayRows({row}, {}, now).first().value(u"playsDetail"_s),
                 QVariant(u"Today"_s));
        row.insert(u"lastPlayed"_s,
                   QDateTime(QDate(2026, 12, 20), QTime(12, 0), Qt::LocalTime).toSecsSinceEpoch());
        QCOMPARE(presentPlayRows({row}, {}, now).first().value(u"playsDetail"_s),
                 QVariant(u"Dec 20, 2026"_s));
        QCOMPARE(
            presentPlayRows({row}, {}, QDateTime(QDate(2026, 12, 30), QTime(12, 0), Qt::LocalTime))
                .first()
                .value(u"playsDetail"_s),
            QVariant(u"Dec 20"_s));
        row.insert(u"plays"_s, 0u);
        row.insert(u"lastPlayed"_s, qint64(0));
        shown = presentPlayRows({row}, {}, now).first();
        QVERIFY(shown.value(u"playsText"_s).toString().isEmpty());
        QVERIFY(shown.value(u"playsDetail"_s).toString().isEmpty());
    }

    void earlierAddedYears() {
        const auto now = QDateTime(QDate(2026, 12, 29), QTime(12, 0), Qt::LocalTime);
        const auto old = QDateTime(QDate(2025, 9, 30), QTime(12, 0), Qt::LocalTime);
        const auto row = track(u"Song"_s, 1, old.toSecsSinceEpoch(), old.toSecsSinceEpoch());
        QCOMPARE(presentPlayRows({row}, u"added"_s, now).first().value(u"playsDetail"_s),
                 QVariant(u"Added Sep 2025"_s));
        QCOMPARE(presentPlayRows({row}, {}, now).first().value(u"playsDetail"_s),
                 QVariant(u"Sep 30, 2025"_s));
    }

    void playlistFileAndFolderTotals() {
        auto a = track(u"A"_s, 5, 100, 80);
        auto b = track(u"B"_s, 7, 200, 60);
        a.insert(u"path"_s, u"/library/A"_s);
        b.insert(u"path"_s, u"/library/B"_s);
        const Rows playlists{{{u"id"_s, u"/library/list.m3u8"_s},
                              {u"kind"_s, u"playlist"_s},
                              {u"title"_s, u"List"_s},
                              {u"path"_s, u"/library/list.m3u8"_s},
                              {u"itemIds"_s, QStringList{u"A"_s, u"B"_s}}}};
        const Rows folders{{{u"id"_s, u"/library"_s}, {u"available"_s, false}}};
        const auto leaves =
            itemView({a, b}, playlists, folders, u"files"_s,
                     {{u"path"_s, u"/library"_s}, {u"sort"_s, u"most-played"_s}}, true);
        QCOMPARE(leaves.first().value(u"title"_s).toString(), u"List"_s);
        QCOMPARE(leaves.first().value(u"plays"_s).toUInt(), 12u);
        QCOMPARE(leaves.first().value(u"lastPlayed"_s).toLongLong(), 200);
        QCOMPARE(leaves.first().value(u"added"_s).toLongLong(), 80);
        const auto roots = itemView({a, b}, playlists, folders, u"files"_s, {}, true);
        QCOMPARE(roots.first().value(u"plays"_s).toUInt(), 12u); // No playlist double-counting.
    }

    void snapshotJoin() {
        const QTemporaryDir dir;
        iput::core::PlayHistory history(dir.filePath(u"plays.db"_s));
        iput::core::DatabaseTrack song;
        song.dbid = 123;
        song.tags = {.title = u"Song"_s, .artists = {u"Artist"_s}, .album = u"Album"_s};
        song.durationMs = 1000;
        song.plays = {5, 0, 200, 0, 100};
        QVERIFY(history.observe(u"one"_s, {song}, {{123, {u"id"_s}}}, 300));
        const auto snapshot = history.snapshot();
        QVERIFY(snapshot);
        auto row = trackRow(u"id"_s, song.tags, 1, 1000);
        row.insert(u"added"_s, qint64(50));
        auto joined = withPlayStats({row}, *snapshot).first();
        QCOMPARE(joined.value(u"plays"_s).metaType().id(), QMetaType::UInt);
        QCOMPARE(joined.value(u"plays"_s).toUInt(), 5u);
        QCOMPARE(joined.value(u"added"_s).toLongLong(), 50);
        row.insert(u"dbid"_s, quint64(123));
        joined = withPlayStats({row}, *snapshot, u"one"_s).first();
        QCOMPARE(joined.value(u"added"_s).toLongLong(), 100);
        QCOMPARE(withPlayStats({row}, *snapshot, u"two"_s).first().value(u"plays"_s).toUInt(), 0u);
        const auto final = itemView({joined}, {}, {}, u"songs"_s, {});
        QVERIFY(!final.first().contains(u"dbid"_s));
        QVERIFY(!final.first().contains(u"pendingAdded"_s));
        auto pending = trackRow(u"pending"_s, song.tags, 1, 1000);
        pending.insert(u"title"_s, u"New song"_s);
        pending.insert(u"state"_s, u"needs-conversion"_s);
        const auto deviceRows = withPlayStats({row, pending}, *snapshot, u"one"_s);
        const auto sorted = itemView(deviceRows, {}, {}, u"songs"_s, {{u"sort"_s, u"added"_s}});
        QCOMPARE(sorted.first().value(u"id"_s).toString(), u"pending"_s);
        auto otherGroup = row;
        otherGroup.insert(u"id"_s, u"other"_s);
        otherGroup.insert(u"artist"_s, u"A first"_s);
        const auto grouped =
            itemView(withPlayStats({row, pending, otherGroup}, *snapshot, u"one"_s), {}, {},
                     u"artists"_s, {{u"sort"_s, u"added"_s}});
        QCOMPARE(grouped.first().value(u"title"_s).toString(), u"Artist"_s);
        iput::core::LibraryItem item;
        item.addedAt = 77;
        item.available = false;
        QCOMPARE(libraryTrackRow(item).value(u"added"_s).toLongLong(), 77);
    }
};
QTEST_GUILESS_MAIN(ListOrderTest)
#include "tst_list_order.moc"
