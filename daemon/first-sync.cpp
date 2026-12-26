// SPDX-License-Identifier: GPL-3.0-or-later
#include "first-sync.h"
#include "device-object.h"
#include "presentation.h"

#include <QFileInfo>
#include <QDebug>
#include <QElapsedTimer>
#include <QJsonDocument>

#include <algorithm>
#include <cmath>
#include <limits>

namespace iput::daemon {
using namespace Qt::StringLiterals;
namespace {

double rateOrDefault(double measured, double fallback) {
    return measured > 0 && std::isfinite(measured) ? measured : fallback;
}

uint wholeSeconds(double seconds) {
    constexpr auto max = std::numeric_limits<uint>::max();
    return seconds >= double(max) ? max : uint(std::ceil(seconds));
}

} // namespace

FirstSyncEstimate estimateFirstSync(quint64 usedBytes, quint64 copiedBytes,
                                    const core::SyncPlan &plan,
                                    const core::StagingSnapshot &staging,
                                    const FirstSyncRates &rates,
                                    const ReportFirstSyncEstimate &report) {
    FirstSyncEstimate estimate;
    estimate.backupBytes = usedBytes;
    estimate.backupSeconds = backupSeconds(firstBackupWork(usedBytes, copiedBytes), rates);
    estimate.rates = rates;
    estimate.removesOrReplaces = uint(plan.removes.size() + plan.updates.size());
    double conversionSeconds = 0;
    uint done = 0;
    const auto total = uint(plan.adds.size() + plan.updates.size() + plan.problems.size());
    if (report)
        report(done, total, {});
    const auto visit = [&](const QString &path) {
        if (report)
            report(done, total, path);
        ++done;
    };
    const auto add = [&](const QString &path) {
        visit(path);
        const auto it = staging.constFind(path);
        if (it == staging.cend())
            return;
        estimate.syncBytes +=
            std::min(std::numeric_limits<quint64>::max() - estimate.syncBytes, it->sizeBytes);
        if (!it->conversionReason.isEmpty() && it->durationMs > 0)
            conversionSeconds += double(it->durationMs) / 1000;
    };
    for (const auto &path : plan.adds)
        add(path);
    for (auto it = plan.updates.cbegin(); it != plan.updates.cend(); ++it)
        add(it.key());
    for (const auto &problem : plan.problems) {
        visit(problem.path);
        // The planner leaves pending conversions out of the write sets until ready.
        if (problem.kind == core::SyncProblemKind::NeedsConversion &&
            !plan.adds.contains(problem.path) && !plan.updates.contains(problem.path)) {
            const auto it = staging.constFind(problem.path);
            if (it != staging.cend() && it->durationMs > 0)
                conversionSeconds += double(it->durationMs) / 1000;
        }
    }
    estimate.syncSeconds = wholeSeconds(
        double(estimate.syncBytes) / rateOrDefault(rates.writeBytesPerSecond, 10'000'000) +
        conversionSeconds * rateOrDefault(rates.encodeSecondsPerMediaSecond, 1));
    return estimate;
}

std::optional<BackupPolicy> parseBackupPolicy(const QString &policy) {
    if (policy == u"off")
        return BackupPolicy::Off;
    if (policy == u"connect")
        return BackupPolicy::Connect;
    if (policy == u"sync")
        return BackupPolicy::Sync;
    return std::nullopt;
}

FirstImportAction firstImportAction(bool setupCompleted, bool started, bool imported,
                                    quint64 tracks) {
    if (!setupCompleted)
        return FirstImportAction::Setup;
    return tracks && !started && !imported ? FirstImportAction::Ask : FirstImportAction::Continue;
}

bool firstImportStarted(const QJsonObject &state, bool setupCompleted, bool hasStaging) {
    return state.value(u"FirstImportStarted"_s).toBool() ||
           (!state.contains(u"FirstImportStarted"_s) && setupCompleted && hasStaging);
}

Result confirmFirstImport(Settings &state) {
    auto consent = state.value;
    consent.insert(u"FirstImportStarted"_s, true);
    return state.saveDurable(consent);
}

core::BackupWork firstBackupWork(quint64 usedBytes, quint64 copiedBytes) {
    return core::backupWork(usedBytes, copiedBytes) + core::backupCheckWork(usedBytes);
}

uint backupSeconds(const core::BackupWork &work, const FirstSyncRates &rates) {
    return wholeSeconds(double(work.deviceBytes) /
                            rateOrDefault(rates.readBytesPerSecond, defaultReadBytesPerSecond) +
                        double(work.diskBytes) /
                            rateOrDefault(rates.diskBytesPerSecond, defaultDiskBytesPerSecond));
}

FirstImportEstimate estimateFirstImport(quint64 tracks, quint64 bytes, quint64 usedBytes,
                                        const FirstSyncRates &rates, BackupPolicy policy) {
    if (!tracks)
        return {};
    const double rate = rateOrDefault(rates.readBytesPerSecond, defaultReadBytesPerSecond);
    return {tracks, bytes, wholeSeconds(double(bytes) / rate),
            // Never 0 when a backup follows, however little is left to do.
            policy == BackupPolicy::Connect
                ? std::max(1u, backupSeconds(firstBackupWork(usedBytes, bytes), rates))
                : 0u};
}

BackupPolicy backupPolicy(const QJsonObject &settings) {
    return parseBackupPolicy(settings.value(u"backupPolicy"_s).toString())
        .value_or(BackupPolicy::Connect);
}

FirstSyncDecision parseFirstSyncDecision(const QString &choice) {
    if (choice == u"backup-first")
        return FirstSyncDecision::BackupFirst;
    if (choice == u"sync-now")
        return FirstSyncDecision::SyncNow;
    return FirstSyncDecision::None;
}

QString firstSyncDecisionKey(FirstSyncDecision decision) {
    switch (decision) {
    case FirstSyncDecision::BackupFirst:
        return u"backup-first"_s;
    case FirstSyncDecision::SyncNow:
        return u"sync-now"_s;
    case FirstSyncDecision::None:
        return {};
    }
    Q_UNREACHABLE();
}

FirstSyncRates loadFirstSyncRates(const QJsonObject &state) {
    return {state.value(u"ReadBytesPerSecond"_s).toDouble(),
            state.value(u"WriteBytesPerSecond"_s).toDouble(),
            state.value(u"EncodeSecondsPerMediaSecond"_s).toDouble(),
            state.value(u"DiskBytesPerSecond"_s).toDouble()};
}

double measuredRate(quint64 amount, std::chrono::nanoseconds elapsed) {
    return elapsed.count() > 0 ? double(amount) / std::chrono::duration<double>(elapsed).count()
                               : 0;
}

void DiskRateMeter::observe(const core::BackupProgress &progress, std::chrono::nanoseconds now) {
    // Only the time between two reports that saw the disk at work and the iPod idle.
    const auto deviceLeft = progress.left ? progress.left->deviceBytes : 0;
    if (progress.left && progress.phase == m_phase && deviceLeft == m_deviceLeft &&
        progress.diskBytes > m_diskBytes) {
        m_seen.bytes += progress.diskBytes - m_diskBytes;
        m_seen.elapsed += now - m_time;
    }
    m_phase = progress.phase;
    m_deviceLeft = deviceLeft;
    m_diskBytes = progress.diskBytes;
    m_time = now;
}

double DiskRateMeter::bytesPerSecond() const {
    constexpr quint64 enough = 32 * 1024 * 1024; // Less says more about small files than the disk.
    return m_seen.bytes >= enough ? measuredRate(m_seen.bytes, m_seen.elapsed) : 0;
}

Progress BackupJobMonitor::progress(const core::BackupProgress &backup,
                                    std::chrono::nanoseconds now) {
    m_disk.observe(backup, now);
    if (backup.bytesTotal)
        m_backupBytes = backup.bytesTotal;
    auto job = backupJobProgress(backup);
    if (m_finalCheck && job.backupLeft)
        job.backupLeft = *job.backupLeft + core::backupCheckWork(m_backupBytes);
    job.diskBytesPerSecond = m_disk.bytesPerSecond();
    return job;
}

void DeviceObject::clearFirstSyncChoice() {
    m_firstSyncRequests.clear();
    publish({{u"FirstSyncChoice"_s, QVariantMap{}}});
}

void DeviceObject::observeFirstSync(const WorkResult &out) {
    if (out.firstSyncEstimate) {
        if (m_firstSyncEstimate && !out.properties.value(u"HasInitialBackup"_s).toBool())
            clearFirstSyncChoice();
        m_firstSyncEstimate = out.firstSyncEstimate;
        m_readiness.firstSyncPlan = true;
    }
    if (out.rememberedFirstSync)
        m_rememberedFirstSync = *out.rememberedFirstSync;
    if (out.properties.value(u"HasInitialBackup"_s).toBool()) {
        m_rememberedFirstSync = FirstSyncDecision::None;
        // A backup may finish while the CLI is reading its prompt. Hide the
        // offer, but allow that caller to finish its now-ordinary sync request.
        publish({{u"FirstSyncChoice"_s, QVariantMap{}}});
    }
}

void DeviceObject::SetBackupPolicy(const QString &policy) {
    m_callbacks.activity();
    if (!parseBackupPolicy(policy)) {
        sendError({u"InvalidArgument"_s, u"Backup policy must be off, connect or sync"_s});
        return;
    }
    if (const auto loaded = m_settings.load(); !loaded.ok()) {
        sendError(loaded);
        return;
    }
    const QJsonDocument patch(QJsonObject{{u"backupPolicy"_s, policy}});
    UpdateSettings(m_settings.revision, QString::fromUtf8(patch.toJson(QJsonDocument::Compact)));
}

QDBusObjectPath DeviceObject::requestSync(bool combined) {
    if (!property("FirstImportChoice").toMap().isEmpty()) {
        sendError({u"NeedsFirstImportChoice"_s,
                   property("FirstImportChoice").toMap().value(u"title"_s).toString()});
        return noObject();
    }
    if (!m_backupRunning) {
        if (const auto admitted = available(Operation::Sync); !admitted.ok()) {
            sendError(admitted);
            return noObject();
        }
    } else if (!actions().canSync || !m_queue.isEmpty()) {
        sendError({u"Busy"_s, u"This iPod already has work in progress"_s});
        return noObject();
    }
    if (property("BackupPolicy").toString() == u"off" || property("HasInitialBackup").toBool() ||
        m_readiness.initialBackupSkipped)
        return queueSync(FirstSyncDecision::None, combined);
    if (m_rememberedFirstSync != FirstSyncDecision::None)
        return queueSync(m_rememberedFirstSync, combined);
    if (!m_firstSyncEstimate) {
        sendError({u"NotConnected"_s, u"The iPod has no current sync plan"_s});
        return noObject();
    }
    auto estimate = *m_firstSyncEstimate;
    if (m_backupRunning && m_progress.backupLeft) {
        if (m_progress.diskBytesPerSecond > 0)
            estimate.rates.diskBytesPerSecond = m_progress.diskBytesPerSecond;
        estimate.backupSeconds = backupSeconds(*m_progress.backupLeft, estimate.rates);
    }
    const auto sender = calledFromDBus() ? message().service() : QString();
    m_firstSyncRequests.insert(sender, combined);
    publish({{u"FirstSyncChoice"_s, presentFirstSync(estimate)}});
    flushProperties();
    sendError({u"NeedsFirstSyncChoice"_s, firstSyncTitle(property("Name").toString())});
    return noObject();
}

QDBusObjectPath DeviceObject::ChooseFirstSync(const QString &choice) {
    m_callbacks.activity();
    const auto decision = parseFirstSyncDecision(choice);
    if (decision == FirstSyncDecision::None) {
        sendError({u"InvalidArgument"_s, u"Unknown first sync choice"_s});
        return noObject();
    }
    const auto sender = calledFromDBus() ? message().service() : QString();
    const auto pending = m_firstSyncRequests.constFind(sender);
    if (pending == m_firstSyncRequests.cend() || property("BackupPolicy").toString() == u"off") {
        sendError({u"NotFound"_s, u"No first sync choice is pending"_s});
        return noObject();
    }
    const auto result = queueSync(decision, pending.value());
    if (result != noObject())
        clearFirstSyncChoice();
    return result;
}

QDBusObjectPath DeviceObject::queueSync(FirstSyncDecision decision, bool combined) {
    const auto argument = firstSyncDecisionKey(decision);
    if (!m_backupRunning)
        return job(Operation::Sync, {}, argument, false, {}, combined);
    if (!actions().canSync || !m_queue.isEmpty()) {
        sendError({u"Busy"_s, u"This iPod already has work in progress"_s});
        return noObject();
    }
    auto *object = m_callbacks.addJob(u"sync"_s, path());
    if (!object) {
        sendError({u"Failed"_s, u"Cannot export sync job"_s});
        return noObject();
    }
    m_queue.enqueue({Operation::Sync, {}, argument, object, false, {}, combined});
    if (decision == FirstSyncDecision::SyncNow)
        m_job->requestCancel();
    return object->path();
}

bool DeviceObject::startConnectBackup() {
    if (m_connectBackupStarted || m_busy || m_readiness.initialBackupSkipped ||
        !actions().canBackup || property("BackupPolicy").toString() != u"connect" ||
        !m_callbacks.addJob)
        return false;
    return m_connectBackupStarted = admitJob(Operation::Backup, {}, {}, true).result.ok();
}

void DeviceObject::resetBackupAttachment() {
    m_firstSyncEstimate.reset();
    m_rememberedFirstSync = FirstSyncDecision::None;
    m_connectBackupStarted = false;
    clearFirstSyncChoice();
    for (const auto &queued : std::as_const(m_queue)) {
        if (queued.operation == Operation::Sync || queued.operation == Operation::Eject)
            queued.object->requestCancel();
    }
}

Result DeviceWork::fullBackup(const DeviceRequest &request, const std::atomic_bool &cancel,
                              const Report &report) {
    const auto initial = m_state.value.value(u"InitialBackup"_s).toString();
    BackupJobMonitor monitor;
    QElapsedTimer clock;
    clock.start();
    const auto progress = [&](const core::BackupProgress &p) {
        const auto job = monitor.progress(p, std::chrono::nanoseconds(clock.nsecsElapsed()));
        if (report)
            report(job);
    };
    const auto verified = initialBackupGate(m_paths.backups(m_guid), initial, m_verifiedInitial,
                                            m_backupSizes, false, cancel, progress);
    if (verified.code == u"Cancelled")
        return verified;
    const bool first = !verified.ok();
    monitor.expectFinalCheck(first);
    QString source;
    const auto saved = backup(request, cancel, first, &source, progress);
    rememberRate(u"DiskBytesPerSecond"_s, monitor.diskBytesPerSecond());
    if (!saved.ok())
        return saved;
    monitor.expectFinalCheck(false);
    if (first) {
        const auto id = QFileInfo(source).fileName();
        const auto result = initialBackupGate(m_paths.backups(m_guid), id, m_verifiedInitial,
                                              m_backupSizes, true, cancel, progress);
        if (!result.ok())
            return result;
        auto state = m_state.value;
        state.insert(u"InitialBackup"_s, id);
        state.remove(u"InitialBackupSkipped"_s);
        state.remove(u"FirstSyncDecision"_s);
        return m_state.save(state);
    }
    return {};
}

Result DeviceWork::requireSyncBackup(const DeviceRequest &request, WorkResult &out,
                                     const std::atomic_bool &cancel, const Report &report) {
    const auto policy = backupPolicy(request.settings);
    if (policy == BackupPolicy::Off)
        return {};
    if (m_state.value.value(u"InitialBackupSkipped"_s).toBool()) {
        out.needsPostSyncBackup = true;
        return {};
    }
    const auto initial = m_state.value.value(u"InitialBackup"_s).toString();
    const auto progress = [&report](const core::BackupProgress &p) {
        if (report)
            report(backupJobProgress(p));
    };
    auto verified = initialBackupGate(m_paths.backups(m_guid), initial, m_verifiedInitial,
                                      m_backupSizes, false, cancel, progress);
    out.initialBackupChecked = verified.code != u"Cancelled";
    if (!out.initialBackupChecked)
        return verified;
    const auto decision = parseFirstSyncDecision(request.argument);
    if (!verified.ok() && decision != FirstSyncDecision::None) {
        auto state = m_state.value;
        state.insert(u"FirstSyncDecision"_s, firstSyncDecisionKey(decision));
        if (const auto saved = m_state.save(state); !saved.ok())
            return saved;
        if (decision == FirstSyncDecision::SyncNow) {
            out.needsPostSyncBackup = true;
            return {};
        }
    }
    if (decision == FirstSyncDecision::BackupFirst && !verified.ok())
        return fullBackup(request, cancel, report);
    if (!verified.ok())
        return {u"NeedsFirstSyncChoice"_s,
                firstSyncTitle(request.settings.value(u"name"_s).toString())};
    return policy == BackupPolicy::Sync ? fullBackup(request, cancel, report) : Result{};
}

Result DeviceWork::checkSyncBackup(const DeviceRequest &request, const std::atomic_bool &cancel,
                                   const Report &report) {
    if (backupPolicy(request.settings) == BackupPolicy::Off ||
        m_state.value.value(u"InitialBackupSkipped"_s).toBool())
        return {};
    const auto initial = m_state.value.value(u"InitialBackup"_s).toString();
    const auto verified =
        initialBackupGate(m_paths.backups(m_guid), initial, m_verifiedInitial, m_backupSizes, false,
                          cancel, [&report](const core::BackupProgress &p) {
                              if (report)
                                  report(backupJobProgress(p));
                          });
    if (verified.code != u"Cancelled" && request.argument == u"sync-now")
        return {};
    return verified;
}

void DeviceWork::updateFirstSyncEstimate(const DeviceRequest &request, WorkResult &out,
                                         const Report &report) const {
    const auto capacity = m_state.value.value(u"CapacityBytes"_s).toString().toULongLong();
    const auto free = m_state.value.value(u"FreeBytes"_s).toString().toULongLong();
    // The question about the first backup is over once there is one.
    const auto copied = m_state.value.value(u"InitialBackup"_s).toString().isEmpty()
                            ? storedCopyBytes(request)
                            : quint64(0);
    out.firstSyncEstimate = estimateFirstSync(
        capacity - std::min(capacity, free), copied, m_plan, m_snapshot,
        loadFirstSyncRates(m_state.value), [&report](uint done, uint total, const QString &path) {
            if (report)
                report({.current = path,
                        .done = done,
                        .total = total,
                        .phase = BackgroundPhase::EstimateFirstSync});
        });
}

void DeviceWork::rememberRate(const QString &key, double rate) {
    if (rate <= 0 || !std::isfinite(rate))
        return;
    auto state = m_state.value;
    state.insert(key, rate);
    if (const auto result = m_state.save(state); !result.ok())
        qWarning().noquote() << result.message;
}

} // namespace iput::daemon
