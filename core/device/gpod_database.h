// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "device/device_database.h"

#include <memory>

namespace iput::core {

// Cache only the supported uncompressed Classic layout.
QString classicDatabasePath(const QString &mount);
// libgpod's case-insensitive spelling, or the expected path when absent.
QString classicPlayCountsPath(const QString &mount);

QString databaseBackupMediaError(const QString &backup, const QString &mount);

struct DeviceVerification;

// Construct, use, close and destroy one instance on the same worker thread.
// Serialize all writers to one mount; libgpod does not need a GLib main loop.
class GpodDatabase final : public DeviceDatabase {
public:
    GpodDatabase();
    ~GpodDatabase() override;

    QString open(const QString &mountPoint, DatabaseMode mode = DatabaseMode::ReadOnly,
                 const QString &expectedGuid = {}) override;
    QList<DatabaseTrack> tracks() const override;
    QList<DatabasePlaylist> playlists() const override;
    TrackChange addTrack(const TrackInput &input) override;
    TrackChange updateTrack(quint64 dbid, const TrackInput &input) override;
    TrackChange removeTrack(quint64 dbid) override;
    PlaylistChange setPlaylist(quint64 id, const QString &name,
                               const QList<quint64> &trackIds) override;
    QString removePlaylist(quint64 id) override;
    QString setDeviceName(const QString &name) override;
    QString write() override;
    void close() override;

private:
    friend DeviceVerification verifyDevice(const QString &, qsizetype);
    struct State;
    std::unique_ptr<State> m_state;
    QString mutationError() const;
};

} // namespace iput::core
