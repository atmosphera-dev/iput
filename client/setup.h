// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "settings-drafts.h"
#include <QVariantList>

namespace IPut::Client {

QString setupStepKey(int index);
int setupStepIndex(const QString &key);

class SetupProgress {
public:
    void observe(int step);
    int step() const { return m_step; }
    bool reached(int step) const;

private:
    int m_step = 0, m_furthest = 0;
};

bool setupPlugActionAllowed(const QString &key, bool hasFolders);
QString setupPlugAction(const QString &stored, bool hasFolders);
int setupBlockedPlugChoice(bool hasFolders);
QString setupColorName(AppearancePart part, const QString &color, const QString &defaultColor,
                       const QVariantList &palette);

struct SetupState {
    SettingsContext context;
    SetupProgress progress;
    QString suggestedName, plugAction;
    bool pending = false, chooserBusy = false, hasFolders = false, foldersLoaded = false;
    QString folderError;
    QString setupBlockedReason;
};

class SetupDraft {
public:
    enum class Action { Tab, Back, Skip, Continue, Next, Finish };
    void update(SetupState state);
    int step() const { return m_state.progress.step(); }
    QString name() const;
    QString nameText() const;
    QJsonObject editName(const QString &text);
    void finishNameEditing() { m_nameEdit.reset(); }
    QString plugAction() const;
    QJsonObject pickPlugAction(const QString &key) const;
    bool tabEnabled(int index) const;
    bool backEnabled() const;
    bool skipEnabled() const;
    bool continueEnabled() const;
    QString blockedReason(Action action, int index = -1) const;
    QJsonObject navigate(Action action, int index = -1);

private:
    SetupState m_state;
    std::optional<QString> m_nameEdit;
    QString m_pendingName;
    bool m_navigating = false;
};

} // namespace IPut::Client
