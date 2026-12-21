// SPDX-License-Identifier: GPL-3.0-or-later
#include "file-manager-reveal.h"

#include <QDBusMessage>
#include <QDBusConnectionInterface>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusReply>
#include <QDBusUnixFileDescriptor>
#include <QDebug>
#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QProcess>
#include <QTimer>
#include <QUuid>
#include <fcntl.h>
#include <memory>
#include <unistd.h>

namespace iput::app {
using namespace Qt::StringLiterals;

namespace {
constexpr int callTimeoutMs = 5000;

void closePortalRequest(const QDBusConnection &bus, const QString &path) {
    auto close = QDBusMessage::createMethodCall(u"org.freedesktop.portal.Desktop"_s, path,
                                                u"org.freedesktop.portal.Request"_s, u"Close"_s);
    close.setAutoStartService(false);
    qInfo().noquote() << "File manager: closing portal request" << path;
    bus.asyncCall(close, callTimeoutMs);
}

class PortalResponse : public QObject {
    Q_OBJECT
public:
    PortalResponse(QDBusConnection bus, QString path, std::shared_ptr<bool> abandoned,
                   std::function<void(bool)> callback, QObject *parent)
        : QObject(parent), m_bus(std::move(bus)), m_path(std::move(path)),
          m_abandoned(std::move(abandoned)), m_callback(std::move(callback)) {
        QTimer::singleShot(callTimeoutMs, this, [this] { complete(false); });
    }
    void complete(bool success) {
        if (m_done)
            return;
        m_done = true;
        *m_abandoned = !success;
        if (!success)
            closePortalRequest(m_bus, m_path);
        m_callback(success);
        deleteLater();
    }
public slots:
    void response(uint code, const QVariantMap &) { complete(code == 0); }

private:
    QDBusConnection m_bus;
    QString m_path;
    std::shared_ptr<bool> m_abandoned;
    std::function<void(bool)> m_callback;
    bool m_done = false;
};
} // namespace

QString revealRouteName(RevealRoute route) {
    switch (route) {
    case RevealRoute::FileManager1:
        return u"org.freedesktop.FileManager1"_s;
    case RevealRoute::Portal:
        return u"desktop portal OpenDirectory"_s;
    case RevealRoute::Opener:
        return u"URL opener"_s;
    case RevealRoute::Failed:
        break;
    }
    return u"no route"_s;
}

FileManagerReveal::FileManagerReveal(QObject *parent)
    : FileManagerReveal(QDBusConnection::sessionBus(), {}, parent) {}

FileManagerReveal::FileManagerReveal(QDBusConnection bus, Opener opener, QObject *parent)
    : QObject(parent), m_bus(std::move(bus)), m_opener(std::move(opener)) {}

void FileManagerReveal::showFolder(const QString &path) {
    show(path, false);
}

void FileManagerReveal::showItem(const QString &path) {
    show(path, true);
}

void FileManagerReveal::show(const QString &path, bool item) {
    if (!QFileInfo(path).isAbsolute()) {
        done(path, RevealRoute::Failed);
        return;
    }
    auto call = QDBusMessage::createMethodCall(
        u"org.freedesktop.FileManager1"_s, u"/org/freedesktop/FileManager1"_s,
        u"org.freedesktop.FileManager1"_s, item ? u"ShowItems"_s : u"ShowFolders"_s);
    call << QStringList{QUrl::fromLocalFile(path).toString(QUrl::FullyEncoded)} << QString();
    // Do not activate a headless or broken file-manager service just to reveal a folder.
    const auto owner = m_bus.interface()->serviceOwner(u"org.freedesktop.FileManager1"_s);
    if (!owner.isValid() || owner.value().isEmpty()) {
        qInfo() << "File manager: FileManager1 has no running owner";
        tryPortal(path, item);
        return;
    }
    call.setAutoStartService(false);
    auto *watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(call, callTimeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, path, item, expectedOwner = owner.value()](QDBusPendingCallWatcher *reply) {
                reply->deleteLater();
                const auto owner =
                    m_bus.interface()->serviceOwner(u"org.freedesktop.FileManager1"_s);
                if (!reply->isError() && owner.isValid() && owner.value() == expectedOwner) {
                    done(path, RevealRoute::FileManager1);
                    return;
                }
                qInfo().noquote() << "File manager: FileManager1 unavailable:"
                                  << reply->error().name();
                tryPortal(path, item);
            });
}

void FileManagerReveal::tryPortal(const QString &path, bool item) {
    const int fd = ::open(QFile::encodeName(path).constData(), O_PATH | O_CLOEXEC);
    if (fd < 0) {
        useOpener(path, item);
        return;
    }
    const QDBusUnixFileDescriptor descriptor(fd); // Keeps its own duplicate.
    ::close(fd);
    auto call = QDBusMessage::createMethodCall(
        u"org.freedesktop.portal.Desktop"_s, u"/org/freedesktop/portal/desktop"_s,
        u"org.freedesktop.portal.OpenURI"_s, u"OpenDirectory"_s);
    const auto token = u"iput_"_s + QUuid::createUuid().toString(QUuid::Id128);
    auto sender = m_bus.baseService().mid(1);
    sender.replace(u'.', u'_');
    const auto requestPath = u"/org/freedesktop/portal/desktop/request/%1/%2"_s.arg(sender, token);
    auto abandoned = std::make_shared<bool>(false);
    auto *response = new PortalResponse(
        m_bus, requestPath, abandoned,
        [this, path, item](bool success) {
            qInfo() << "File manager: portal response success:" << success;
            if (success)
                done(path, RevealRoute::Portal);
            else
                useOpener(path, item);
        },
        this);
    if (!m_bus.connect(u"org.freedesktop.portal.Desktop"_s, requestPath,
                       u"org.freedesktop.portal.Request"_s, u"Response"_s, response,
                       SLOT(response(uint, QVariantMap)))) {
        response->complete(false);
        return;
    }
    call << QString() << QVariant::fromValue(descriptor) << QVariantMap{{u"handle_token"_s, token}};
    // Keep the method reply alive after the response deadline so a late handle can be closed.
    auto *watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(call), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [response = QPointer<PortalResponse>(response), bus = m_bus, abandoned,
             requestPath](QDBusPendingCallWatcher *reply) {
                reply->deleteLater();
                const QDBusPendingReply<QDBusObjectPath> result = *reply;
                if (!response) {
                    if (*abandoned && !result.isError())
                        closePortalRequest(bus, result.value().path());
                    return;
                }
                if (result.isError() || result.value().path() != requestPath) {
                    qInfo().noquote()
                        << "File manager: portal OpenDirectory failed:" << result.error().name();
                    if (!result.isError())
                        closePortalRequest(bus, result.value().path());
                    response->complete(false);
                } else
                    qInfo() << "File manager: portal request accepted; awaiting Response";
            });
}

void FileManagerReveal::useOpener(const QString &path, bool item) {
    const auto folder = item ? QFileInfo(path).absolutePath() : path;
    if (m_opener) {
        done(path,
             m_opener(QUrl::fromLocalFile(folder)) ? RevealRoute::Opener : RevealRoute::Failed);
        return;
    }
    auto *process = new QProcess(this);
    connect(process, &QProcess::finished, this,
            [this, process, path](int code, QProcess::ExitStatus status) {
                qInfo().noquote() << "File manager: xdg-open exit:" << code
                                  << process->readAllStandardError();
                done(path, status == QProcess::NormalExit && code == 0 ? RevealRoute::Opener
                                                                       : RevealRoute::Failed);
                process->deleteLater();
            });
    connect(process, &QProcess::errorOccurred, this,
            [this, process, path](QProcess::ProcessError error) {
                if (error == QProcess::FailedToStart) {
                    qInfo() << "File manager: xdg-open failed to start:" << process->errorString();
                    done(path, RevealRoute::Failed);
                    process->deleteLater();
                }
            });
    qInfo().noquote() << "File manager: starting xdg-open" << folder;
    process->start(u"xdg-open"_s, {folder});
}

void FileManagerReveal::done(const QString &path, RevealRoute route) {
    qInfo().noquote() << "File manager:" << path << "via" << revealRouteName(route);
    emit finished(path, route);
}

} // namespace iput::app

#include "file-manager-reveal.moc"
