// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "fixture.h"

namespace iput::test {
using namespace Qt::StringLiterals;
inline const auto FilesRoot = u"/home/anya/Music/Collections/Russian Rock"_s;
inline const auto FilesDecade = FilesRoot + u"/1980s"_s;

inline QVariantMap filesDirectory(const QString &path, uint songs, uint videos, uint playlists,
                                  quint64 size, uint fixes = 0, bool root = false,
                                  bool available = true) {
    const uint count = songs + videos + playlists;
    return {{u"id"_s, path},
            {u"path"_s, path},
            {u"kind"_s, u"directory"_s},
            {u"title"_s, path.section(u'/', -1)},
            {u"root"_s, root},
            {u"musicCount"_s, songs},
            {u"videoCount"_s, videos},
            {u"playlistCount"_s, playlists},
            {u"count"_s, count},
            {u"sizeBytes"_s, size},
            {u"needsFixCount"_s, fixes},
            {u"needsFix"_s, fixes > 0},
            {u"canFix"_s, available},
            {u"canRemove"_s, available && (count > 0 || root)},
            {u"canTrash"_s, available && !root},
            {u"available"_s, available},
            {u"state"_s, available ? u"none"_s : u"offline"_s},
            {u"stageIds"_s, available && count ? QStringList{path} : QStringList{}},
            {u"memberIds"_s, available && count ? QStringList{path} : QStringList{}}};
}

inline QVariantMap filesLeaf(const QString &name, const QString &artist, uint seconds, quint64 size,
                             const QString &kind, bool fixes = false) {
    const auto path = FilesDecade + u'/' + name;
    return {{u"id"_s, path},
            {u"path"_s, path},
            {u"fileName"_s, name},
            {u"title"_s, name},
            {u"artist"_s, artist},
            {u"durationMs"_s, seconds * 1000},
            {u"sizeBytes"_s, size},
            {u"kind"_s, kind},
            {u"state"_s, u"none"_s},
            {u"available"_s, true},
            {u"needsFix"_s, fixes},
            {u"canFix"_s, kind != u"playlist"_s},
            {u"canEdit"_s, kind != u"playlist"_s},
            {u"canRemove"_s, true},
            {u"canTrash"_s, true},
            {u"stageIds"_s, QStringList{path}},
            {u"memberIds"_s, kind == u"playlist"_s ? QStringList{path} : QStringList{}},
            {u"count"_s, kind == u"playlist"_s ? 16 : 0}};
}

inline QMap<QString, Rows> filesViewFixture() {
    const Rows roots{
        filesDirectory(u"/home/anya/Music/Live Recordings/Acoustic Sessions"_s, 128, 14, 3,
                       2700000000ULL, 4, true),
        filesDirectory(u"/mnt/Media/Concerts/Festivals/Jazz à Vienne"_s, 76, 21, 2, 4100000000ULL,
                       0, true),
        filesDirectory(FilesRoot, 364, 38, 12, 9600000000ULL, 11, true),
        filesDirectory(u"/home/anya/Videos/NPR Music/Tiny Desk Concerts"_s, 0, 64, 2, 7500000000ULL,
                       2, true),
        filesDirectory(u"/home/anya/Music/Оцифровки/Винил"_s, 216, 0, 8, 6200000000ULL, 0, true),
        filesDirectory(u"/home/anya/Music/Новые записи"_s, 0, 0, 0, 0, 0, true),
        filesDirectory(u"/mnt/NAS/Family Archive/Музыка/Фонотека"_s, 0, 0, 0, 0, 0, true, false)};
    const Rows decades{filesDirectory(FilesDecade, 44, 5, 3, 1100000000ULL, 5),
                       filesDirectory(FilesRoot + u"/1990s"_s, 320, 33, 9, 8500000000ULL, 6)};
    const Rows mixed{
        filesDirectory(FilesDecade + u"/Аквариум"_s, 18, 2, 1, 436000000, 3),
        filesDirectory(FilesDecade + u"/Кино"_s, 24, 2, 1, 528000000, 1),
        filesDirectory(FilesDecade + u"/Новые записи"_s, 0, 0, 0, 0),
        filesLeaf(u"02 - Перемен.mp4"_s, u"Кино"_s, 295, 86000000, u"music-video"_s),
        filesLeaf(u"10 - Город золотой.flac"_s, u"Аквариум"_s, 162, 18000000, u"song"_s, true),
        filesLeaf(u"Ленинградский рок-клуб.m3u8"_s, {}, 0, 2000, u"playlist"_s),
        filesLeaf(u"Я хочу быть с тобой.mp3"_s, u"Наутилус Помпилиус"_s, 263, 8400000, u"song"_s)};
    return {{QString{}, roots},
            {FilesRoot, decades},
            {FilesDecade, mixed},
            {FilesDecade + u"/Новые записи"_s, {}}};
}
} // namespace iput::test
