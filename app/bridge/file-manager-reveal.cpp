// SPDX-License-Identifier: GPL-3.0-or-later
#include "file-manager-reveal.h"

#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusUnixFileDescriptor>
#include <QDebug>
#include <QDesktopServices>
#include <QFile>
#include <QFileInfo>
#include <fcntl.h>
#include <unistd.h>

namespace iput::app {
using namespace Qt::StringLiterals;

namespace {
constexpr int callTimeoutMs = 5000;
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
    : FileManagerReveal(QDBusConnection::sessionBus(), &QDesktopServices::openUrl, parent) {}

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
    auto *watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(call, callTimeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, path, item](QDBusPendingCallWatcher *reply) {
                reply->deleteLater();
                if (!reply->isError()) {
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
    call << QString() << QVariant::fromValue(descriptor) << QVariantMap{};
    auto *watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(call, callTimeoutMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, path, item](QDBusPendingCallWatcher *reply) {
                reply->deleteLater();
                if (!reply->isError()) {
                    done(path, RevealRoute::Portal);
                    return;
                }
                qInfo().noquote() << "File manager: portal OpenDirectory unavailable:"
                                  << reply->error().name();
                useOpener(path, item);
            });
}

void FileManagerReveal::useOpener(const QString &path, bool item) {
    const auto folder = item ? QFileInfo(path).absolutePath() : path;
    done(path, m_opener && m_opener(QUrl::fromLocalFile(folder)) ? RevealRoute::Opener
                                                                 : RevealRoute::Failed);
}

void FileManagerReveal::done(const QString &path, RevealRoute route) {
    qInfo().noquote() << "File manager:" << path << "via" << revealRouteName(route);
    emit finished(path, route);
}

} // namespace iput::app
