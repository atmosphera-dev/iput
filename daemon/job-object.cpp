// SPDX-License-Identifier: GPL-3.0-or-later
#include "job-object.h"
#include "job_adaptor.h"
#include "presentation.h"

namespace iput::daemon {
using namespace Qt::StringLiterals;

JobObject::JobObject(const QDBusConnection &bus, quint64 id, const QString &kind,
                     const QDBusObjectPath &device, std::function<void()> activity, QObject *parent)
    : BusObject(bus, QString::fromLatin1(dbus::Jobs) + QString::number(id),
                QString::fromLatin1(dbus::JobInterface), parent),
      m_activity(std::move(activity)) {
    new JobAdaptor(this);
    publish({{u"Kind"_s, kind},
             {u"Device"_s, QVariant::fromValue(device)},
             {u"State"_s, jobStateName(m_state)},
             {u"ErrorCode"_s, QString()},
             {u"Message"_s, QString()},
             {u"SkippedCount"_s, 0u},
             {u"UndoToken"_s, QString()}});
    update({});
}

void JobObject::setUndoToken(const QString &token) {
    publish({{u"UndoToken"_s, token}});
}

void JobObject::Cancel() {
    m_activity();
    requestCancel();
}

void JobObject::AcknowledgeResult() {
    if (running() || std::exchange(m_resultAcknowledged, true))
        return;
    m_activity();
    emit resultAcknowledged();
}

bool JobObject::requestCancel() {
    if (!running())
        return false;
    auto open = SyncStop::Open;
    if (!m_syncStop.compare_exchange_strong(open, SyncStop::Cancelled) &&
        open != SyncStop::Unrestricted)
        return false;
    cancel->store(true);
    emit cancelRequested();
    return true;
}

bool JobObject::beginSyncPublication() {
    auto open = SyncStop::Open;
    return m_syncStop.compare_exchange_strong(open, SyncStop::Publishing);
}

void JobObject::start() {
    if (canTransition(m_state, JobState::Running)) {
        m_state = JobState::Running;
        publish({{u"State"_s, jobStateName(m_state)}});
        publishProgressText();
    }
}

void JobObject::update(const Progress &progress) {
    if (!running())
        return;
    const auto phaseChanged = m_phase != progress.phase;
    m_phase = progress.phase;
    m_backgroundText = formatBackgroundProgress(progress);
    const auto fraction = progress.fraction >= 0 || progress.total == 0
                              ? progress.fraction
                              : double(progress.done) / progress.total;
    publish({{u"Phase"_s, backgroundPhaseKey(progress.phase)},
             {u"CurrentItem"_s, progress.current},
             {u"ItemsDone"_s, progress.done},
             {u"ItemsTotal"_s, progress.total},
             {u"BytesDone"_s, progress.bytes},
             {u"BytesTotal"_s, progress.totalBytes},
             {u"Progress"_s, fraction}});
    publishProgressText();
    if (phaseChanged)
        flushProperties();
}

void JobObject::publishProgressText() {
    publish({{u"ProgressText"_s,
              m_state == JobState::Running && !m_backgroundText.isEmpty()
                  ? m_backgroundText
                  : progressText(interfaces().value(QString::fromLatin1(dbus::JobInterface)))}});
}

void JobObject::finish(const Result &result) {
    const auto next = result.ok()                     ? JobState::Done
                      : result.code == u"Cancelled"_s ? JobState::Cancelled
                                                      : JobState::Failed;
    if (!canTransition(m_state, next))
        return;
    m_state = next;
    const auto state = jobStateName(m_state);
    publish({{u"State"_s, state},
             {u"ErrorCode"_s, result.code},
             {u"Message"_s, result.message},
             {u"SkippedCount"_s, result.skippedCount},
             {u"Phase"_s, QString()},
             {u"CurrentItem"_s, QString()}});
    if (result.ok())
        publish({{u"Progress"_s, 1.0}});
    publishProgressText();
    flushProperties();
    emit Finished(state, result.code, result.message);
}

bool JobObject::running() const {
    return m_state == JobState::Queued || m_state == JobState::Running;
}

} // namespace iput::daemon
