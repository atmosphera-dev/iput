// SPDX-License-Identifier: GPL-3.0-or-later
#include "device/gpod_database.h"
#include "device/device_failure.h"
#include "io/bounded-read.h"
#include "io/one-pass-io.h"
#include "media/compatibility.h"
#include "device/device_identity.h"
#include "device/verify_device.h"
#include "files/rename.h"
#include "media/conversion_cache.h"
#include "media/device_admission.h"
#include "media/music_video.h"

#include <gpod/itdb.h>
#include <glib-object.h>

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMessageAuthenticationCode>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSet>

#include <array>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <numeric>
#include <utility>
#include <unistd.h>

namespace iput::core {
namespace {

using namespace Qt::StringLiterals;
using DbPtr = std::unique_ptr<Itdb_iTunesDB, decltype(&itdb_free)>;
using TrackPtr = std::unique_ptr<Itdb_Track, decltype(&itdb_track_free)>;
using PathPtr = std::unique_ptr<gchar, decltype(&g_free)>;

QString takeError(GError *error, DeviceFailure fallback, const QString &path) {
    auto reason = fallback;
    QString diagnostic;
    if (error) {
        diagnostic = QString::fromUtf8(error->message);
        if (error->domain == G_FILE_ERROR &&
            (error->code == G_FILE_ERROR_ACCES || error->code == G_FILE_ERROR_PERM ||
             error->code == G_FILE_ERROR_ROFS))
            reason = DeviceFailure::PermissionDenied;
        g_error_free(error);
    }
    return deviceFailure(reason, diagnostic, path);
}

QString pathOf(gchar *path) {
    const PathPtr value(path, g_free);
    return path ? QFile::decodeName(path) : QString{};
}

bool plainDirectory(const QString &path) {
    const QFileInfo info(path);
    return !path.isEmpty() && info.isDir() && !info.isSymLink();
}

bool plainFile(const QFileInfo &info) {
    return info.isFile() && !info.isSymLink();
}

bool safeArtworkDirectory(const QString &path) {
    const QFileInfo dir(path);
    if (dir.isSymLink() || (dir.exists() && !dir.isDir()))
        return false;
    const auto files = QDir(path).entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::System |
                                                QDir::NoDotAndDotDot);
    for (const auto &file : files) {
        const auto name = file.fileName();
        if ((name.compare(u"ArtworkDB"_s, Qt::CaseInsensitive) == 0 ||
             name.endsWith(u".ithmb"_s, Qt::CaseInsensitive)) &&
            !plainFile(file))
            return false;
    }
    return true;
}

QByteArray readIdentityBytes(const QString &mount) {
    const auto device = QDir(mount).filePath(u"iPod_Control/Device"_s);
    const QFileInfo path(QDir(device).filePath(u"SysInfoExtended"_s));
    if (!plainDirectory(device) || !plainFile(path))
        return {};
    auto input = readBounded(path.filePath(), InputBudget::sysInfoExtended);
    return input ? std::move(input.bytes) : QByteArray{};
}

QString existingMusicPath(const QString &music, const QFileInfo &file) {
    if (music.isEmpty() || !plainFile(file))
        return {};
    const auto realPath = file.canonicalFilePath();
    const auto relative = QDir(music).relativeFilePath(file.absoluteFilePath());
    const auto realMusic = QFileInfo(music).canonicalFilePath();
    return !realMusic.isEmpty() && !relative.startsWith(u"../"_s) &&
                   QDir::isRelativePath(relative) && realPath == QDir(realMusic).filePath(relative)
               ? file.absoluteFilePath()
               : QString{};
}

QString musicFile(Itdb_Track *track, const QString &music) {
    const auto path = pathOf(itdb_filename_on_ipod(track));
    return path.isEmpty() ? QString{} : existingMusicPath(music, QFileInfo(path));
}

bool backupMediaMatches(Itdb_Track *track, const QString &music) {
    const auto path = musicFile(track, music);
    return !path.isEmpty() && track->size > 0 && QFileInfo(path).size() == track->size;
}

Itdb_Track *findTrack(Itdb_iTunesDB *db, quint64 dbid) {
    if (dbid != 0) {
        for (auto *item = db->tracks; item; item = item->next) {
            auto *track = static_cast<Itdb_Track *>(item->data);
            if (track->dbid == dbid)
                return track;
        }
    }
    return nullptr;
}

TrackTags snapshotTags(const Itdb_Track &track) {
    TrackTags tags;
    tags.title = QString::fromUtf8(track.title);
    tags.artists = singleCredit(QString::fromUtf8(track.artist));
    tags.album = QString::fromUtf8(track.album);
    tags.albumArtists = singleCredit(QString::fromUtf8(track.albumartist));
    tags.genre = QString::fromUtf8(track.genre);
    tags.trackNumber = track.track_nr;
    tags.discNumber = track.cd_nr;
    tags.compilation = track.compilation != 0;
    tags.sortArtist = QString::fromUtf8(track.sort_artist);
    tags.sortTitle = QString::fromUtf8(track.sort_title);
    tags.sortAlbum = QString::fromUtf8(track.sort_album);
    tags.sortAlbumArtist = QString::fromUtf8(track.sort_albumartist);
    tags.kind = static_cast<MediaKind>(track.mediatype);
    return tags;
}

void setText(gchar *&field, const QString &text) {
    g_free(field);
    field = text.isEmpty() ? nullptr : g_strdup(text.toUtf8().constData());
}

void applyFields(Itdb_Track &track, const TrackInput &input) {
    const bool video = input.tags.kind == MediaKind::MusicVideo;
    const auto tags = video ? applyMusicVideoRules(input.tags) : input.tags;
    setText(track.title, tags.title);
    setText(track.artist, tags.artist());
    // NULL is the empty album on disk and avoids an untitled album group.
    setText(track.album, tags.album);
    setText(track.albumartist, tags.albumArtist());
    setText(track.genre, tags.genre);
    if (!input.mediaFile.isEmpty()) {
        const auto audio = musicAudioFormatForSuffix(QFileInfo(input.mediaFile).suffix());
        setText(track.filetype, video                               ? u"MPEG-4 video file"_s
                                : audio == MusicAudioFormat::AacM4a ? u"AAC audio file"_s
                                                                    : u"MPEG audio file"_s);
    }
    setText(track.sort_artist, tags.sortArtist);
    setText(track.sort_title, tags.sortTitle);
    setText(track.sort_album, tags.sortAlbum);
    setText(track.sort_albumartist, tags.sortAlbumArtist);
    if (video) {
        setText(track.sort_composer, {});
        setText(track.sort_tvshow, {});
    }
    track.mediatype = video ? ITDB_MEDIATYPE_MUSICVIDEO : ITDB_MEDIATYPE_AUDIO;
    track.compilation = tags.compilation;
    track.track_nr = tags.trackNumber;
    track.cd_nr = tags.discNumber;
    track.tracklen = static_cast<gint32>(input.durationMs);
}

QString validateInput(const TrackInput &input) {
    ProbeResult probe;
    probe.durationMs = input.durationMs;
    probe.sizeBytes = QFileInfo(input.mediaFile).size();
    return deviceAdmission(input.mediaFile, probe, input.tags.kind);
}

QString stageArtwork(Itdb_Device *device, Itdb_Track *track, const QString &path) {
    if (path.isEmpty())
        return {};
    if (!QFileInfo(path).isAbsolute() || !QFileInfo(path).isFile())
        return deviceFailure(DeviceFailure::InvalidMedia, u"Cannot open cover art"_s, path);
    const auto input = readBounded(path, InputBudget::coverArt);
    if (!input)
        return deviceFailure(DeviceFailure::InvalidMedia, input.message, path);
    if (input.bytes.isEmpty())
        return deviceFailure(DeviceFailure::InvalidMedia, u"Empty cover art"_s, path);
    const auto error = detail::attachDecodableArtwork(device, track, path, input.bytes);
    return error.isEmpty() ? QString{} : deviceFailure(DeviceFailure::InvalidMedia, error, path);
}

QString partialMediaPath(const QString &final, const QString &id) {
    return u"%1.iput-%2-%3.partial"_s.arg(final, id).arg(QRandomGenerator::system()->generate64(),
                                                         16, 16, u'0');
}

QString publishMediaCopy(const QString &partial, const QString &final, const QString &mount,
                         const MediaCopyJournal &journal) {
    int failure = 0;
    if (journal.publish)
        failure = journal.publish(partial, final);
    else
        renameNewFile(partial, final, nullptr, &failure);
    switch (failure) {
    case 0:
        return {};
    case EEXIST:
        return deviceFailure(DeviceFailure::UnsafePath, u"Destination exists"_s, final);
    case EINVAL:
    case ENOSYS:
    case EOPNOTSUPP:
        return deviceFailure(DeviceFailure::UnsafePath,
                             u"Filesystem lacks no-replace publication"_s, mount);
    default:
        return deviceFailure(deviceErrnoFailure(failure, DeviceFailure::WriteFailed),
                             QString::fromLocal8Bit(std::strerror(failure)), final);
    }
}

bool writeMediaCopy(const QString &source, int fd, qint64 expectedSize,
                    const std::function<void(quint64)> &progress) {
    QFile out;
    const auto report = [&](QByteArrayView chunk) {
        if (progress)
            progress(quint64(chunk.size()));
        return true;
    };
    const bool written = out.open(fd, QIODevice::WriteOnly) && copyFile(source, out, report) &&
                         out.size() == expectedSize && ::fsync(fd) == 0;
    // Durability point: release the queued cache, and the queue's duplicate of this
    // iPod descriptor, with it.
    WritebackQueue::shared().flush();
    return written;
}

QString copyNewMedia(Itdb_Track *track, const QString &mount, const QString &music,
                     const QString &source, const MediaCopyJournal &journal) {
    const auto mountBytes = QFile::encodeName(mount);
    const auto input = QFile::encodeName(source);
    GError *error = nullptr;
    const PathPtr chosen(
        itdb_cp_get_dest_filename(nullptr, mountBytes.constData(), input.constData(), &error),
        g_free);
    if (!chosen || error)
        return takeError(error, DeviceFailure::WriteFailed, mount);

    const QFileInfo output(QFile::decodeName(chosen.get()));
    const auto relative = QDir(music).relativeFilePath(output.path());
    const auto realMusic = QFileInfo(music).canonicalFilePath();
    if (realMusic.isEmpty() || relative == u".."_s || relative.startsWith(u"../"_s) ||
        !QDir::isRelativePath(relative) || !plainDirectory(output.path()) ||
        QFileInfo(output.path()).canonicalFilePath() != QDir(realMusic).filePath(relative) ||
        output.exists() || output.isSymLink())
        return deviceFailure(DeviceFailure::UnsafePath, u"Unsafe media destination"_s,
                             output.filePath());
    const auto final = output.filePath();
    const auto partial = partialMediaPath(
        final, journal.publicationId.isEmpty() ? u"standalone"_s : journal.publicationId);
    const auto partialInfo = QFileInfo(partial);
    if (partialInfo.exists() || partialInfo.isSymLink())
        return deviceFailure(DeviceFailure::UnsafePath, u"Partial path already exists"_s, partial);
    const qint64 expectedSize = QFileInfo(source).size();
    if (journal.journalCopy) {
        const auto fingerprint = sha256File(source);
        if (fingerprint.isEmpty())
            return deviceFailure(DeviceFailure::InvalidMedia, u"Cannot fingerprint media"_s,
                                 source);
        if (const auto error = journal.journalCopy(final, partial, fingerprint); !error.isEmpty())
            return deviceFailure(deviceFailureFromKey(error).value_or(DeviceFailure::WriteFailed),
                                 error, final);
    }
    const int fd = ::open(QFile::encodeName(partial).constData(),
                          O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
    if (fd < 0) {
        const int failure = errno;
        if (failure == EEXIST) {
            if (journal.rejectedPartial) {
                if (const auto rejected = journal.rejectedPartial(final); !rejected.isEmpty())
                    return deviceFailure(
                        deviceFailureFromKey(rejected).value_or(DeviceFailure::WriteFailed),
                        rejected, final);
            }
            return deviceFailure(DeviceFailure::UnsafePath, u"Partial path already exists"_s,
                                 partial);
        }
        return deviceFailure(deviceErrnoFailure(failure, DeviceFailure::WriteFailed),
                             QString::fromLocal8Bit(std::strerror(failure)), partial);
    }
    bool moved = false;
    auto cleanup = qScopeGuard([&] { QFile::remove(moved ? final : partial); });
    const bool copied = writeMediaCopy(source, fd, expectedSize, journal.copiedBytes);
    if (::close(fd) != 0 || !copied)
        return deviceFailure(deviceErrnoFailure(errno, DeviceFailure::WriteFailed),
                             u"Media copy or close failed"_s, partial);
    if (const auto error = publishMediaCopy(partial, final, mount, journal); !error.isEmpty())
        return error;
    moved = true;
    if (journal.publishedCopy) {
        if (const auto error = journal.publishedCopy(final); !error.isEmpty())
            return deviceFailure(deviceFailureFromKey(error).value_or(DeviceFailure::WriteFailed),
                                 error, final);
    }

    if (QFileInfo(output.filePath()).size() == expectedSize && expectedSize > 0 &&
        expectedSize <= std::numeric_limits<gint32>::max() &&
        itdb_cp_finalize(track, mountBytes.constData(), chosen.get(), &error) && !error) {
        cleanup.dismiss();
        return {};
    }

    return takeError(error, DeviceFailure::WriteFailed, output.filePath());
}

void adoptMedia(Itdb_Track &track, Itdb_Track &staged) {
    std::swap(track.ipod_path, staged.ipod_path);
    track.size = staged.size;
    track.filetype_marker = staged.filetype_marker;
    track.transferred = staged.transferred;
}

void adoptArtwork(Itdb_Track &track, Itdb_Track &staged) {
    std::swap(track.artwork, staged.artwork);
    track.artwork_count = staged.artwork_count;
    track.artwork_size = staged.artwork_size;
    track.has_artwork = staged.has_artwork;
    track.mhii_link = 0; // Let the artwork writer assign the new linkage.
}

void removeMemberships(Itdb_iTunesDB &db, Itdb_Track *track) {
    for (auto *item = db.playlists; item; item = item->next) {
        auto *playlist = static_cast<Itdb_Playlist *>(item->data);
        while (itdb_playlist_contains_track(playlist, track))
            itdb_playlist_remove_track(playlist, track);
    }
}

QByteArray hash58Key(const QByteArray &guid) {
    // Classic hash58 key derivation (libgpod itdb_hash58.c): SHA-1 of a fixed
    // prefix followed by forward/inverse AES S-box substitutions of pairwise LCMs.
    const auto sbox =
        QByteArray::fromHex("637c777bf26b6fc53001672bfed7ab76ca82c97dfa5947f0add4a2af9ca472c0"
                            "b7fd9326363ff7cc34a5e5f171d8311504c723c31896059a071280e2eb27b275"
                            "09832c1a1b6e5aa0523bd6b329e32f8453d100ed20fcb15b6acbbe394a4c58cf"
                            "d0efaafb434d338545f9027f503c9fa851a3408f929d38f5bcb6da2110fff3d2"
                            "cd0c13ec5f974417c4a77e3d645d197360814fdc222a908846eeb814de5e0bdb"
                            "e0323a0a4906245cc2d3ac629195e479e7c8376d8dd54ea96c56f4ea657aae08"
                            "ba78252e1ca6b4c6e8dd741f4bbd8b8a703eb5664803f60e613557b986c11d9e"
                            "e1f8981169d98e949b1e87e9ce5528df8ca1890dbfe6426841992d0fb054bb16");
    std::array<char, 256> inverse{};
    for (int i = 0; i < 256; ++i)
        inverse[quint8(sbox.at(i))] = char(i);
    QByteArray seed = QByteArray::fromHex("6723fe304533f890992107c1d012b2a10781");
    for (int i = 0; i < 8; i += 2) {
        const int a = quint8(guid.at(i));
        const int b = quint8(guid.at(i + 1));
        const int value = a && b ? std::lcm(a, b) : 1;
        for (int index : {value >> 8, value & 0xff}) {
            seed.append(sbox.at(index));
            seed.append(inverse[index]);
        }
    }
    return QCryptographicHash::hash(seed, QCryptographicHash::Sha1);
}

bool verifyHash58(const QString &path, const DeviceIdentity &identity) {
    QFile file(path);
    if (!identity.hasFireWireGuid() || !plainFile(QFileInfo(path)) ||
        !file.open(QIODevice::ReadOnly))
        return false;
    // The Classic mhbd header records the scheme at 0x30 and digest at 0x58.
    auto header = file.read(0x6c);
    if (header.size() != 0x6c || !header.startsWith("mhbd") || header.at(0x30) != '\1' ||
        header.at(0x31) != '\0')
        return false;
    const auto expected = header.mid(0x58, 20);
    header.replace(0x18, 8, QByteArray(8, '\0'));
    header.replace(0x32, 20, QByteArray(20, '\0'));
    header.replace(0x58, 20, QByteArray(20, '\0'));
    const auto key = hash58Key(QByteArray::fromHex(identity.fireWireGuid.toLatin1()));
    QMessageAuthenticationCode mac(QCryptographicHash::Sha1, key);
    mac.addData(header);
    return mac.addData(&file) && mac.result() == expected;
}

qsizetype readableThumbnails(Itdb_Device *device, Itdb_Track *track) {
    if (!itdb_track_has_thumbnails(track))
        return 0;
    auto *images = itdb_thumb_to_pixbufs(device, track->artwork->thumbnail);
    const auto count = g_list_length(images);
    g_list_free_full(images, g_object_unref);
    return count;
}

void verifyArtworkFiles(const QString &artworkDir, DeviceVerification &report) {
    const QDir dir(artworkDir);
    const QFileInfo artworkDb(dir.filePath(u"ArtworkDB"_s));
    if (!plainDirectory(artworkDir) || !plainFile(artworkDb) || artworkDb.size() <= 0)
        report.issues.append({DeviceIssueKind::ArtworkDatabase, 0, artworkDb.filePath()});

    const auto files = plainDirectory(artworkDir) ? dir.entryInfoList(QDir::Files | QDir::Hidden)
                                                  : QFileInfoList{};
    for (const auto &format : classicArtworkFormats) {
        const auto name = u"F%1"_s.arg(format.id);
        const QRegularExpression slot(u"\\A%1_[1-9][0-9]*\\.ithmb\\z"_s.arg(name),
                                      QRegularExpression::CaseInsensitiveOption);
        bool present = false;
        for (const auto &file : files) {
            if (slot.match(file.fileName()).hasMatch() && plainFile(file) && file.size() > 0) {
                present = true;
                break;
            }
        }
        if (!present)
            report.issues.append(
                {DeviceIssueKind::ArtworkCache, 0, dir.filePath(name + u"_*.ithmb"_s)});
    }
}

void verifyTracks(const QList<DatabaseTrack> &tracks, const QList<DatabasePlaylist> &playlists,
                  DeviceVerification &report) {
    QSet<quint64> ids;
    for (const auto &track : tracks) {
        if (track.dbid == 0 || ids.contains(track.dbid))
            report.issues.append({DeviceIssueKind::TrackId, track.dbid});
        ids.insert(track.dbid);
        if (track.durationMs <= 0)
            report.issues.append(
                {DeviceIssueKind::Duration, track.dbid, track.mediaPath, 1, track.durationMs});
        if (track.sizeBytes <= 0)
            report.issues.append(
                {DeviceIssueKind::Size, track.dbid, track.mediaPath, 1, track.sizeBytes});
        const QFileInfo media(track.mediaPath);
        if (!track.filePresent || !plainFile(media))
            report.issues.append({DeviceIssueKind::MissingMedia, track.dbid, track.mediaPath});
        else if (track.sizeBytes != media.size())
            report.issues.append({DeviceIssueKind::MediaSize, track.dbid, track.mediaPath,
                                  track.sizeBytes, media.size()});
    }
    for (const auto &playlist : playlists) {
        for (quint64 dbid : playlist.trackIds) {
            if (dbid == 0 || !ids.contains(dbid))
                report.issues.append({DeviceIssueKind::PlaylistReference, dbid, playlist.name});
        }
    }
}

} // namespace

struct GpodDatabase::State {
    DbPtr db{nullptr, itdb_free};
    QString mount;
    QString music;
    QByteArray writableIdentity;
};

GpodDatabase::GpodDatabase() = default;
GpodDatabase::~GpodDatabase() = default;

QString classicDatabasePath(const QString &mountPoint) {
    const auto mount = QFile::encodeName(mountPoint);
    if (!pathOf(itdb_get_itunescdb_path(mount.constData())).isEmpty())
        return {};
    const auto path = pathOf(itdb_get_itunesdb_path(mount.constData()));
    return plainFile(QFileInfo(path)) ? path : QString{};
}

QString classicPlayCountsPath(const QString &mount) {
    const auto database = classicDatabasePath(mount);
    if (database.isEmpty())
        return {};
    const auto directory = QFile::encodeName(QFileInfo(database).absolutePath());
    const gchar *parts[] = {"Play Counts", nullptr};
    const auto path = pathOf(itdb_resolve_path(directory.constData(), parts));
    return path.isEmpty() ? QFileInfo(database).dir().filePath(u"Play Counts"_s) : path;
}

QString GpodDatabase::open(const QString &mountPoint, DatabaseMode mode,
                           const QString &expectedGuid) {
    close();
    if (!QDir::isAbsolutePath(mountPoint) || mountPoint.contains(u'\0'))
        return deviceFailure(DeviceFailure::MountNotReady, u"Expected an absolute mount path"_s,
                             mountPoint);
    auto state = std::make_unique<State>();
    // Preserve the caller's descriptor-relative path across the libgpod boundary.
    state->mount = QDir::cleanPath(mountPoint);
    if (!plainDirectory(QDir(state->mount).filePath(u"iPod_Control"_s)))
        return deviceFailure(DeviceFailure::MountNotReady, u"Invalid iPod mount"_s, mountPoint);

    const auto mount = QFile::encodeName(state->mount);
    const auto music = pathOf(itdb_get_music_dir(mount.constData()));
    if (plainDirectory(music))
        state->music = music;

    const auto compressed = pathOf(itdb_get_itunescdb_path(mount.constData()));
    const auto dbPath = pathOf(itdb_get_itunesdb_path(mount.constData()));
    if (mode != DatabaseMode::ReadOnly) {
        state->writableIdentity = readIdentityBytes(state->mount);
        const auto identity = parseIdentity(state->writableIdentity, expectedGuid);
        if (expectedGuid.isEmpty() || !identity.hasFireWireGuid() || identity.databaseVersion != 3)
            return deviceFailure(DeviceFailure::IdentityUnavailable,
                                 u"Write requires matching GUID and DBVersion 3"_s, mountPoint);
        if (!identity.hasNativeArtwork || identity.usesSqlite)
            return deviceFailure(DeviceFailure::UnsupportedLayout,
                                 u"Write requires native artwork and uncompressed DB"_s,
                                 mountPoint);
        const auto tunes = pathOf(itdb_get_itunes_dir(mount.constData()));
        const auto artwork = QDir(state->mount).filePath(u"iPod_Control/Artwork"_s);
        if (!compressed.isEmpty() || !plainDirectory(tunes) || !safeArtworkDirectory(artwork))
            return deviceFailure(DeviceFailure::UnsupportedLayout,
                                 u"Unsupported or unsafe database layout"_s, mountPoint);

        const QFileInfo target(QDir(tunes).filePath(u"iTunesDB"_s));
        if (target.isSymLink() || (target.exists() && !target.isFile()) ||
            (!dbPath.isEmpty() && !plainFile(QFileInfo(dbPath))))
            return deviceFailure(DeviceFailure::UnsafePath, u"Unsafe iTunesDB path"_s, mountPoint);
    }

    if (mode == DatabaseMode::CreateNew) {
        if (!dbPath.isEmpty())
            return deviceFailure(DeviceFailure::InvalidRequest, u"Database already exists"_s,
                                 mountPoint);
        state->db.reset(itdb_new());
        itdb_set_mountpoint(state->db.get(), mount.constData());
        auto *master = itdb_playlist_new("iPod", FALSE);
        itdb_playlist_set_mpl(master);
        itdb_playlist_add(state->db.get(), master, -1);
    } else {
        GError *error = nullptr;
        state->db.reset(itdb_parse(mount.constData(), &error));
        if (!state->db || error)
            return takeError(error,
                             !compressed.isEmpty() ? DeviceFailure::UnsupportedLayout
                             : dbPath.isEmpty()    ? DeviceFailure::DatabaseMissing
                                                   : DeviceFailure::DatabaseUnreadable,
                             mountPoint);
    }
    if (mode != DatabaseMode::ReadOnly) {
        const auto *info = itdb_device_get_ipod_info(state->db->device);
        if (!info || info->ipod_generation != ITDB_IPOD_GENERATION_CLASSIC_3 ||
            !itdb_device_supports_artwork(state->db->device))
            return deviceFailure(DeviceFailure::UnsupportedLayout,
                                 u"Libgpod did not recognize Classic 7G artwork"_s, mountPoint);
    }
    m_state = std::move(state);
    return {};
}

QList<DatabaseTrack> GpodDatabase::tracks() const {
    QList<DatabaseTrack> result;
    if (!m_state)
        return result;
    for (auto *item = m_state->db->tracks; item; item = item->next) {
        auto *track = static_cast<Itdb_Track *>(item->data);
        DatabaseTrack row;
        row.dbid = track->dbid;
        row.tags = snapshotTags(*track);
        row.mediaType = track->mediatype;
        row.durationMs = track->tracklen;
        row.sizeBytes = track->size;
        row.mediaPath = musicFile(track, m_state->music);
        row.filePresent = !row.mediaPath.isEmpty();
        row.hasArtwork = track->has_artwork == 1 || itdb_track_has_thumbnails(track);
        row.plays = {track->playcount,           track->skipcount,
                     qint64(track->time_played), qint64(track->last_skipped),
                     qint64(track->time_added),  int(track->rating)};
        result.append(row);
    }
    return result;
}

QString databaseBackupMediaError(const QString &backup, const QString &mount) {
    GError *error = nullptr;
    const DbPtr db(itdb_parse(QFile::encodeName(backup).constData(), &error), itdb_free);
    if (!db || error)
        return takeError(error, DeviceFailure::DatabaseUnreadable, backup);
    const auto target = QFile::encodeName(mount);
    const auto music = pathOf(itdb_get_music_dir(target.constData()));
    itdb_set_mountpoint(db.get(), target.constData());
    QStringList missing;
    qsizetype total = 0;
    for (auto *item = db->tracks; item; item = item->next) {
        auto *track = static_cast<Itdb_Track *>(item->data);
        if (backupMediaMatches(track, music))
            continue;
        ++total;
        if (missing.size() < 10) {
            auto path = QString::fromUtf8(track->ipod_path);
            path.replace(u':', u'/');
            missing.append(u"%1 / %2 (%3)"_s.arg(QString::fromUtf8(track->title),
                                                 QString::fromUtf8(track->artist), path));
        }
    }
    if (!total)
        return {};
    if (total > missing.size())
        missing.append(u"%1 more"_s.arg(total - missing.size()));
    return deviceFailure(DeviceFailure::BackupMediaMissing,
                         u"Backup media missing or wrong size:\n"_s + missing.join(u'\n'), mount);
}

QList<DatabasePlaylist> GpodDatabase::playlists() const {
    QList<DatabasePlaylist> result;
    if (!m_state)
        return result;
    for (auto *item = m_state->db->playlists; item; item = item->next) {
        auto *playlist = static_cast<Itdb_Playlist *>(item->data);
        DatabasePlaylist row{playlist->id,
                             QString::fromUtf8(playlist->name),
                             {},
                             itdb_playlist_is_mpl(playlist) != FALSE,
                             playlist->is_spl || itdb_playlist_is_podcasts(playlist)};
        for (auto *member = playlist->members; member; member = member->next)
            row.trackIds.append(member->data ? static_cast<Itdb_Track *>(member->data)->dbid : 0);
        result.append(row);
    }
    return result;
}

QString GpodDatabase::mutationError() const {
    if (!m_state || m_state->writableIdentity.isEmpty())
        return deviceFailure(DeviceFailure::InvalidRequest, u"Database is closed or read-only"_s);
    if (readIdentityBytes(m_state->mount) != m_state->writableIdentity)
        return deviceFailure(DeviceFailure::IdentityUnavailable, u"Identity changed after open"_s,
                             m_state->mount);
    return {};
}

TrackChange GpodDatabase::addTrack(const TrackInput &input) {
    if (const auto error = mutationError(); !error.isEmpty())
        return {0, {}, error};
    if (const auto error = validateInput(input); !error.isEmpty())
        return {0, {}, deviceFailure(DeviceFailure::InvalidMedia, error, input.mediaFile)};
    auto *db = m_state->db.get();
    auto *master = itdb_playlist_mpl(db);
    if (input.mediaFile.isEmpty() || !master)
        return {
            0,
            {},
            deviceFailure(DeviceFailure::InvalidRequest, u"Missing media or master playlist"_s)};

    TrackPtr track(itdb_track_new(), itdb_track_free);
    applyFields(*track, input);
    if (const auto error = stageArtwork(db->device, track.get(), input.artworkFile);
        !error.isEmpty())
        return {0, {}, error};
    if (const auto error = copyNewMedia(track.get(), m_state->mount, m_state->music,
                                        input.mediaFile, m_copyJournal);
        !error.isEmpty())
        return {0, {}, error};
    auto *attached = track.release();
    itdb_track_add(db, attached, -1);
    itdb_playlist_add_track(master, attached, -1);
    return {attached->dbid, {}, {}};
}

TrackChange GpodDatabase::updateTrack(quint64 dbid, const TrackInput &input) {
    if (const auto error = mutationError(); !error.isEmpty())
        return {0, {}, error};
    if (const auto error = validateInput(input); !error.isEmpty())
        return {0, {}, deviceFailure(DeviceFailure::InvalidMedia, error, input.mediaFile)};
    auto *track = findTrack(m_state->db.get(), dbid);
    if (!track)
        return {0, {}, deviceFailure(DeviceFailure::InvalidRequest, u"Track not found"_s)};
    const auto oldPath = musicFile(track, m_state->music);
    if (input.mediaFile.isEmpty() &&
        (track->mediatype != static_cast<quint32>(input.tags.kind) || oldPath.isEmpty() ||
         track->size <= 0 || QFileInfo(oldPath).size() != track->size))
        return {0,
                {},
                deviceFailure(DeviceFailure::InvalidMedia, u"Track requires replacement media"_s)};

    TrackPtr staged(itdb_track_new(), itdb_track_free);
    if (const auto error = stageArtwork(m_state->db->device, staged.get(), input.artworkFile);
        !error.isEmpty())
        return {0, {}, error};
    if (!input.mediaFile.isEmpty()) {
        if (const auto error = copyNewMedia(staged.get(), m_state->mount, m_state->music,
                                            input.mediaFile, m_copyJournal);
            !error.isEmpty())
            return {0, {}, error};
        adoptMedia(*track, *staged);
    }
    if (!input.artworkFile.isEmpty())
        adoptArtwork(*track, *staged);
    applyFields(*track, input);
    return {dbid, input.mediaFile.isEmpty() ? QString{} : oldPath, {}};
}

TrackChange GpodDatabase::removeTrack(quint64 dbid) {
    if (const auto error = mutationError(); !error.isEmpty())
        return {0, {}, error};
    auto *track = findTrack(m_state->db.get(), dbid);
    if (!track)
        return {0, {}, deviceFailure(DeviceFailure::InvalidRequest, u"Track not found"_s)};
    const auto oldPath = musicFile(track, m_state->music);
    removeMemberships(*m_state->db, track);
    itdb_track_remove(track);
    return {dbid, oldPath, {}};
}

PlaylistChange GpodDatabase::setPlaylist(quint64 id, const QString &name,
                                         const QList<quint64> &trackIds) {
    if (const auto error = mutationError(); !error.isEmpty())
        return {0, error};
    if (name.isEmpty() || name.contains(u'\0') || !name.isValidUtf16())
        return {0, deviceFailure(DeviceFailure::InvalidRequest, u"Invalid playlist name"_s)};
    auto *db = m_state->db.get();
    auto *list = id ? itdb_playlist_by_id(db, id) : nullptr;
    if (id &&
        (!list || itdb_playlist_is_mpl(list) || list->is_spl || itdb_playlist_is_podcasts(list)))
        return {0, deviceFailure(DeviceFailure::InvalidRequest,
                                 u"Playlist not found or not ordinary"_s)};
    QMap<quint64, Itdb_Track *> tracksById;
    for (auto *node = db->tracks; node; node = node->next) {
        auto *track = static_cast<Itdb_Track *>(node->data);
        tracksById.insert(track->dbid, track);
    }
    QList<Itdb_Track *> members;
    for (const auto trackId : trackIds) {
        auto *track = tracksById.value(trackId);
        if (!track)
            return {0, deviceFailure(DeviceFailure::InvalidRequest, u"Unknown playlist track"_s)};
        members.append(track);
    }
    const auto utf8 = name.toUtf8();
    if (!list) {
        list = itdb_playlist_new(utf8.constData(), FALSE);
        itdb_playlist_add(db, list, -1);
    } else {
        g_free(list->name);
        list->name = g_strdup(utf8.constData());
        g_list_free(list->members);
        list->members = nullptr;
    }
    list->sortorder = ITDB_PSO_MANUAL;
    for (auto it = members.crbegin(); it != members.crend(); ++it)
        itdb_playlist_add_track(list, *it, 0);
    return {list->id, {}};
}

QString GpodDatabase::setDeviceName(const QString &name) {
    if (const auto error = mutationError(); !error.isEmpty())
        return error;
    const auto trimmed = name.trimmed();
    auto *master = itdb_playlist_mpl(m_state->db.get());
    if (trimmed.isEmpty() || name.contains(u'\0') || !name.isValidUtf16() || !master)
        return deviceFailure(DeviceFailure::InvalidRequest,
                             u"Invalid iPod name or missing master playlist"_s);
    const auto utf8 = trimmed.toUtf8();
    g_free(master->name);
    master->name = g_strdup(utf8.constData());
    return {};
}

QString GpodDatabase::removePlaylist(quint64 id) {
    if (const auto error = mutationError(); !error.isEmpty())
        return error;
    auto *list = itdb_playlist_by_id(m_state->db.get(), id);
    if (!list || itdb_playlist_is_mpl(list) || list->is_spl || itdb_playlist_is_podcasts(list))
        return deviceFailure(DeviceFailure::InvalidRequest,
                             u"Playlist not found or not ordinary"_s);
    itdb_playlist_remove(list);
    return {};
}

QString GpodDatabase::write() {
    if (const auto error = mutationError(); !error.isEmpty())
        return error;
    DeviceVerification report;
    verifyTracks(tracks(), playlists(), report);
    if (!report.ok())
        return deviceFailure(DeviceFailure::VerificationFailed,
                             u"Invalid media, IDs or playlist references"_s, m_state->mount);
    if (!itdb_playlist_mpl(m_state->db.get()))
        return deviceFailure(DeviceFailure::VerificationFailed, u"Missing master playlist"_s,
                             m_state->mount);
    GError *error = nullptr;
    // libgpod publishes iTunesDB via temp/rename. ArtworkDB and ithmb are NOT
    // a transaction with it; the caller must retain a backup and verify on disk.
    const auto success = itdb_write(m_state->db.get(), &error);
    return success && !error ? QString{}
                             : takeError(error, DeviceFailure::WriteFailed, m_state->mount);
}

void GpodDatabase::close() {
    m_state.reset();
}

bool artworkExpected(const QList<DatabaseTrack> &tracks) {
    return std::ranges::any_of(tracks, &DatabaseTrack::hasArtwork);
}

DeviceVerification verifyDevice(const QString &mountPoint, qsizetype expectedTrackCount) {
    DeviceVerification report{expectedTrackCount, 0, {}};
    GpodDatabase database;
    if (const auto error = database.open(mountPoint); !error.isEmpty()) {
        report.issues.append({DeviceIssueKind::OpenFailed, 0, mountPoint, 0, 0, error});
        return report;
    }

    const auto tracks = database.tracks();
    report.actualTrackCount = tracks.size();
    if (report.actualTrackCount != expectedTrackCount)
        report.issues.append(
            {DeviceIssueKind::TrackCount, 0, {}, expectedTrackCount, report.actualTrackCount});
    verifyTracks(tracks, database.playlists(), report);

    auto *db = database.m_state->db.get();
    const auto dbPath = QFile::decodeName(db->filename);
    if (!verifyHash58(dbPath, parseIdentity(readIdentityBytes(database.m_state->mount))))
        report.issues.append({DeviceIssueKind::Hash58, 0, dbPath});
    const auto artDir = QDir(database.m_state->mount).filePath(u"iPod_Control/Artwork"_s);
    if (artworkExpected(tracks))
        verifyArtworkFiles(artDir, report);

    for (auto *item = db->tracks; item; item = item->next) {
        auto *track = static_cast<Itdb_Track *>(item->data);
        if (track->has_artwork != 1 && !itdb_track_has_thumbnails(track))
            continue;
        const auto count = readableThumbnails(db->device, track);
        const auto expected = static_cast<qsizetype>(classicArtworkFormats.size());
        if (count < expected)
            report.issues.append(
                {DeviceIssueKind::ArtworkLink, track->dbid, artDir, expected, count});
    }
    return report;
}

} // namespace iput::core
