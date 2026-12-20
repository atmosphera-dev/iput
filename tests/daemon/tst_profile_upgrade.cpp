// SPDX-License-Identifier: GPL-3.0-or-later
#include "iput-dbus-contract.h"
#include "library/library_index.h"
#include "settings.h"

#include <QDBusConnectionInterface>
#include <QDBusReply>
#include <QDBusVariant>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest>

using namespace Qt::StringLiterals;
using namespace iput;

namespace {
const auto guid = u"000A27000000F00D"_s;
const auto track = u"/iput-fixture/Music/Original.mp3"_s;

QByteArray readBytes(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

QVariant busProperty(const QDBusConnection &bus, const QString &path, const QString &interface,
                     const QString &name) {
    auto call = QDBusMessage::createMethodCall(dbus::Service, path,
                                               u"org.freedesktop.DBus.Properties"_s, u"Get"_s);
    call << interface << name;
    const QDBusReply<QDBusVariant> reply = bus.call(call);
    return reply.isValid() ? reply.value().variant() : QVariant{};
}
} // namespace

class ProfileUpgradeTest : public QObject {
    Q_OBJECT

private slots:
    void opensReleasedProfile_data();
    void opensReleasedProfile();
    void libraryChanged() { ++m_libraryPublications; }

private:
    uint m_libraryPublications = 0;
};

void ProfileUpgradeTest::opensReleasedProfile_data() {
    QTest::addColumn<QString>("release");
    for (const auto *release : {"0.1.0", "0.1.1", "0.1.2", "0.1.3"})
        QTest::newRow(release) << QString::fromLatin1(release);
}

void ProfileUpgradeTest::opensReleasedProfile() {
    QFETCH(QString, release);
    const QDir fixture(QString::fromUtf8(IPUT_UPGRADE_FIXTURES) + u'/' + release);
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const daemon::Paths paths{dir.filePath(u"config/iput"_s), dir.filePath(u"data/iput"_s),
                              dir.filePath(u"cache/iput"_s), dir.filePath(u"Staging"_s)};
    QVERIFY(QDir().mkpath(paths.config + u"/devices"_s));
    QVERIFY(QDir().mkpath(paths.data + u"/devices"_s));
    const auto settingsPath = paths.config + u"/settings.json"_s;
    const auto preferencesPath = paths.deviceSettings(guid);
    const auto statePath = paths.deviceState(guid);
    QVERIFY(QFile::copy(fixture.filePath(u"settings.json"_s), settingsPath));
    QVERIFY(QFile::copy(fixture.filePath(u"device-settings.json"_s), preferencesPath));
    QVERIFY(QFile::copy(fixture.filePath(u"library.db"_s), paths.library()));
    auto state =
        QJsonDocument::fromJson(readBytes(fixture.filePath(u"device-state.json"_s))).object();
    QVERIFY(!state.isEmpty());
    state.insert(u"StagingPath"_s, paths.staging);
    {
        QFile file(statePath);
        QVERIFY(file.open(QIODevice::WriteOnly));
        const auto bytes = QJsonDocument(state).toJson();
        QCOMPARE(file.write(bytes), bytes.size());
    }

    auto bus = QDBusConnection::sessionBus();
    QVERIFY(bus.registerService(QString::fromLatin1(dbus::App)));
    const auto releaseApp =
        qScopeGuard([&] { bus.unregisterService(QString::fromLatin1(dbus::App)); });
    const auto root = QString::fromLatin1(dbus::Root);
    const auto rootInterface = QString::fromLatin1(dbus::RootInterface);
    const auto device = QString::fromLatin1(dbus::Devices) + guid;
    const auto deviceInterface = QString::fromLatin1(dbus::DeviceInterface);
    QVERIFY(bus.connect(dbus::Service, root, rootInterface, u"LibraryChanged"_s, this,
                        SLOT(libraryChanged())));
    const auto unsubscribe = qScopeGuard([&] {
        bus.disconnect(dbus::Service, root, rootInterface, u"LibraryChanged"_s, this,
                       SLOT(libraryChanged()));
    });
    auto env = QProcessEnvironment::systemEnvironment();
    for (const auto &key : {u"CONFIG"_s, u"DATA"_s, u"CACHE"_s})
        env.insert(u"XDG_"_s + key + u"_HOME"_s, dir.filePath(key.toLower()));
    const auto initialSettings = readBytes(settingsPath);
    const QStringList persisted{settingsPath,
                                preferencesPath,
                                statePath,
                                paths.library(),
                                settingsPath + u".last-good"_s,
                                statePath + u".last-good"_s};
    QList<QByteArray> firstStart;
    for (const int start : {1, 2}) {
        QProcess daemon;
        daemon.setProcessEnvironment(env);
        m_libraryPublications = 0;
        daemon.start(QString::fromUtf8(IPUT_UPGRADE_DAEMON), {});
        QVERIFY(daemon.waitForStarted());
        const auto reap = qScopeGuard([&] {
            daemon.kill();
            daemon.waitForFinished();
        });
        QTRY_VERIFY(m_libraryPublications > 0);
        QCOMPARE(busProperty(bus, root, rootInterface, u"SettingsProblem"_s), QVariant(QString{}));
        QCOMPARE(busProperty(bus, device, deviceInterface, u"Guid"_s).toString(), guid);
        QCOMPARE(busProperty(bus, device, deviceInterface, u"Name"_s).toString(),
                 u"Keepsake "_s + release);
        QCOMPARE(busProperty(bus, device, deviceInterface, u"BodyColor"_s).toString(),
                 u"#123456"_s);
        QCOMPARE(busProperty(bus, device, deviceInterface, u"WheelColor"_s).toString(),
                 u"#abcdef"_s);
        QCOMPARE(busProperty(bus, device, deviceInterface, u"PlugAction"_s).toString(),
                 u"nothing"_s);
        QCOMPARE(busProperty(bus, device, deviceInterface, u"NeedsSetup"_s), QVariant(false));
        const auto snapshot = core::LibraryIndex(paths.library(), {}, {}, true).snapshot();
        QVERIFY(snapshot);
        QMap<QString, core::FolderKind> folders;
        for (const auto &folder : snapshot->folders)
            folders.insert(folder.path, folder.kind);
        const QMap<QString, core::FolderKind> expected{
            {u"/iput-fixture/Music"_s, core::FolderKind::All},
            {u"/iput-fixture/Movies"_s, core::FolderKind::Movies}};
        QCOMPARE(folders, expected);
        QCOMPARE(snapshot->items.size(), 1);
        QCOMPARE(snapshot->items.first().path, track);
        QCOMPARE(snapshot->items.first().tags.title, u"Original"_s);
        QCOMPARE(snapshot->playlists.size(), 1);
        QCOMPARE(snapshot->playlists.first().content.entries.size(), 1);
        QCOMPARE(snapshot->playlists.first().content.entries.first().localPath, track);
        QCOMPARE(readBytes(settingsPath), initialSettings);
        const auto persistedState = QJsonDocument::fromJson(readBytes(statePath)).object();
        QCOMPARE(persistedState.value(u"InitialBackup"_s).toString(),
                 u"20260101T120000000-initial"_s);
        QCOMPARE(persistedState.value(u"InitialImport"_s), QJsonValue(true));
        QCOMPARE(persistedState.value(u"Imported"_s).toArray(),
                 QJsonArray{u"Music/Imported song.mp3"_s});
        daemon.terminate();
        QVERIFY(daemon.waitForFinished());
        QTRY_VERIFY(
            !bus.interface()->isServiceRegistered(QString::fromLatin1(dbus::Service)).value());
        QList<QByteArray> bytes;
        for (const auto &path : persisted) {
            bytes.append(readBytes(path));
            QVERIFY2(!bytes.last().isEmpty(), qPrintable(path));
        }
        if (start == 1)
            firstStart = bytes;
        else
            QCOMPARE(bytes, firstStart);
    }
}

QTEST_GUILESS_MAIN(ProfileUpgradeTest)
#include "tst_profile_upgrade.moc"
