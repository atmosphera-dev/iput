// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QQmlEngine>
#include <QUrl>
#include <QWindow>
#include <array>

namespace iput::app {

inline constexpr std::array iconSizes{16, 24, 32, 48, 64, 128, 256, 512, 1024};
QString iconResourcePath(const QString &style, Qt::ColorScheme scheme, int size);
QString launcherIconPath(const QString &dataHome, const QString &iconName, int size);
QString variantIconName(const QString &appId, const QString &style, Qt::ColorScheme scheme);
QString userDesktopEntryPath(const QString &dataHome, const QString &appId);
QByteArray renderDesktopEntry(const QString &appId, const QString &iconName);
void migrateLegacyLauncher(const QString &dataHome);

enum class IconFileUpdate { Unchanged, Updated, Failed };
IconFileUpdate updateUserDesktopEntry(const QString &dataHome, const QString &appId,
                                      const QString &iconName);

class AppIcon : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QWindow *targetWindow MEMBER m_window REQUIRED)
    Q_PROPERTY(QString style READ style WRITE setStyle NOTIFY styleChanged)
    Q_PROPERTY(QUrl source READ source NOTIFY sourceChanged)

public:
    explicit AppIcon(QObject *parent = nullptr);
    QString style() const { return m_style; }
    void setStyle(const QString &style);
    QUrl source() const;
    Q_INVOKABLE QUrl preview(const QString &style, Qt::ColorScheme scheme) const;

signals:
    void styleChanged();
    void sourceChanged();

private:
    void updateIcons();
    QWindow *m_window = nullptr;
    QString m_style;
};

} // namespace iput::app
