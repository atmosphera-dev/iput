// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QStringList>

namespace IPut::Client {

struct Choice {
    QString key, label, detail;
};

enum class ChoiceKind {
    Folder,
    Accent,
    AppIcon,
    PlugAction,
    BackupPolicy,
    Framing,
    AudioFormat,
    MediaView,
    SortOrder
};
const QList<Choice> &choices(ChoiceKind kind);
QString choiceKey(ChoiceKind kind, qsizetype index);
int choiceIndex(ChoiceKind kind, const QString &key);
QString choiceLabel(ChoiceKind kind, const QString &key);
QString defaultFolderKind();
// A view only the Library browses (Folders & Files); a device's staging has no such tab.
bool libraryOnlyView(const QString &view);
// The view catalog without the Library-only views, for a device's staging tabs.
QList<Choice> stagingViews();
// Glyph for a folder kind, including the committed legacy Movies kind.
QString folderKindIcon(const QString &key);

// Keep retained devices in place, appending new ones in inventory order.
QStringList stableDeviceOrder(const QStringList &previous, const QStringList &inventory);
QString settingsDevicePath(const QStringList &paths, const QString &selection,
                           bool explicitSelection);

struct DeviceChoice {
    QString path, label;
    bool enabled = false;
    bool operator==(const DeviceChoice &) const = default;
};
int deviceChoiceIndex(const QList<DeviceChoice> &options, const QString &path);
QString deviceChoicePath(const QList<DeviceChoice> &options, qsizetype index);

} // namespace IPut::Client
