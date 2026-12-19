// SPDX-License-Identifier: GPL-3.0-or-later
#include "setup.h"
#include "choices.h"

namespace IPut::Client {
using namespace Qt::StringLiterals;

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
    return !m_navigating && m_state.progress.reached(index);
}

bool SetupDraft::backEnabled() const {
    return step() > 0 && !m_navigating && !m_state.chooserBusy;
}

bool SetupDraft::canNavigate() const {
    return !m_navigating && !m_state.chooserBusy && m_state.context.valid();
}

bool SetupDraft::skipEnabled() const {
    return step() == 1 && canNavigate();
}

bool SetupDraft::continueEnabled() const {
    return canNavigate() && (step() != 2 || m_state.foldersLoaded);
}

QJsonObject SetupDraft::navigate(Action action, int index) {
    if (!canNavigate())
        return {};
    int next = index;
    switch (action) {
    case Action::Tab:
        if (!tabEnabled(index) || index == step())
            return {};
        break;
    case Action::Back:
        if (!backEnabled())
            return {};
        next = step() - 1;
        break;
    case Action::Skip:
        if (!skipEnabled())
            return {};
        next = 2;
        break;
    case Action::Continue:
        if (!continueEnabled())
            return {};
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
