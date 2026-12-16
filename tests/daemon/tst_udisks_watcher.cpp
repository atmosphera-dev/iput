// SPDX-License-Identifier: GPL-3.0-or-later
#include "udisks-watcher.h"

#include <QDBusMetaType>
#include <QDBusVirtualObject>
#include <QtTest>

using namespace Qt::StringLiterals;
using namespace iput::daemon;

namespace {
const auto name = u"org.freedesktop.UDisks2"_s;
const auto path = u"/org/freedesktop/UDisks2"_s;
using Objects = QMap<QDBusObjectPath, QMap<QString, QVariantMap>>;

class EmptyObjectManager final : public QDBusVirtualObject {
public:
    QString introspect(const QString &) const override { return {}; }
    bool handleMessage(const QDBusMessage &message, const QDBusConnection &replyBus) override {
        if (message.interface() != u"org.freedesktop.DBus.ObjectManager" ||
            message.member() != u"GetManagedObjects")
            return false;
        ++calls;
        return replyBus.send(message.createReply(QVariant::fromValue(Objects{})));
    }
    int calls = 0;
};
} // namespace

class UdisksWatcherTest : public QObject {
    Q_OBJECT
private slots:
    void recognizesLiveOwnerAndReplacement();
};

void UdisksWatcherTest::recognizesLiveOwnerAndReplacement() {
    const auto client = QDBusConnection::sessionBus();
    auto server = QDBusConnection::connectToBus(QDBusConnection::SessionBus, u"udisks-test-one"_s);
    auto next = QDBusConnection::connectToBus(QDBusConnection::SessionBus, u"udisks-test-two"_s);
    EmptyObjectManager objects, replacement;
    QVERIFY(server.registerVirtualObject(path, &objects));
    QVERIFY(server.registerService(name));
    QVERIFY(next.registerVirtualObject(path, &replacement));
    UdisksWatcher watcher(nullptr, client);
    QVERIFY(watcher.start());
    QTRY_VERIFY(watcher.available());
    QVERIFY(objects.calls > 0);
    QVERIFY(server.unregisterService(name));
    QTRY_VERIFY(!watcher.available());
    QVERIFY(next.registerService(name));
    QTRY_VERIFY(watcher.available());
    QVERIFY(replacement.calls > 0);
}

QTEST_GUILESS_MAIN(UdisksWatcherTest)
#include "tst_udisks_watcher.moc"
