// SPDX-License-Identifier: GPL-3.0-or-later
#include "app-icon.h"
#include "desktop-entry.h"
#include "iput-dbus-contract.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>
#include <QStyleHints>
#include <algorithm>
#include <filesystem>

namespace iput::app {
using namespace Qt::StringLiterals;

namespace {
QString variant(const QString &style, Qt::ColorScheme scheme) {
    if (style != u"plastic" && style != u"neon" && style != u"drawing")
        return {};
    const auto theme = scheme == Qt::ColorScheme::Dark ? u"dark"_s : u"light"_s;
    return style + u'-' + theme;
}

// Replace in place atomically, and leave identical files (and their mtimes) alone.
IconFileUpdate updateFile(const QByteArray &bytes, const QString &destination) {
    {
        QFile current(destination);
        if (current.open(QIODevice::ReadOnly) && current.readAll() == bytes &&
            current.error() == QFileDevice::NoError)
            return IconFileUpdate::Unchanged;
    }
    if (!QDir().mkpath(QFileInfo(destination).absolutePath()))
        return IconFileUpdate::Failed;
    QSaveFile file(destination);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit()
               ? IconFileUpdate::Updated
               : IconFileUpdate::Failed;
}

IconFileUpdate updateLauncherIcon(const QString &source, const QString &destination) {
    QFile input(source);
    if (!input.open(QIODevice::ReadOnly))
        return IconFileUpdate::Failed;
    const auto bytes = input.readAll();
    if (bytes.isEmpty() || input.error() != QFileDevice::NoError)
        return IconFileUpdate::Failed;
    return updateFile(bytes, destination);
}

void touchHicolor(const QString &dataHome) {
    const auto path = dataHome + u"/icons/hicolor"_s;
    std::error_code error;
    std::filesystem::last_write_time(QFile::encodeName(path).constData(),
                                     std::filesystem::file_time_type::clock::now(), error);
    if (error)
        qWarning().noquote() << "Could not update the hicolor directory timestamp:" << path;
    const auto cacheUpdater = QStandardPaths::findExecutable(u"gtk-update-icon-cache"_s);
    if (!cacheUpdater.isEmpty())
        QProcess::startDetached(cacheUpdater, {u"-f"_s, u"-t"_s, path});
}

void broadcastIconChanged(const QString &name) {
    auto message = QDBusMessage::createSignal(u"/org/atmosphera/IconResolver"_s,
                                              u"org.atmosphera.IconResolver"_s, u"IconChanged"_s);
    message << name;
    QDBusConnection::sessionBus().send(message);
}
} // namespace

QString iconResourcePath(const QString &style, Qt::ColorScheme scheme, int size) {
    const auto set = variant(style, scheme);
    if (set.isEmpty() || std::ranges::find(iconSizes, size) == iconSizes.end())
        return {};
    return u":/iput/icons/%1/%2.png"_s.arg(set).arg(size);
}

QString launcherIconPath(const QString &dataHome, const QString &iconName, int size) {
    return u"%1/icons/hicolor/%2x%2/apps/%3.png"_s.arg(dataHome, QString::number(size), iconName);
}

QString variantIconName(const QString &appId, const QString &style, Qt::ColorScheme scheme) {
    const auto set = variant(style, scheme);
    return set.isEmpty() ? QString() : appId + u'-' + set;
}

QString userDesktopEntryPath(const QString &dataHome, const QString &appId) {
    return u"%1/applications/%2.desktop"_s.arg(dataHome, appId);
}

QByteArray renderDesktopEntry(const QString &appId, const QString &iconName) {
    return QByteArray(desktopEntryTemplate)
        .replace("@IPUT_DESKTOP_ICON@", (iconName.isEmpty() ? appId : iconName).toUtf8());
}

struct DesktopEntryFields {
    qsizetype icon = -1;
    bool managed = false;
};

static DesktopEntryFields desktopEntryFields(const QList<QByteArray> &lines) {
    bool desktopEntry = false;
    DesktopEntryFields fields;
    for (qsizetype i = 0; i < lines.size(); ++i) {
        const auto line = lines.at(i).trimmed();
        if (line.startsWith('[') && line.endsWith(']')) {
            if (desktopEntry)
                break;
            desktopEntry = line == "[Desktop Entry]";
        }
        if (!desktopEntry)
            continue;
        const auto equals = line.indexOf('=');
        if (equals < 0)
            continue;
        const auto key = line.first(equals).trimmed();
        if (key == "X-IPut-Managed" && line.sliced(equals + 1).trimmed() == "true")
            fields.managed = true;
        if (key == "Icon")
            fields.icon = i;
    }
    return fields;
}

static QByteArray updateDesktopIcon(const QByteArray &current, const QString &appId,
                                    const QString &iconName) {
    // Keep line endings, comments, localized keys and other groups as written.
    auto lines = current.split('\n');
    const auto [icon, managed] = desktopEntryFields(lines);
    if (managed)
        return renderDesktopEntry(appId, iconName);
    if (icon < 0)
        return current;
    const auto &original = lines.at(icon);
    auto line = original.first(original.indexOf('=') + 1) +
                (iconName.isEmpty() ? appId : iconName).toUtf8();
    if (original.endsWith('\r'))
        line += '\r';
    lines[icon] = line;
    return lines.join('\n');
}

IconFileUpdate updateUserDesktopEntry(const QString &dataHome, const QString &appId,
                                      const QString &iconName) {
    const auto path = userDesktopEntryPath(dataHome, appId);
    if (!QFileInfo::exists(path))
        return updateFile(renderDesktopEntry(appId, iconName), path);
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return IconFileUpdate::Failed;
    const auto current = file.readAll();
    if (file.error() != QFileDevice::NoError)
        return IconFileUpdate::Failed;
    return updateFile(updateDesktopIcon(current, appId, iconName), path);
}

void migrateLegacyLauncher(const QString &dataHome) {
    if (dataHome.isEmpty())
        return;
    const auto legacyAppId = u"org.iput.IPut"_s;
    const auto path = userDesktopEntryPath(dataHome, legacyAppId);
    const QFileInfo entry(path);
    QString keptIcon;
    if (entry.exists() || entry.isSymLink()) {
        QFile desktop(path);
        if (entry.isSymLink() || !entry.isFile() || !desktop.open(QIODevice::ReadOnly)) {
            qInfo().noquote() << "Leaving the unreadable or non-regular legacy desktop entry:"
                              << path;
            return;
        }
        const auto lines = desktop.readAll().split('\n');
        if (desktop.error() != QFileDevice::NoError) {
            qWarning().noquote() << "Could not read the legacy desktop entry:" << path;
            return;
        }
        const auto fields = desktopEntryFields(lines);
        if (fields.managed) {
            if (!desktop.remove()) {
                qWarning().noquote() << "Could not remove the legacy desktop entry:" << path;
                return;
            }
        } else {
            qInfo().noquote() << "Leaving the unmanaged legacy desktop entry:" << path;
            if (fields.icon >= 0) {
                const auto &line = lines.at(fields.icon);
                keptIcon = QString::fromUtf8(line.sliced(line.indexOf('=') + 1).trimmed());
            }
        }
    }

    // A named icon can be resolved at any size; an absolute path names one file.
    const bool absoluteIcon = QDir::isAbsolutePath(keptIcon);
    const auto keptFile = absoluteIcon ? QDir::cleanPath(keptIcon) : keptIcon + u".png"_s;
    const QDir hicolor(dataHome + u"/icons/hicolor"_s);
    for (const auto &size :
         hicolor.entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks)) {
        const QDir apps(hicolor.filePath(size + u"/apps"_s));
        if (QFileInfo(apps.path()).isSymLink())
            continue;
        for (const auto &icon :
             apps.entryList({legacyAppId + u"*.png"_s},
                            QDir::Files | QDir::NoSymLinks | QDir::CaseSensitive)) {
            const auto iconPath = apps.filePath(icon);
            if ((absoluteIcon ? QDir::cleanPath(iconPath) : icon) == keptFile)
                continue;
            if (!QFile::remove(iconPath))
                qWarning().noquote() << "Could not remove the legacy launcher icon:" << iconPath;
        }
    }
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
    const auto iconName = variantIconName(appId, m_style, scheme);
    auto systemDataDirs = QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation);
    systemDataDirs.removeAll(dataHome);
    bool iconsChanged = false;
    QIcon windowIcon;
    for (const auto size : iconSizes) {
        const auto path = iconResourcePath(m_style, scheme, size);
        windowIcon.addFile(path, QSize(size, size));
        if (dataHome.isEmpty() || std::ranges::any_of(systemDataDirs, [&](const auto &dir) {
                const QFileInfo installed(launcherIconPath(dir, iconName, size));
                return installed.isFile() && installed.isReadable();
            }))
            continue;
        const auto destination = launcherIconPath(dataHome, iconName, size);
        const auto result = updateLauncherIcon(path, destination);
        if (result == IconFileUpdate::Failed)
            qWarning().noquote() << "Could not update the launcher icon:" << destination;
        iconsChanged |= result == IconFileUpdate::Updated;
    }
    if (iconsChanged)
        touchHicolor(dataHome);
    bool desktopChanged = false;
    if (!dataHome.isEmpty()) {
        // Make local fallback icons available before publishing their name.
        const auto result = updateUserDesktopEntry(dataHome, appId, iconName);
        if (result == IconFileUpdate::Failed)
            qWarning().noquote() << "Could not update the desktop entry:"
                                 << userDesktopEntryPath(dataHome, appId);
        desktopChanged = result == IconFileUpdate::Updated;
    }
    if (iconsChanged || desktopChanged) {
        broadcastIconChanged(appId);
        broadcastIconChanged(iconName);
    }
    qGuiApp->setWindowIcon(windowIcon);
    if (m_window)
        m_window->setIcon(windowIcon);
    emit sourceChanged();
}

} // namespace iput::app
