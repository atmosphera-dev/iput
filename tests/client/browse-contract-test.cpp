// SPDX-License-Identifier: GPL-3.0-or-later
#include "client-types.h"
#include "iput-dbus-contract.h"
#include "logic.h"

#include <QDBusObjectPath>
#include <QtTest>

using namespace IPut::Client;
using namespace Qt::StringLiterals;

namespace {
const QDBusObjectPath device(QString::fromLatin1(iput::dbus::Devices) + u"000A270001020304"_s);
const auto parentId = u"playlist"_s;
constexpr uint offset = 0, limit = 5;
enum QueryField { Parent = 1, Offset = 2, Limit = 4 };
} // namespace

class BrowseContractTest : public QObject {
    Q_OBJECT
private slots:
    void daemonAcceptsBrowseArguments_data() {
        QTest::addColumn<BrowseTarget>("target");
        QTest::addColumn<bool>("library");
        QTest::addColumn<QVariantMap>("expectedDevice");
        QTest::addColumn<int>("fields");
        using Surface = BrowseTarget::Surface;
        for (int fields = 0; fields < 8; ++fields) {
            QTest::addRow("library-%d", fields)
                << BrowseTarget{Surface::Library, {}} << true << QVariantMap{} << fields;
            QTest::addRow("library-device-%d", fields)
                << BrowseTarget{Surface::Library, device} << true
                << QVariantMap{{u"device"_s, QVariant::fromValue(device)}} << fields;
            QTest::addRow("staging-%d", fields)
                << BrowseTarget{Surface::Staging, device} << false << QVariantMap{} << fields;
        }
    }

    void daemonAcceptsBrowseArguments() {
        QFETCH(BrowseTarget, target);
        QFETCH(bool, library);
        QFETCH(QVariantMap, expectedDevice);
        QFETCH(int, fields);
        BrowseQuery query;
        auto expected = expectedDevice;
        if (fields & Parent) {
            query.parent = parentId;
            expected.insert(u"parent"_s, parentId);
        }
        if (fields & Offset) {
            query.offset = offset;
            expected.insert(u"offset"_s, offset);
        }
        if (fields & Limit) {
            query.limit = limit;
            expected.insert(u"limit"_s, limit);
        }

        const auto arguments = browseArguments(target, query);
        QVERIFY(iput::daemon::validQuery(arguments, library));
        QCOMPARE(arguments.keys(), expected.keys());
        for (auto it = expected.cbegin(); it != expected.cend(); ++it) {
            const auto actual = arguments.value(it.key());
            QCOMPARE(actual.metaType(), it.value().metaType());
            QCOMPARE(actual, it.value());
        }
    }

    void typedBrowseArguments() {
        using iput::daemon::validItemRequest;
        const auto folder = u"/Music"_s;
        const auto album = u"[\"Band\",\"Shared\"]"_s;
        BrowseQuery query;
        query.folder = folder;
        query.groupKind = u"album"_s;
        query.groupId = album;
        const auto arguments = browseArguments({BrowseTarget::Surface::Library, device}, query);
        QCOMPARE(arguments, (QVariantMap{{u"folder"_s, folder},
                                         {u"groupKind"_s, u"album"_s},
                                         {u"groupId"_s, album},
                                         {u"device"_s, QVariant::fromValue(device)}}));
        const auto members = u"members"_s;
        QVERIFY(validItemRequest(members, arguments, true, true));
        const QVariantMap scoped{{u"folder"_s, folder}};
        QVERIFY(validItemRequest(members, scoped, true, true));
        QVERIFY(validItemRequest(u"albums"_s, scoped, true, true));
        QVERIFY(!validItemRequest(u"albums"_s, scoped, true, false));
        QVERIFY(!validItemRequest(u"folders"_s, scoped, true, true));
        QVERIFY(!validItemRequest(members, scoped, false, true));
        const QVariantMap group{{u"groupKind"_s, u"artist"_s}, {u"groupId"_s, u"Band"_s}};
        QVERIFY(validItemRequest(members, group, false, true));
        QVERIFY(!validItemRequest(u"artists"_s, group, false, true));
        QVERIFY(!validItemRequest(members, group, false, false));
        const QList<QVariantMap> malformed{
            {{u"folder"_s, QString{}}},
            {{u"folder"_s, 1u}},
            {{u"groupKind"_s, u"album"_s}},
            {{u"groupId"_s, album}},
            {{u"groupKind"_s, u"song"_s}, {u"groupId"_s, album}},
            {{u"groupKind"_s, 1u}, {u"groupId"_s, album}},
            {{u"groupKind"_s, u"album"_s}, {u"groupId"_s, 1u}},
            {{u"groupKind"_s, u"album"_s}, {u"groupId"_s, QString{}}},
            {{u"folder"_s, folder}, {u"parent"_s, QString{}}},
            {{u"groupKind"_s, u"album"_s}, {u"groupId"_s, album}, {u"parent"_s, parentId}}};
        for (const auto &invalid : malformed)
            QVERIFY(!validItemRequest(members, invalid, true, true));
    }

    void contentTypeComposesWithTypedBrowse() {
        using iput::daemon::validItemRequest;
        const BrowseQuery query{.folder = u"/Music"_s,
                                .groupKind = u"artist"_s,
                                .groupId = u"Band"_s,
                                .contentType = u"music"_s};
        const auto request = browseRequest(u"artists"_s, query);
        const auto map = browseArguments({BrowseTarget::Surface::Library, device}, request.query);
        QCOMPARE(request.view, u"members"_s);
        QCOMPARE(map.value(u"contentType"_s), QVariant(u"music"_s));
        QVERIFY(validItemRequest(request.view, map, true, true));
    }
};

QTEST_APPLESS_MAIN(BrowseContractTest)
#include "browse-contract-test.moc"
