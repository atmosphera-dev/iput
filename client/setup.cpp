// SPDX-License-Identifier: GPL-3.0-or-later
#include "setup.h"
#include "choices.h"

namespace IPut::Client {
using namespace Qt::StringLiterals;

namespace {
const QStringList StepKeys{u"meet"_s, u"library"_s, u"plug-in"_s};
}

QString setupStepKey(int index) {
    return StepKeys.value(index);
}

int setupStepIndex(const QString &key) {
    return int(StepKeys.indexOf(key));
}

void SetupProgress::observe(int step) {
    m_step = qBound(0, step, 2);
    m_furthest = qMax(m_furthest, m_step);
}

bool SetupProgress::reached(int step) const {
    return step >= 0 && step <= m_furthest;
}

bool setupPlugActionAllowed(const QString &key, bool hasFolders) {
    return hasFolders || key != u"sync-eject"_s;
}

QString setupPlugAction(const QString &stored, bool hasFolders) {
    return stored.isNull() || !setupPlugActionAllowed(stored, hasFolders) ? u"open"_s : stored;
}

int setupBlockedPlugChoice(bool hasFolders) {
    return hasFolders ? -1 : choiceIndex(ChoiceKind::PlugAction, u"sync-eject"_s);
}

QString setupColorName(AppearancePart part, const QString &color, const QString &defaultColor,
                       const QVariantList &palette) {
    if (color.compare(defaultColor, Qt::CaseInsensitive) == 0)
        return part == AppearancePart::Body ? u"iPut Sky"_s : u"iPut White"_s;
    for (const auto &value : palette) {
        const auto entry = value.toMap();
        if (entry.value(u"hex"_s).toString().compare(color, Qt::CaseInsensitive) == 0)
            return entry.value(u"label"_s, color).toString();
    }
    return color;
}

void SetupDraft::update(SetupState state) {
    const auto &before = m_state.context;
    const auto &after = state.context;
    const bool differentDevice = before.generation != after.generation ||
                                 before.incarnation != after.incarnation ||
                                 before.path != after.path;
    if (differentDevice || (m_state.pending && !state.pending)) {
        m_navigating = false;
        m_pendingName.clear();
    }
    if (differentDevice || m_state.progress.step() != state.progress.step())
        finishNameEditing();
    m_state = std::move(state);
}

QString SetupDraft::name() const {
    return m_pendingName.isEmpty() ? m_state.suggestedName : m_pendingName;
}

QString SetupDraft::nameText() const {
    return m_nameEdit.value_or(name());
}

QJsonObject SetupDraft::editName(const QString &text) {
    if (!m_state.context.valid() || step() != 0)
        return {};
    m_nameEdit = text;
    const auto trimmed = text.trimmed();
    if (trimmed.isEmpty())
        return {};
    m_pendingName = trimmed;
    return deviceNamePatch(trimmed);
}

QString SetupDraft::plugAction() const {
    return setupPlugAction(m_state.plugAction, m_state.hasFolders);
}

QJsonObject SetupDraft::pickPlugAction(const QString &key) const {
    return step() == 2 && m_state.context.valid() && setupPlugActionAllowed(key, m_state.hasFolders)
               ? plugActionPatch(key)
               : QJsonObject();
}

bool SetupDraft::tabEnabled(int index) const {
    return blockedReason(Action::Tab, index).isEmpty();
}

bool SetupDraft::backEnabled() const {
    return blockedReason(Action::Back).isEmpty();
}

bool SetupDraft::skipEnabled() const {
    return blockedReason(Action::Skip).isEmpty();
}

bool SetupDraft::continueEnabled() const {
    return blockedReason(Action::Continue).isEmpty();
}

QString SetupDraft::blockedReason(Action action, int index) const {
    if (!m_state.context.valid())
        return u"The iPod is not available."_s;
    if (m_navigating)
        return u"A setup change is still being saved."_s;
    if (m_state.chooserBusy)
        return u"Finish choosing a folder first."_s;
    if (action == Action::Back && step() == 0)
        return u"This is the first step."_s;
    if (action == Action::Skip && step() != 1)
        return u"Skip is only available on the Library step."_s;
    if (action == Action::Tab && !m_state.progress.reached(index))
        return u"Reach this step with next first."_s;
    if (action == Action::Tab && index == step())
        return u"Already on this step."_s;
    if (action == Action::Next && step() == 2)
        return u"Use finish on the last step."_s;
    if (action == Action::Finish && step() != 2)
        return u"Finish is only available on the Plug-in step."_s;
    if ((action == Action::Continue || action == Action::Finish) && step() == 2 &&
        !m_state.foldersLoaded)
        return m_state.folderError.isEmpty() ? u"Library folders are still loading."_s
                                             : m_state.folderError;
    if ((action == Action::Continue || action == Action::Finish) && step() == 2)
        return m_state.setupBlockedReason;
    return {};
}

QJsonObject SetupDraft::navigate(Action action, int index) {
    if (!blockedReason(action, index).isEmpty())
        return {};
    int next = index;
    switch (action) {
    case Action::Tab:
        break;
    case Action::Back:
        next = step() - 1;
        break;
    case Action::Skip:
        next = 2;
        break;
    case Action::Next:
    case Action::Finish:
    case Action::Continue:
        if (step() == 2) {
            m_navigating = true;
            return {
                {u"name"_s, name()}, {u"plugAction"_s, plugAction()}, {u"setupCompleted"_s, true}};
        }
        next = step() + 1;
        break;
    }
    m_navigating = true;
    QJsonObject patch{{u"setupStep"_s, next}};
    if (step() == 0)
        patch.insert(u"name"_s, name());
    return patch;
}

} // namespace IPut::Client
