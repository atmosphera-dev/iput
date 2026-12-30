// SPDX-License-Identifier: GPL-3.0-or-later
#include "choices.h"

namespace IPut::Client {
using namespace Qt::StringLiterals;

const QList<Choice> &choices(ChoiceKind kind) {
    // Keys match the daemon's settings and browse vocabulary. The GUI folder
    // menu deliberately does not offer the separately accepted legacy Movies kind.
    // A folder choice's detail names its glyph.
    static const QList<Choice> folders{{u"music"_s, u"Music"_s, u"music"_s},
                                       {u"music-videos"_s, u"Music videos"_s, u"movie"_s},
                                       {u"all"_s, u"Music & Videos"_s, u"music-movie"_s}};
    static const QList<Choice> accents{{u"body"_s, u"Device"_s, {}},
                                       {u"wheel"_s, u"Click wheel"_s, {}}};
    static const QList<Choice> icons{{u"plastic"_s, u"Plastic"_s, {}},
                                     {u"neon"_s, u"Neon"_s, {}},
                                     {u"drawing"_s, u"Drawing"_s, {}}};
    static const QList<Choice> plugActions{
        {u"nothing"_s, u"Do nothing"_s, u"Wait for you to open iPut."_s},
        {u"open"_s, u"Open iPut"_s, u"Show what's on your iPod and let you decide when to sync."_s},
        {u"sync-eject"_s, u"Sync and eject"_s,
         u"Apply Library changes automatically, then eject your iPod."_s}};
    static const QList<Choice> framing{{u"fill"_s, u"Fill the screen"_s, {}},
                                       {u"whole"_s, u"Show the whole picture"_s, {}}};
    static const QList<Choice> audioFormats{{u"aac"_s, u"AAC"_s, {}}, {u"mp3"_s, u"MP3"_s, {}}};
    static const QList<Choice> backupPolicies{{u"off"_s, u"Off"_s, {}},
                                              {u"connect"_s, u"On connect"_s, {}},
                                              {u"sync"_s, u"Before sync"_s, {}}};
    static const QList<Choice> views{{u"playlists"_s, u"Playlists"_s, u"playlist"_s},
                                     {u"artists"_s, u"Artists"_s, u"user"_s},
                                     {u"albums"_s, u"Albums"_s, u"disc"_s},
                                     {u"songs"_s, u"Songs"_s, u"music"_s},
                                     {u"music-videos"_s, u"Music Videos"_s, u"movie"_s},
                                     {u"files"_s, u"Folders & Files"_s, u"folders"_s}};
    static const QList<Choice> orders{{u"name"_s, u"Name"_s, u"sort-ascending-letters"_s},
                                      {u"added"_s, u"Recently added"_s, u"calendar-plus"_s},
                                      {u"last-played"_s, u"Last played"_s, u"history"_s},
                                      {u"most-played"_s, u"Most played"_s, u"chart-bar"_s}};
    switch (kind) {
    case ChoiceKind::Folder:
        return folders;
    case ChoiceKind::Accent:
        return accents;
    case ChoiceKind::AppIcon:
        return icons;
    case ChoiceKind::PlugAction:
        return plugActions;
    case ChoiceKind::BackupPolicy:
        return backupPolicies;
    case ChoiceKind::Framing:
        return framing;
    case ChoiceKind::AudioFormat:
        return audioFormats;
    case ChoiceKind::MediaView:
        return views;
    case ChoiceKind::SortOrder:
        return orders;
    }
    Q_UNREACHABLE();
}

QString choiceKey(ChoiceKind kind, qsizetype index) {
    const auto &options = choices(kind);
    return index >= 0 && index < options.size() ? options.at(index).key : QString();
}

int choiceIndex(ChoiceKind kind, const QString &key) {
    const auto &options = choices(kind);
    for (int i = 0; i < options.size(); ++i)
        if (options.at(i).key == key)
            return i;
    return -1;
}

QString choiceLabel(ChoiceKind kind, const QString &key) {
    // A committed legacy value has a label but is not a choice for new folders.
    if (kind == ChoiceKind::Folder && key == u"movies"_s)
        return u"Movies"_s;
    const auto index = choiceIndex(kind, key);
    return index < 0 ? QString() : choices(kind).at(index).label;
}

QString folderKindIcon(const QString &key) {
    if (key == u"movies"_s)
        return u"movie"_s;
    const auto index = choiceIndex(ChoiceKind::Folder, key);
    return index < 0 ? QString() : choices(ChoiceKind::Folder).at(index).detail;
}

bool libraryOnlyView(const QString &view) {
    return view == u"files"_s;
}

QList<Choice> stagingViews() {
    QList<Choice> result;
    for (const auto &view : choices(ChoiceKind::MediaView))
        if (!libraryOnlyView(view.key))
            result.append(view);
    return result;
}

QString defaultFolderKind() {
    return choiceKey(ChoiceKind::Folder, 0);
}

QStringList stableDeviceOrder(const QStringList &previous, const QStringList &inventory) {
    QStringList paths;
    for (const auto &path : previous)
        if (inventory.contains(path))
            paths.append(path);
    for (const auto &path : inventory)
        if (!paths.contains(path))
            paths.append(path);
    return paths;
}

QString settingsDevicePath(const QStringList &paths, const QString &selection,
                           bool explicitSelection) {
    if (!explicitSelection)
        return paths.value(0);
    return paths.contains(selection) ? selection : QString();
}

int deviceChoiceIndex(const QList<DeviceChoice> &options, const QString &path) {
    for (int i = 0; i < options.size(); ++i)
        if (options.at(i).path == path)
            return i;
    return -1;
}

QString deviceChoicePath(const QList<DeviceChoice> &options, qsizetype index) {
    return index >= 0 && index < options.size() && options.at(index).enabled
               ? options.at(index).path
               : QString();
}

} // namespace IPut::Client
