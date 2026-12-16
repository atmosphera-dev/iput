// SPDX-License-Identifier: GPL-3.0-or-later
#include "app-icon.h"
#include "iput-dbus-contract.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QSaveFile>
#include <QStandardPaths>
#include <QStyleHints>
#include <algorithm>

namespace iput::app {
using namespace Qt::StringLiterals;

QString iconResourcePath(const QString &style, Qt::ColorScheme scheme, int size) {
    if ((style != u"plastic" && style != u"neon" && style != u"drawing") ||
        std::ranges::find(iconSizes, size) == iconSizes.end())
        return {};
    const auto theme = scheme == Qt::ColorScheme::Dark ? u"dark"_s : u"light"_s;
    return u":/iput/icons/%1-%2/%3.png"_s.arg(style, theme).arg(size);
}

QString launcherIconPath(const QString &dataHome, const QString &appId, int size) {
    return u"%1/icons/hicolor/%2x%2/apps/%3.png"_s.arg(dataHome, QString::number(size), appId);
}

// Replace in place atomically, and leave identical files (and their mtimes) alone.
static bool updateLauncherIcon(const QString &source, const QString &destination) {
    QFile input(source);
    if (!input.open(QIODevice::ReadOnly))
        return false;
    const auto bytes = input.readAll();
    if (bytes.isEmpty() || input.error() != QFileDevice::NoError)
        return false;
    {
        QFile current(destination);
        if (current.open(QIODevice::ReadOnly) && current.readAll() == bytes)
            return true;
    }
    if (!QDir().mkpath(QFileInfo(destination).absolutePath()))
        return false;
    QSaveFile file(destination);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

AppIcon::AppIcon(QObject *parent) : QObject(parent) {
    connect(qGuiApp->styleHints(), &QStyleHints::colorSchemeChanged, this, &AppIcon::updateIcons);
}

void AppIcon::setStyle(const QString &style) {
    // The daemon supplies the default. Keep the last confirmed icon if it goes away.
    if (style == m_style || iconResourcePath(style, Qt::ColorScheme::Light, 64).isEmpty())
        return;
    m_style = style;
    updateIcons();
    emit styleChanged();
}

QUrl AppIcon::preview(const QString &style, Qt::ColorScheme scheme) const {
    const auto path = iconResourcePath(style, scheme, 64);
    return path.isEmpty() ? QUrl{} : QUrl(u"qrc"_s + path);
}

QUrl AppIcon::source() const {
    return preview(m_style, qGuiApp->styleHints()->colorScheme());
}

void AppIcon::updateIcons() {
    if (m_style.isEmpty())
        return;
    const auto scheme = qGuiApp->styleHints()->colorScheme();
    const auto appId = QString::fromLatin1(iput::dbus::App);
    const auto dataHome = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    QIcon windowIcon;
    for (const auto size : iconSizes) {
        const auto path = iconResourcePath(m_style, scheme, size);
        windowIcon.addFile(path, QSize(size, size));
        if (!dataHome.isEmpty() &&
            !updateLauncherIcon(path, launcherIconPath(dataHome, appId, size)))
            qWarning().noquote() << "Could not update the launcher icon:" << path;
    }
    qGuiApp->setWindowIcon(windowIcon);
    if (m_window)
        m_window->setIcon(windowIcon);
    emit sourceChanged();
}

} // namespace iput::app
