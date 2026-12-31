// SPDX-License-Identifier: GPL-3.0-or-later
#include "presentation.h"
#include "accent-colors.h"
#include "device/battery.h"
#include "first-sync.h"
#include "media/cleanup.h"
#include "work.h"

#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QJsonObject>
#include <QLocale>
#include <QMetaEnum>
#include <QSet>
#include <QUrl>
#include <algorithm>

namespace iput::daemon {
using namespace Qt::StringLiterals;

namespace {
QString playDay(qint64 seconds, const QDateTime &now, bool added) {
    if (seconds <= 0)
        return {};
    const auto today = now.toLocalTime().date();
    const auto date = QDateTime::fromSecsSinceEpoch(seconds).toLocalTime().date();
    if (date >= today)
        return added ? u"Added today"_s : u"Today"_s;
    if (date == today.addDays(-1))
        return added ? u"Added yesterday"_s : u"Yesterday"_s;
    const auto day = QLocale(QLocale::English, QLocale::UnitedStates)
                         .toString(date, date.year() == today.year() ? u"MMM d"_s
                                         : added                     ? u"MMM yyyy"_s
                                                                     : u"MMM d, yyyy"_s);
    return added ? u"Added "_s + day : day;
}
} // namespace

Rows presentPlayRows(Rows rows, const QString &sort, const QDateTime &now) {
    for (auto &row : rows) {
        const auto plays = row.value(u"plays"_s).toUInt();
        row.insert(u"plays"_s, plays);
        row.insert(u"lastPlayed"_s, row.value(u"lastPlayed"_s, qint64(0)).toLongLong());
        row.insert(u"added"_s, row.value(u"added"_s, qint64(0)).toLongLong());
        row.insert(u"playsText"_s, plays == 1 ? u"1 play"_s
                                   : plays    ? u"%1 plays"_s.arg(plays)
                                              : QString());
        const bool added = sort == u"added"_s;
        row.insert(
            u"playsDetail"_s,
            playDay(row.value(added ? u"added"_s : u"lastPlayed"_s).toLongLong(), now, added));
    }
    return rows;
}

QString deviceReason(core::DeviceFailure failure) {
    using enum core::DeviceFailure;
    switch (failure) {
    case DatabaseMissing:
        return u"This iPod's music database wasn't found. Your music isn't affected; eject and reconnect, or restore from a backup."_s;
    case DatabaseUnreadable:
        return u"iPut couldn't read this iPod's music database. Eject and reconnect, or restore from a backup."_s;
    case UnsupportedLayout:
        return u"This iPod's database format isn't supported by iPut."_s;
    case WriteFailed:
        return u"iPut couldn't save changes to this iPod. Keep it connected and try again."_s;
    case MountNotReady:
        return u"This iPod isn't ready. Eject and reconnect, then try again."_s;
    case PermissionDenied:
        return u"iPut doesn't have permission to access these files. Check their access permissions and try again."_s;
    case IdentityUnavailable:
        return u"iPut couldn't identify this iPod safely. Eject and reconnect before trying again."_s;
    case UnsafePath:
        return u"iPut couldn't safely access this iPod's files. Nothing was overwritten."_s;
    case InvalidMedia:
        return u"Some media isn't ready for this iPod. Check the files before syncing again."_s;
    case InvalidRequest:
        return u"This iPod's tracks or playlists changed. Refresh and try again."_s;
    case VerificationFailed:
        return u"iPut couldn't confirm the changes on this iPod. Keep it connected and restore from a backup if needed."_s;
    case BackupFailed:
        return u"iPut couldn't finish the backup. Check available storage and try again."_s;
    case RestoreFailed:
        return u"iPut couldn't finish restoring this iPod. Keep it connected and try restoring again."_s;
    case RecordsUnreadable:
        return u"iPut couldn't read its saved settings or device records."_s;
    case RecordsWriteFailed:
        return u"iPut couldn't save its settings or device records. Check available storage and access permissions, then try again."_s;
    case EjectFailed:
        return u"iPut couldn't eject this iPod. Keep it connected and try again."_s;
    case VolumeCorrupt:
        return u"This iPod reports that its storage is damaged or not recognized, so iPut won't write to it. Nothing was changed."_s;
    case VolumeWrongFormat:
        return u"This iPod isn't formatted as FAT32, so iPut can't sync it. Nothing was changed."_s;
    case PowerOffFailed:
        return u"This iPod was unmounted, but iPut couldn't power it off. Keep it connected and try ejecting again."_s;
    case FileUnavailable:
        return u"iPut couldn't access this file. Check that it's available and that you have permission to use it."_s;
    case BackupMediaMissing:
        return u"This backup's music files are missing or changed on the iPod. Restore a full backup instead."_s;
    }
    Q_UNREACHABLE();
}

Result deviceFailureResult(const QString &error, core::DeviceFailure fallback,
                           const QString &path) {
    const auto reason = core::deviceFailureFromKey(error.section(u';', 0, 0));
    if (!reason)
        core::deviceFailure(fallback, error, path);
    const auto failure = reason.value_or(fallback);
    return {core::deviceFailureKey(failure),
            reason ? deviceReasonText(error) : deviceReason(failure)};
}

QString deviceReasonText(const QString &text) {
    const auto separator = text.indexOf(u';');
    const auto key = separator < 0 ? text : text.left(separator);
    const auto failure = core::deviceFailureFromKey(key);
    return failure ? deviceReason(*failure) + (separator < 0 ? QString{} : text.mid(separator))
                   : text;
}

core::MediaProcess::DiagnosticSink mediaDiagnostics(const QString &operation,
                                                    const QString &itemId) {
    return [operation, itemId](const QString &path, const core::MediaError &error) {
        qWarning().noquote() << operation << (itemId.isEmpty() ? path : itemId) << error.diagnostic;
    };
}

Rows uncertainStagingRows(const QList<core::SyncProblem> &problems) {
    Rows rows;
    for (const auto &problem : problems) {
        rows.append({{u"code"_s, problemCode(problem.kind)},
                     {u"path"_s, problem.path},
                     {u"reason"_s, deviceReasonText(problem.detail)},
                     {u"items"_s, QStringList{problem.path}},
                     {u"detail"_s, deviceReasonText(problem.detail)},
                     {u"count"_s, uint(problem.protectedTracks)}});
    }
    return rows;
}

Rows outcomeRows(const core::ItemOutcomes &outcomes, const QString &code) {
    Rows rows;
    for (const auto &item : outcomes.skipped) {
        const auto name = item.artist.isEmpty() ? item.title : item.title + u" / "_s + item.artist;
        const auto reason = deviceReasonText(item.reason);
        rows.append({{u"code"_s, code},
                     {u"count"_s, 1u},
                     {u"items"_s, QStringList{item.id.isEmpty() ? item.path : item.id}},
                     {u"title"_s, name},
                     {u"path"_s, item.path},
                     {u"reason"_s, reason},
                     {u"detail"_s, name.isEmpty() ? reason : name + u": "_s + reason}});
    }
    return rows;
}

QString skippedFilesText(qsizetype count) {
    return count == 1 ? u"1 file skipped"_s : u"%1 files skipped"_s.arg(count);
}

static QString outcomeDetailWithPath(const QVariantMap &row) {
    const auto path = row.value(u"path"_s).toString();
    return row.value(u"detail"_s).toString() + (path.isEmpty() ? QString{} : u" (%1)"_s.arg(path));
}

Result outcomeResult(const core::ItemOutcomes &outcomes, const QString &code, qsizetype successful,
                     OutcomeDetailDestination details, const QString &summary) {
    const auto rows = outcomeRows(outcomes, code);
    if (rows.isEmpty())
        return {};
    QString message = summary.isEmpty() ? QString() : summary + u". "_s;
    if (rows.size() == 1) {
        message += u"Skipped 1: "_s + outcomeDetailWithPath(rows.first());
    } else if (details == OutcomeDetailDestination::Message) {
        message += u"Skipped %1 items:"_s.arg(rows.size());
        for (const auto &row : rows)
            message += u'\n' + outcomeDetailWithPath(row);
    } else {
        message += skippedFilesText(rows.size());
    }
    return {successful > 0 ? QString{} : code, message, uint(rows.size())};
}

QString lastSyncText(qint64 seconds) {
    return seconds ? QDateTime::fromSecsSinceEpoch(seconds).toLocalTime().toString(Qt::ISODate)
                   : u"never"_s;
}

bool isDefaultDeviceName(const QString &name, const QString &guid) {
    return name.trimmed().isEmpty() ||
           name.trimmed().compare(u"iPod "_s + guid, Qt::CaseInsensitive) == 0;
}

QString suggestedDeviceName(const QString &name, const QString &guid) {
    return isDefaultDeviceName(name, guid) ? u"My iPod"_s : name;
}

QString backupText(const QString &id, qint64 created, bool initial, quint64 bytes) {
    return u"%1: %2, %3 (%4)"_s.arg(id, initial ? u"initial backup"_s : u"backup"_s,
                                    lastSyncText(created), formatSize(bytes));
}

QString discoveryState(bool available) {
    return available ? u"ok"_s : u"udisks-unavailable"_s;
}

QString discoveryText(bool available) {
    return available ? QString() : u"Cannot look for iPods because UDisks2 is unavailable"_s;
}

QString databaseStateKey(core::DeviceDatabaseState state) {
    using enum core::DeviceDatabaseState;
    switch (state) {
    case New:
        return u"new"_s;
    case DatabaseMissing:
        return u"database-missing"_s;
    case DatabaseUnreadable:
        return u"database-unreadable"_s;
    case Ok:
        return u"ok"_s;
    }
    Q_UNREACHABLE();
}

QString databaseStateText(core::DeviceDatabaseState state) {
    using enum core::DeviceDatabaseState;
    switch (state) {
    case New:
        return u"New iPod: finish setup to prepare it"_s;
    case DatabaseMissing:
        return deviceReason(core::DeviceFailure::DatabaseMissing);
    case DatabaseUnreadable:
        return deviceReason(core::DeviceFailure::DatabaseUnreadable);
    case Ok:
        return u"Ready"_s;
    }
    Q_UNREACHABLE();
}

Result databaseStateResult(core::DeviceDatabaseState state) {
    using enum core::DeviceDatabaseState;
    switch (state) {
    case New:
    case Ok:
        return {};
    case DatabaseMissing:
        return {u"DeviceDatabaseMissing"_s, databaseStateText(state)};
    case DatabaseUnreadable:
        return {u"DeviceDatabaseUnreadable"_s, databaseStateText(state)};
    }
    Q_UNREACHABLE();
}

Result initializeIpodResult(const core::InitializeIpodResult &result) {
    using enum core::InitializeIpodFailure;
    switch (result.failure) {
    case None:
        return {};
    case NotNew:
        if (const auto failure = databaseStateResult(result.state); !failure.ok())
            return failure;
        return {u"DeviceChanged"_s,
                u"This iPod is no longer empty. Setup did not replace its database."_s};
    case Identity:
        return {u"DeviceIdentityMissing"_s,
                u"iPut cannot verify this iPod's identity. Setup did not initialize it."_s};
    case Layout:
        return {
            u"DeviceSetupFailed"_s,
            u"The iPod changed or its folders cannot be prepared. Reconnect it and try setup again."_s};
    case Write:
    case Verify:
        return {
            u"DeviceSetupFailed"_s,
            u"iPut could not prepare the iPod's database. Reconnect it and check the iPod before trying again."_s};
    }
    Q_UNREACHABLE();
}

QString formatSize(qulonglong bytes) {
    static const QString units[] = {u"B"_s, u"KB"_s, u"MB"_s, u"GB"_s, u"TB"_s, u"PB"_s, u"EB"_s};
    double value = bytes;
    int unit = 0;
    while (value >= 999.95 && unit < 6) {
        value /= 1000;
        ++unit;
    }
    auto number = QString::number(value, 'f', unit ? 1 : 0);
    if (number.endsWith(u".0"_s))
        number.chop(2);
    return number + u' ' + units[unit];
}

QString formatDuration(qulonglong milliseconds) {
    const auto seconds = milliseconds / 1000;
    const auto tail = QString::number(seconds % 60).rightJustified(2, u'0');
    if (seconds < 3600)
        return QString::number(seconds / 60) + u':' + tail;
    return QString::number(seconds / 3600) + u':' +
           QString::number(seconds / 60 % 60).rightJustified(2, u'0') + u':' + tail;
}

QVariantMap presentFirstImport(const FirstImportEstimate &estimate, const QString &name,
                               bool backupOnConnect) {
    if (!estimate.tracks)
        return {};
    const auto backupSeconds = backupOnConnect ? estimate.backupSeconds : 0u;
    auto importTime = formatFirstSyncTime(estimate.importSeconds);
    importTime[0] = importTime[0].toUpper();
    auto backupTime = formatFirstSyncTime(backupSeconds);
    backupTime[0] = backupTime[0].toUpper();
    const auto count = estimate.tracks == 1
                           ? u"1 song or video"_s
                           : u"%1 songs and videos"_s.arg(
                                 QLocale(QLocale::English).toString(qulonglong(estimate.tracks)));
    const auto summary = u"%1 (%2). %3."_s.arg(count, formatSize(estimate.bytes), importTime);
    const auto backup = backupSeconds ? u"Then a backup. %1 more."_s.arg(backupTime) : QString();
    return {{u"tracks"_s, estimate.tracks},
            {u"bytes"_s, estimate.bytes},
            {u"importSeconds"_s, estimate.importSeconds},
            {u"backupSeconds"_s, backupSeconds},
            {u"title"_s, u"Copy the music from %1 to this computer?"_s.arg(name)},
            {u"summary"_s, summary},
            {u"backup"_s, backup},
            {u"detail"_s, u"You can keep using iPut meanwhile, and eject at any time."_s},
            {u"startLabel"_s, u"Start now"_s},
            {u"laterLabel"_s, u"Later"_s},
            {u"ejectLabel"_s, u"Eject iPod"_s}};
}

QString formatFirstSyncTime(quint64 seconds) {
    const auto minutes = seconds / 60 + (seconds % 60 >= 30 ? 1 : 0);
    if (!minutes)
        return u"less than 1 min"_s;
    if (minutes < 60)
        return u"about %1 min"_s.arg(minutes);
    if (minutes % 60 == 0)
        return u"about %1 h"_s.arg(minutes / 60);
    return u"about %1 h %2 min"_s.arg(minutes / 60).arg(minutes % 60);
}

QVariantMap presentFirstSync(const FirstSyncEstimate &estimate) {
    const auto count = estimate.removesOrReplaces;
    const auto warning =
        count == 0 ? QString{}
        : count == 1
            ? u"Sync now replaces or removes 1 track on the iPod; it won't be in the backup."_s
            : u"Sync now replaces or removes %1 tracks on the iPod; they won't be in the backup."_s
                  .arg(count);
    const auto backup = formatFirstSyncTime(estimate.backupSeconds);
    const auto sync = formatFirstSyncTime(estimate.syncSeconds);
    return {
        {u"backupBytes"_s, estimate.backupBytes},
        {u"backupSeconds"_s, estimate.backupSeconds},
        {u"syncBytes"_s, estimate.syncBytes},
        {u"syncSeconds"_s, estimate.syncSeconds},
        {u"removesOrReplaces"_s, count},
        {u"backupText"_s, u"Back up first (%1), then sync (%2)."_s.arg(backup, sync)},
        {u"syncText"_s, u"Sync now (%1), then back up in the background (%2)."_s.arg(sync, backup)},
        {u"warningText"_s, warning}};
}

QString firstSyncTitle(const QString &name) {
    return u"First sync on %1"_s.arg(name);
}

QString deviceLcdState(const QString &state, bool backingUp) {
    return backingUp ? u"backup"_s : state;
}

QString storageHeadline(qulonglong free, qulonglong capacity) {
    return capacity ? u"%1 free of %2"_s.arg(formatSize(free), formatSize(capacity)) : QString();
}

QString batteryText(const core::BatteryReading &reading) {
    return reading.percent < 0 ? QString() : QString::number(reading.percent) + u'%';
}

QString batteryDetail(const core::BatteryReading &reading) {
    const auto text = batteryText(reading);
    if (text.isEmpty())
        return reading.state == core::BatteryState::Charging ? u"Charging"_s : QString();
    if (reading.state == core::BatteryState::Charging)
        return u"Charging (%1)"_s.arg(text);
    if (reading.state == core::BatteryState::Charged)
        return u"Charged (%1)"_s.arg(text);
    return u"Battery %1"_s.arg(text);
}

QString batteryIconName(const core::BatteryReading &reading) {
    if (reading.state == core::BatteryState::Charging)
        return u"battery-charging"_s;
    if (reading.percent < 0)
        return {};
    if (reading.percent >= 80)
        return u"battery-4"_s;
    if (reading.percent >= 55)
        return u"battery-3"_s;
    if (reading.percent >= 30)
        return u"battery-2"_s;
    if (reading.percent >= 10)
        return u"battery-1"_s;
    return u"battery"_s;
}

QVariantMap batteryProperties(const core::BatteryReading &reading) {
    auto state = u"unknown"_s;
    switch (reading.state) {
    case core::BatteryState::Unknown:
        break;
    case core::BatteryState::Charging:
        state = u"charging"_s;
        break;
    case core::BatteryState::Charged:
        state = u"charged"_s;
        break;
    case core::BatteryState::Discharging:
        state = u"discharging"_s;
        break;
    }
    return {{u"BatteryPercent"_s, reading.percent},
            {u"BatteryState"_s, state},
            {u"BatteryText"_s, batteryText(reading)},
            {u"BatteryDetail"_s, batteryDetail(reading)},
            {u"BatteryIcon"_s, batteryIconName(reading)}};
}

QString needsInfoLabel(const QList<core::InfoIssue> &issues) {
    using core::InfoIssue;
    if (issues.isEmpty())
        return {};
    if (issues.size() == 1) {
        switch (issues.first()) {
        case InfoIssue::Title:
            return u"Missing title"_s;
        case InfoIssue::Artist:
            return u"Missing artist"_s;
        case InfoIssue::SuspiciousArtist:
            return u"Check artist"_s;
        case InfoIssue::Cover:
            return u"Missing cover"_s;
        }
    }
    return u"Needs info"_s;
}

QString stagingTitle(const QString &title, const QString &path) {
    return title.trimmed().isEmpty() || core::isYouTubeVideoId(title)
               ? QFileInfo(path).completeBaseName()
               : title;
}

QString folderDisplayPath(const QString &path) {
    const auto home = QDir::homePath();
    if (path == home)
        return u"~"_s;
    const auto prefix = home.endsWith(u'/') ? home : home + u'/';
    return path.startsWith(prefix) ? u"~/"_s + path.mid(prefix.size()) : path;
}

QVariantMap appearanceLabels() {
    return {{u"body"_s, u"Device color"_s},
            {u"wheel"_s, u"Click wheel color"_s},
            {u"accent"_s, u"Use color from"_s},
            {u"credit"_s, u"Hardware colors referenced from eoe.works"_s}};
}

QString formatBackgroundProgress(const Progress &progress, bool shortForm) {
    using enum BackgroundPhase;
    const auto items = [&progress](const QString &label, bool appendCurrent = true) {
        auto text = label;
        if (progress.total)
            text += u" (%1 of %2)"_s.arg(progress.done).arg(progress.total);
        else if (progress.done)
            text += u" (%1)"_s.arg(progress.done);
        if (progress.totalBytes)
            text +=
                u" (%1 of %2)"_s.arg(formatSize(progress.bytes), formatSize(progress.totalBytes));
        else if (progress.bytes)
            text += u" (%1)"_s.arg(formatSize(progress.bytes));
        if (appendCurrent && !progress.current.isEmpty())
            text += u": "_s + progress.current;
        return text;
    };
    const auto checking = [&](const QString &label) {
        auto text = label;
        if (!progress.current.isEmpty())
            text += u": "_s + progress.current;
        return items(text, false) + (shortForm ? QString() : u"..."_s);
    };
    switch (progress.phase) {
    case Mount:
        return shortForm ? u"Mounting iPod"_s : u"Mounting iPod..."_s;
    case CopyBackup:
        return items(u"Backing up iPod"_s);
    case VerifyBackup:
        return items(u"Verifying backup"_s) + (shortForm ? QString() : u"..."_s);
    case ScanStaging:
        return checking(u"Checking staging files"_s);
    case CheckDevice:
        return checking(u"Checking iPod tracks"_s);
    case PreparePlan:
        return items(u"Preparing sync plan"_s) + (shortForm ? QString() : u"..."_s);
    case ImportDevice:
        return items(u"Importing device tracks"_s);
    case ScanLibrary:
        return items(u"Scanning %1"_s.arg(progress.folderName)) +
               (shortForm ? QString() : u"..."_s);
    case UpdateLibrary:
        return items(u"Updating library"_s);
    case WaitingMedia:
        return shortForm ? u"Waiting for media work"_s : u"Waiting for media work..."_s;
    case Eject:
        return items(u"Ejecting iPod"_s) + (shortForm ? QString() : u"..."_s);
    case PowerOffDevice:
        return items(u"Powering off iPod"_s);
    case ReadDevice:
        return items(u"Reading iPod database"_s);
    case StageMedia:
        return items(u"Staging media"_s);
    case ConvertMedia:
        return items(u"Converting media"_s);
    case UpdateStaging:
        return items(u"Updating staging"_s);
    case PrepareSync:
        return items(u"Preparing media for sync"_s);
    case CopyDevice:
        return items(u"Copying media to iPod"_s);
    case EditDevice:
        return items(u"Updating iPod tracks and playlists"_s);
    case PublishDevice:
        return items(u"Publishing iPod database"_s);
    case VerifyDevice:
        return items(u"Checking synced iPod"_s);
    case CleanDevice:
        return items(u"Cleaning up iPod files"_s);
    case RecordSync:
        return items(u"Recording sync results"_s);
    case ListBackupFiles:
        return items(u"Listing backup files"_s);
    case InspectBackupSource:
        return items(u"Checking files for backup"_s);
    case FindBackupBase:
        return items(u"Checking previous backups"_s);
    case CompareBackupBase:
        return items(u"Checking for unchanged backup files"_s);
    case EstimateFirstSync:
        return items(u"Estimating the first sync"_s);
    case FixMetadata:
        return items(u"Fixing metadata"_s);
    case SaveChanges:
        return items(u"Saving changes"_s);
    case SaveToLibrary:
        return items(u"Saving to library"_s);
    case PublishBackup:
        return items(u"Saving backup"_s);
    case CheckRestore:
        return items(u"Checking iPod for restore"_s);
    case CopyRestore:
        return items(u"Restoring iPod files"_s);
    case CleanRestore:
        return items(u"Removing files outside the backup"_s);
    case FinishRestore:
        return items(u"Finishing restore"_s);
    case ListLibraryFiles:
        return items(u"Listing library files"_s);
    case IndexLibrary:
        return items(u"Saving library index"_s);
    case None:
        return {};
    }
    return {};
}

QString backgroundPhaseKey(BackgroundPhase phase) {
    return phase == BackgroundPhase::None
               ? QString{}
               : QString::fromLatin1(QMetaEnum::fromType<BackgroundPhase>().valueToKey(int(phase)));
}

QString formatJobProgress(const Progress &progress) {
    const auto text = formatBackgroundProgress(progress);
    return progress.phase == BackgroundPhase::CopyBackup ? text + u" -- do not unplug"_s : text;
}

QString unplugWarning(const QString &runningJobKind, bool onMountedIpod) {
    if (!onMountedIpod)
        return {};
    if (runningJobKind == u"backup"_s || runningJobKind == u"prepare"_s ||
        runningJobKind == u"sync"_s || runningJobKind == u"restore"_s ||
        runningJobKind == u"rename-ipod"_s)
        return u"Do not unplug"_s;
    return {};
}

QString deviceStatus(const QString &state, uint done, uint total, bool shortForm,
                     const QString &background) {
    if (!background.isEmpty())
        return background;
    if (state == u"new"_s)
        return databaseStateText(core::DeviceDatabaseState::New);
    if (state == u"disconnected"_s)
        return shortForm ? u"Not connected"_s : u"Not connected - changes will sync next time"_s;
    if (state == u"syncing"_s) {
        const auto sync =
            total ? u"Syncing %1 of %2"_s.arg(qMin(done, total)).arg(total) : u"Syncing"_s;
        return shortForm ? sync : sync + u"..."_s;
    }
    if (state == u"safe-to-unplug"_s)
        return u"Safe to unplug"_s;
    if (state == u"ejecting"_s)
        return u"Ejecting..."_s;
    if (state == u"first-connect"_s)
        return u"Backing up..."_s;
    if (state == u"problem"_s)
        return u"This iPod needs attention"_s;
    if (state == u"ready"_s)
        return databaseStateText(core::DeviceDatabaseState::Ok);
    if (state == u"connected"_s)
        return u"Connected"_s;
    return {};
}

QString planSummary(uint adds, uint updates, uint removes, uint converting, uint added,
                    uint copying, bool disconnected, double conversionProgress) {
    if (disconnected && !converting && !removes && (adds || updates))
        return u"Changes wait for the next sync"_s;
    QStringList parts;
    const auto append = [&parts](uint count, const QString &text) {
        if (count)
            parts.append(text.arg(count));
    };
    append(added, u"%1 added"_s);
    append(copying, u"%1 copying"_s);
    append(adds, u"%1 will be added"_s);
    append(updates, u"%1 will be updated"_s);
    append(removes, u"%1 will be removed"_s);
    if (converting) {
        auto text =
            (converting == 1 ? u"%1 is converting"_s : u"%1 are converting"_s).arg(converting);
        if (conversionProgress >= 0.0 && conversionProgress <= 1.0)
            text += u" (%1%)"_s.arg(qRound(conversionProgress * 100));
        parts.append(text);
    }
    return parts.join(u", "_s);
}

QString accentColor(const QString &body, const QString &wheel, const QString &choice) {
    return choice == u"wheel"_s ? wheel : body;
}

QString secondaryAccentColor(const QString &body, const QString &wheel, const QString &choice) {
    return accentColor(wheel, body, choice);
}

bool useLightAccentText(const QString &accent) {
    bool valid = false;
    const auto rgb = accent.mid(1).toUInt(&valid, 16);
    if (accent.size() != 7 || !accent.startsWith(u'#') || !valid)
        return false;
    return IPut::Colors::useLightInk(0xff000000 | rgb);
}

QVariantMap presentRow(const QVariantMap &row, RowSurface surface) {
    auto result = row;
    for (const auto &key : {u"reason"_s, u"detail"_s}) {
        if (result.contains(key))
            result[key] = deviceReasonText(result.value(key).toString());
    }
    const auto kind = row.value(u"kind"_s).toString();
    const auto state = row.value(u"state"_s).toString();
    const auto count = row.value(u"count"_s).toUInt();
    const auto size = row.value(u"sizeBytes"_s).toULongLong();
    const auto duration = row.value(u"durationMs"_s).toULongLong();
    QString marker, icon;
    if (state == u"will-be-added"_s) {
        const auto songs = row.value(u"pendingAdds"_s).toUInt();
        marker = songs == 0   ? u"Will be added"_s
                 : songs == 1 ? u"1 song will be added"_s
                              : u"%1 songs will be added"_s.arg(songs);
        icon = u"plus"_s;
    } else if (state == u"will-be-removed"_s) {
        marker = u"Will be removed"_s;
        icon = u"minus"_s;
    } else if (state == u"will-be-updated"_s) {
        marker = u"Will be updated"_s;
        icon = u"sync"_s;
    } else if (state == u"added"_s || state == u"on-device"_s) {
        marker = state == u"added"_s ? u"Added"_s
                 : surface == RowSurface::Library
                     ? u"On iPod"_s
                     : u"On %1"_s.arg(row.value(u"deviceName"_s).toString());
        icon = u"check"_s;
    } else if (state == u"converting"_s || state == u"copying"_s) {
        marker = state == u"converting"_s ? u"Converting"_s : u"Copying"_s;
        const auto total = row.value(u"itemsTotal"_s).toUInt();
        if (total)
            marker += u" %1 of %2"_s.arg(row.value(u"itemsDone"_s).toUInt()).arg(total);
        icon = state == u"converting"_s ? u"convert"_s : u"sync"_s;
    } else if (state == u"needs-conversion"_s) {
        marker = u"Needs conversion"_s;
        icon = u"convert"_s;
    } else if (state == u"not-in-library"_s) {
        marker = u"Not in library"_s;
        icon = u"folder-off"_s;
    } else if (state == u"unverified"_s) {
        marker = u"Updating library"_s;
        icon = u"sync"_s;
    } else if (state == u"unreadable"_s) {
        marker = u"Unreadable"_s;
        icon = u"folder-off"_s;
    } else if (state == u"missing"_s || state == u"offline"_s) {
        marker = state == u"missing"_s ? u"Missing"_s : u"Offline"_s;
        icon = u"folder-off"_s;
    }
    result.insert(u"state"_s, state);
    result.insert(u"marker"_s, marker);
    result.insert(u"markerIcon"_s, icon);
    result.insert(u"durationText"_s, duration ? formatDuration(duration) : QString());
    result.insert(u"countText"_s,
                  count ? u"%1 %2"_s.arg(count).arg(count == 1 ? u"song"_s : u"songs"_s)
                        : QString());
    result.insert(u"sizeText"_s, size ? formatSize(size) : QString());
    result.insert(u"showSize"_s, size > 0 && (surface == RowSurface::Library || marker.isEmpty()));
    result.insert(u"subtitle"_s,
                  kind == u"playlist"_s
                      ? u"Playlist"_s
                      : row.value(u"artist"_s, row.value(u"albumArtist"_s)).toString());
    result.insert(u"progress"_s, row.value(u"progress"_s, -1.0));
    result.insert(u"video"_s, kind == u"music-video"_s);
    const auto previewPath = row.value(u"previewPath"_s).toString();
    const bool canPreview = (kind == u"song"_s || kind == u"music-video"_s) &&
                            state != u"offline"_s && state != u"missing"_s &&
                            state != u"unverified"_s && state != u"unreadable"_s &&
                            state != u"will-be-removed"_s && !previewPath.isEmpty();
    result.insert(u"canPreview"_s, canPreview);
    result.insert(u"previewPath"_s, canPreview ? previewPath : QString());
    result.insert(u"videoResolution"_s, kind == u"music-video"_s
                                            ? row.value(u"videoResolution"_s).toString()
                                            : QString());
    const bool partialPlaylist = result.take(u"partialPlaylist"_s).toBool();
    const bool add = state == u"none"_s && !partialPlaylist;
    result.insert(u"add"_s, add);
    if (add && !result.contains(u"stageIds"_s) && !row.contains(u"memberIds"_s))
        result.insert(u"stageIds"_s, QStringList{row.value(u"id"_s).toString()});
    const bool canSave = result.take(u"canSave"_s).toBool();
    result.insert(u"save"_s, state == u"not-in-library"_s ||
                                 (surface == RowSurface::Staging && canSave &&
                                  state != u"will-be-removed"_s && state != u"converting"_s));
    result.insert(u"remove"_s, state == u"none"_s || state == u"not-in-library"_s ||
                                   state == u"will-be-added"_s || state == u"will-be-updated"_s ||
                                   state == u"needs-conversion"_s || state == u"added"_s ||
                                   state == u"copying"_s);
    if (row.contains(u"memberIds"_s) && row.value(u"memberIds"_s).toStringList().isEmpty())
        result.insert(u"remove"_s, false);
    const auto artwork = row.value(u"artwork"_s).toString();
    result.insert(u"image"_s,
                  artwork.isEmpty() ? QString() : QUrl::fromLocalFile(artwork).toString());
    if (surface == RowSurface::Library) {
        const bool editable = row.value(u"canEdit"_s).toBool();
        result.insert(u"editLabel"_s, editable ? u"Edit..."_s : QString{});
        result.insert(u"cleanUpLabel"_s,
                      row.value(u"canFix"_s).toBool() ? u"Fix Metadata"_s : QString{});
        if (editable) {
            result.insert(u"editDialogTitle"_s,
                          kind == u"song"_s ? u"Edit song"_s : u"Edit music video"_s);
            result.insert(u"showTrackNumber"_s, true);
            result.insert(u"unsetTrackLabel"_s, u"Not set"_s);
            result.insert(u"emptyCoverLabel"_s, u"No cover yet"_s);
            result.insert(u"chooseCoverLabel"_s, u"Choose cover..."_s);
        }
    }
    if (surface == RowSurface::Staging) {
        const bool canClean = row.value(u"canCleanUp"_s).toBool();
        const bool canEdit = row.value(u"canEdit"_s).toBool();
        result.insert(u"needsInfo"_s, row.value(u"needsInfo"_s).toBool());
        result.insert(u"needsInfoReason"_s, row.value(u"needsInfoReason"_s).toString());
        result.insert(u"needsInfoLabel"_s, row.value(u"needsInfoLabel"_s).toString());
        result.remove(u"needsInfoMemberIds"_s);
        result.insert(u"canCleanUp"_s, canClean);
        result.insert(u"canEdit"_s, canEdit);
        result.insert(u"cleanUpLabel"_s, canClean ? u"Fix Metadata"_s : QString());
        result.insert(u"editLabel"_s, canEdit ? u"Edit..."_s : QString());
        if (canEdit) {
            const bool song = kind == u"song"_s;
            result.insert(u"editDialogTitle"_s, song ? u"Edit song"_s : u"Edit music video"_s);
            result.insert(u"showTrackNumber"_s, song);
            result.insert(u"unsetTrackLabel"_s, song ? u"Not set"_s : QString());
            result.insert(u"emptyCoverLabel"_s, u"No cover yet"_s);
            result.insert(u"chooseCoverLabel"_s, u"Choose cover..."_s);
        }
        const auto undoToken = result.take(u"undoToken"_s).toString();
        const bool canUndo = state == u"will-be-removed"_s && !undoToken.isEmpty();
        result.insert(u"canUndo"_s, canUndo);
        if (canUndo) {
            result.insert(u"undoToken"_s, undoToken);
            result.insert(u"undoLabel"_s, u"Undo"_s);
        }
    }
    return result;
}

QString categoryCleanUpLabel(const QString &view, uint count) {
    if (!count)
        return {};
    if (view == u"songs"_s)
        return u"Fix Songs Metadata (%1)"_s.arg(count);
    if (view == u"music-videos"_s)
        return u"Fix Music Videos Metadata (%1)"_s.arg(count);
    if (view == u"albums"_s)
        return u"Fix Albums Metadata (%1)"_s.arg(count);
    if (view == u"artists"_s)
        return u"Fix Artists Metadata (%1)"_s.arg(count);
    return {};
}

QString fixAllLabel(uint count) {
    return count ? u"Fix All Metadata (%1)"_s.arg(count) : u"Fix All Metadata"_s;
}

uint needsInfoCount(const QList<QVariantMap> &rows) {
    QSet<QString> ids;
    for (const auto &row : rows) {
        const auto members = row.value(u"needsInfoMemberIds"_s).toStringList();
        ids.unite(QSet<QString>(members.cbegin(), members.cend()));
        if (row.value(u"needsInfo"_s).toBool())
            ids.insert(row.value(u"id"_s).toString());
    }
    return uint(ids.size());
}

QList<QVariantMap> presentStagingRows(const QList<QVariantMap> &rows, const QString &view) {
    auto result = presentRows(rows, RowSurface::Staging);
    const auto flagged = needsInfoCount(rows);
    const auto label = categoryCleanUpLabel(view, flagged);
    for (auto &row : result) {
        row.insert(u"categoryCleanUpLabel"_s, label);
        row.insert(u"needsInfoCount"_s, flagged);
    }
    return result;
}

QList<QVariantMap> presentRows(const QList<QVariantMap> &rows, RowSurface surface,
                               const QJsonArray &folders) {
    QList<QVariantMap> result;
    for (const auto &raw : rows) {
        auto row = presentRow(raw, surface);
        row.remove(u"unindexed"_s);
        row.remove(u"covered"_s);
        if (surface == RowSurface::Library && raw.contains(u"path"_s))
            row.insert(u"displayPath"_s, folderDisplayPath(raw.value(u"path"_s).toString()));
        if (raw.value(u"kind"_s) == u"directory"_s) {
            // The count column holds the total; the subtitle breaks it down by type.
            const auto n = raw.value(u"count"_s).toUInt();
            row.insert(u"countText"_s, u"%1 %2"_s.arg(QLocale(QLocale::English).toString(n),
                                                      n == 1 ? u"item"_s : u"items"_s));
            row.insert(u"subtitle"_s,
                       !raw.value(u"available"_s, true).toBool()
                           ? raw.value(u"reason"_s, u"Offline"_s).toString()
                       : !raw.value(u"covered"_s, true).toBool() && n == 0
                           ? u"Scanning folder"_s
                           : directoryCountText(raw.value(u"musicCount"_s).toUInt(),
                                                raw.value(u"videoCount"_s).toUInt(),
                                                raw.value(u"playlistCount"_s).toUInt()));
        }
        if (raw.value(u"kind"_s) == u"folder"_s) {
            const auto id = raw.value(u"id"_s).toString();
            row.insert(u"path"_s, id);
            row.insert(u"displayPath"_s, folderDisplayPath(id));
            row.insert(u"openLabel"_s, u"Open folder"_s);
            if (raw.value(u"title"_s) == id && !QFileInfo(id).fileName().isEmpty())
                row.insert(u"title"_s, QFileInfo(id).fileName());
            const auto available = raw.value(u"available"_s, true).toBool();
            row.insert(u"available"_s, available);
            auto kind = core::parseFolderKind(raw.value(u"folderKind"_s).toString())
                            .value_or(core::FolderKind::All);
            for (const auto &setting : folders) {
                const auto folder = setting.toObject();
                if (folder.value(u"path"_s).toString() == id)
                    kind = configuredFolderKind(folder).value_or(kind);
            }
            row.insert(u"folderKind"_s, core::folderKindKey(kind));
            row.insert(u"kindLabel"_s, core::folderKindLabel(kind));
            row.insert(u"videoKind"_s,
                       kind == core::FolderKind::Movies ? u"movies"_s : u"music-videos"_s);
            const auto n = raw.value(u"count"_s).toUInt();
            const auto count = u"%1 %2"_s.arg(QLocale(QLocale::English).toString(n),
                                              n == 1 ? u"item"_s : u"items"_s);
            row.insert(u"detail"_s, available && raw.value(u"state"_s) != u"incomplete"_s
                                        ? count
                                        : raw.value(u"reason"_s, u"Offline"_s).toString());
        }
        result.append(row);
    }
    return result;
}

QString itemSummary(const QString &view, const QList<QVariantMap> &rows) {
    if (rows.isEmpty())
        return {};
    const auto count = rows.size();
    if (view == u"files"_s) {
        const auto folders = std::count_if(rows.cbegin(), rows.cend(), [](const auto &row) {
            return row.value(u"kind"_s) == u"directory"_s;
        });
        const auto files = count - folders;
        QStringList parts;
        if (folders)
            parts.append(folders == 1 ? u"1 folder"_s : u"%1 folders"_s.arg(folders));
        if (files)
            parts.append(files == 1 ? u"1 file"_s : u"%1 files"_s.arg(files));
        return parts.join(u", "_s);
    }
    if (view == u"members"_s)
        return count == 1 ? u"1 item"_s : u"%1 items"_s.arg(count);
    if (view == u"music-videos"_s) {
        QSet<QString> artists;
        for (const auto &row : rows) {
            const auto artist = row.value(u"artist"_s).toString();
            if (!artist.isEmpty())
                artists.insert(artist);
        }
        const auto n = artists.size();
        const auto title = count == 1 ? u"1 music video"_s : u"%1 music videos"_s.arg(count);
        return n ? title + (n == 1 ? u" by 1 artist"_s : u" by %1 artists"_s.arg(n)) : title;
    }
    const auto noun = count == 1 ? view.chopped(1) : view;
    return u"%1 %2"_s.arg(count).arg(noun);
}

QString directoryCountText(uint songs, uint videos, uint playlists) {
    QStringList parts;
    const auto add = [&parts](uint n, const QString &one, const QString &many) {
        if (n)
            parts.append(n == 1 ? one : many.arg(n));
    };
    add(songs, u"1 song"_s, u"%1 songs"_s);
    add(videos, u"1 music video"_s, u"%1 music videos"_s);
    add(playlists, u"1 playlist"_s, u"%1 playlists"_s);
    return parts.isEmpty() ? u"Empty folder"_s : parts.join(u", "_s);
}

QString librarySummary(qsizetype folders) {
    return folders == 1 ? u"1 folder"_s : u"%1 folders"_s.arg(folders);
}

QString addText(const QString &device) {
    return u"Add to %1"_s.arg(device);
}

QString progressText(const QVariantMap &job) {
    const auto state = job.value(u"State"_s).toString();
    auto text = state;
    const auto fraction = job.value(u"Progress"_s, -1.0).toDouble();
    if (fraction >= 0 && fraction <= 1)
        text += u" %1%"_s.arg(qRound(fraction * 100));
    const auto item = job.value(u"CurrentItem"_s).toString();
    if (!item.isEmpty())
        text += u" - "_s + item;
    const auto count = job.value(u"ItemsTotal"_s).toUInt();
    if (count)
        text += u" (%1/%2 items)"_s.arg(job.value(u"ItemsDone"_s).toUInt()).arg(count);
    const auto bytes = job.value(u"BytesTotal"_s).toULongLong();
    if (bytes)
        text += u" (%1/%2)"_s.arg(formatSize(job.value(u"BytesDone"_s).toULongLong()),
                                  formatSize(bytes));
    return text;
}

QString undoText(const QString &title, const QString &device) {
    return u"\"%1\" moved to Trash. It comes off %2 at the next sync."_s.arg(title, device);
}

} // namespace iput::daemon
