// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDBusConnection>
#include <QObject>
#include <QUrl>
#include <functional>

namespace iput::app {

// How a folder or file reached the desktop's file manager.
enum class RevealRoute { FileManager1, Portal, Opener, Failed };
QString revealRouteName(RevealRoute route);

// Shows a folder, or a file selected in its folder, in the desktop's file manager. It asks the
// session bus org.freedesktop.FileManager1 interface first, then the desktop portal's
// OpenURI.OpenDirectory with a descriptor of the path, then opens the folder URL (xdg-open);
// FileManager1 must keep its running owner; a portal method reply is only acceptance, not success.
// Await the portal Response before stopping, then check xdg-open's exit status. Log each outcome.
class FileManagerReveal : public QObject {
    Q_OBJECT

public:
    using Opener = std::function<bool(const QUrl &)>;
    explicit FileManagerReveal(QObject *parent = nullptr);
    FileManagerReveal(QDBusConnection bus, Opener opener, QObject *parent = nullptr);

    void showFolder(const QString &path);
    void showItem(const QString &path);

signals:
    void finished(const QString &path, iput::app::RevealRoute route);

private:
    void show(const QString &path, bool item);
    void tryPortal(const QString &path, bool item);
    void useOpener(const QString &path, bool item);
    void done(const QString &path, RevealRoute route);

    QDBusConnection m_bus;
    Opener m_opener;
};

} // namespace iput::app
