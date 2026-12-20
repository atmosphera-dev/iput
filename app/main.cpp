// SPDX-License-Identifier: GPL-3.0-or-later
#include "iput-dbus-contract.h"
#include "app-icon.h"
#include "bridge/app-session.h"

#include <QCommandLineParser>
#include <QDBusAbstractAdaptor>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDebug>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>

namespace {
using namespace Qt::StringLiterals;
constexpr auto Application = "org.freedesktop.Application";
constexpr auto ShowDevice = "show-device";

bool validGuid(const QString &guid) {
    static const QRegularExpression hex(u"\\A[0-9A-Fa-f]{16}\\z"_s);
    return hex.match(guid).hasMatch();
}

class Activation : public QDBusAbstractAdaptor {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.Application")

public:
    explicit Activation(QObject *parent) : QDBusAbstractAdaptor(parent) {}

    void attach(QQuickWindow *window) {
        m_window = window;
        show(m_guid);
    }

public slots:
    void Activate(const QVariantMap &) { show({}); }

    void ActivateAction(const QString &action, const QVariantList &args, const QVariantMap &,
                        const QDBusMessage &message) {
        if (action == ShowDevice && args.size() == 1 && validGuid(args.first().toString())) {
            show(args.first().toString().toUpper());
        } else {
            reject(message, u"org.freedesktop.DBus.Error.InvalidArgs"_s);
        }
    }

    void Open(const QStringList &, const QVariantMap &, const QDBusMessage &message) {
        reject(message, u"org.freedesktop.DBus.Error.NotSupported"_s);
    }

private slots:
private:
    void show(const QString &guid) {
        if (!guid.isEmpty())
            m_guid = guid;
        if (!m_window)
            return;
        if (!guid.isEmpty())
            QMetaObject::invokeMethod(m_window, "showDevice", Q_ARG(QString, guid));
        m_window->show();
        m_window->raise();
        m_window->requestActivate();
    }

    void reject(const QDBusMessage &message, const QString &error) {
        message.setDelayedReply(true);
        QDBusConnection::sessionBus().send(
            message.createErrorReply(error, u"Unsupported request"_s));
    }

    QQuickWindow *m_window = nullptr;
    QString m_guid;
};
} // namespace

int main(int argc, char **argv) {
    QGuiApplication app(argc, argv);
    app.setApplicationName(u"iPut"_s);
    app.setDesktopFileName(QString::fromLatin1(iput::dbus::App));

    QCommandLineParser parser;
    parser.addHelpOption();
    const QCommandLineOption coldLoad(u"quit-after-load"_s, u"Quit once the window loads."_s);
    const QCommandLineOption showDevice(u"show-device"_s, u"Show this iPod."_s, u"guid"_s);
    parser.addOption(coldLoad);
    parser.addOption(showDevice);
    parser.process(app);
    const auto guid = parser.value(showDevice).toUpper();
    if (parser.isSet(showDevice) && !validGuid(guid))
        parser.showHelp(2);

    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected())
        return 1;
    QObject endpoint;
    auto *activation = new Activation(&endpoint);
    if (!bus.registerObject(iput::dbus::AppPath, &endpoint, QDBusConnection::ExportAdaptors))
        return 1;
    auto *interface = bus.interface();
    const auto registration =
        interface->registerService(iput::dbus::App, interface->DontQueueService);
    if (!registration.isValid())
        return 1;
    if (registration.value() != interface->ServiceRegistered) {
        if (parser.isSet(coldLoad))
            return 1;
        auto call =
            QDBusMessage::createMethodCall(iput::dbus::App, iput::dbus::AppPath, Application,
                                           guid.isEmpty() ? "Activate" : "ActivateAction");
        call.setAutoStartService(false);
        if (!guid.isEmpty())
            call << QString::fromLatin1(ShowDevice) << QVariantList{guid};
        call << QVariantMap{};
        return bus.call(call, QDBus::Block, 3000).type() == QDBusMessage::ReplyMessage ? 0 : 1;
    }

    iput::app::migrateLegacyLauncher(
        QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation));
    IPut::Client::ServiceConnection connection(bus);
    AppSession session(connection);
    QQmlApplicationEngine engine;
    engine.setInitialProperties({{u"selectedGuid"_s, guid}});
    engine.loadFromModule(u"IPut.App"_s, u"Main"_s);
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
    if (!window) {
        bus.unregisterService(iput::dbus::App);
        return 1;
    }
    activation->attach(window);
    if (parser.isSet(coldLoad)) {
        const auto quitIfLoaded = [&session] {
            if (session.loaded())
                QCoreApplication::quit();
        };
        QObject::connect(&session, &AppSession::loadedChanged, &app, quitIfLoaded,
                         Qt::QueuedConnection);
        QTimer::singleShot(0, &app, quitIfLoaded);
        QTimer::singleShot(12000, &app, [] {
            qCritical("iput-app: timed out waiting for the initial lists");
            QCoreApplication::exit(1);
        });
    }
    connection.start();
    const int result = app.exec();
    bus.unregisterService(iput::dbus::App);
    return result;
}

#include "main.moc"
