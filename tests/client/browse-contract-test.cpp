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
};

QTEST_APPLESS_MAIN(BrowseContractTest)
#include "browse-contract-test.moc"
