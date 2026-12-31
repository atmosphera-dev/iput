// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "app-session.h"
#include "browser-model.h"

#include <QColor>
#include <QJsonObject>

struct PaletteColor {
    QString name, label, material, hex;
};
// One part's colors from the shipped hardware palette, in file order.
QList<PaletteColor> paletteColors(const QJsonObject &palette, IPut::Client::AppearancePart part);

struct ColorEntry {
    QString hex, label, material;
    bool selected = false;
    bool operator==(const ColorEntry &) const = default;
};
// #RRGGBB in upper case, or empty for something that is not a color.
QString normalizedColor(const QString &color);
bool sameColor(const QString &first, const QString &second);
// The picker row: the default, the featured colors and the palette button, always
// in that shape. Exactly one entry is selected; a current color that is neither
// the default nor featured selects the palette button, which then carries it.
QList<ColorEntry> colorRow(IPut::Client::AppearancePart part, const QString &current,
                           const ColorEntry &defaultColor, const QList<PaletteColor> &palette);

class ColorRowModel final : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Use ColorSelection.choices")

public:
    using QAbstractListModel::QAbstractListModel;
    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    // Keeps rows whose color is unchanged so their delegates (and focus) survive.
    void setEntries(const QList<ColorEntry> &entries);

private:
    QList<ColorEntry> m_entries;
};

class ChoiceCatalog : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(QVariantList accents READ accents CONSTANT)
    Q_PROPERTY(QVariantList appIcons READ appIcons CONSTANT)
    Q_PROPERTY(QVariantList plugActions READ plugActions CONSTANT)
    Q_PROPERTY(QVariantList backupPolicies READ backupPolicies CONSTANT)
    Q_PROPERTY(QVariantList framing READ framing CONSTANT)
    Q_PROPERTY(QVariantList audioFormats READ audioFormats CONSTANT)
    Q_PROPERTY(QVariantList mediaTabs READ mediaTabs CONSTANT)

public:
    using QObject::QObject;
    // { key, label, icon } rows, including a committed legacy kind.
    Q_INVOKABLE QVariantList folderChoices(const QString &committedKind) const;
    QVariantList accents() const;
    QVariantList appIcons() const;
    QVariantList plugActions() const;
    QVariantList backupPolicies() const;
    QVariantList framing() const;
    QVariantList audioFormats() const;
    QVariantList mediaTabs() const;
    Q_INVOKABLE int folderIndex(const QString &key) const;
};

class SettingsPanel : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(DeviceHandle *device READ device NOTIFY deviceChanged)
    Q_PROPERTY(QString nameText READ nameText NOTIFY changed)
    Q_PROPERTY(bool nameDiffers READ nameDiffers NOTIFY changed)
    Q_PROPERTY(QString renameText READ renameText NOTIFY changed)

public:
    explicit SettingsPanel(QObject *parent = nullptr);
    DeviceHandle *device() const { return m_device; }
    QString nameText() const;
    bool nameDiffers() const;
    QString renameText() const;
    Q_INVOKABLE void selectDevice(DeviceHandle *device);
    Q_INVOKABLE void editName(const QString &text);
    Q_INVOKABLE void commitName();
    Q_INVOKABLE void renameIpod();
    Q_INVOKABLE void discardName();

signals:
    void changed();
    void deviceChanged();

private:
    void syncTarget();
    void syncDraft();
    AppSession &m_session;
    QPointer<DeviceHandle> m_device;
    IPut::Client::RenameDraft m_rename;
    QString m_selection;
    bool m_explicitSelection = false;
    std::optional<QString> m_submittedName;
};

class ColorSelection : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(DeviceHandle *device READ device WRITE setDevice NOTIFY changed)
    Q_PROPERTY(QString part READ part WRITE setPart NOTIFY changed)
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY changed)
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(QColor current READ current WRITE setCurrent NOTIFY changed)
    Q_PROPERTY(QColor defaultColor READ defaultColor WRITE setDefaultColor NOTIFY changed)
    Q_PROPERTY(QString defaultName READ defaultName WRITE setDefaultName NOTIFY changed)
    Q_PROPERTY(QVariantMap defaultEntry READ defaultEntry NOTIFY changed)
    Q_PROPERTY(QVariantMap paletteEntry READ paletteEntry NOTIFY changed)
    Q_PROPERTY(ColorRowModel *choices READ choices CONSTANT)

public:
    explicit ColorSelection(QObject *parent = nullptr);
    DeviceHandle *device() const { return m_device; }
    QString part() const { return m_part; }
    bool enabled() const { return m_enabled; }
    bool active() const { return m_draft.active(); }
    QColor current() const { return m_current; }
    QColor defaultColor() const { return m_defaultColor; }
    QString defaultName() const { return m_defaultName; }
    QVariantMap defaultEntry() const;
    QVariantMap paletteEntry() const;
    ColorRowModel *choices() { return &m_choices; }
    void setDevice(DeviceHandle *device);
    void setPart(const QString &part);
    void setEnabled(bool enabled);
    void setCurrent(const QColor &color);
    void setDefaultColor(const QColor &color);
    void setDefaultName(const QString &name);
    Q_INVOKABLE bool isCurrent(const QString &hex, const QColor &current) const;
    Q_INVOKABLE bool begin();
    Q_INVOKABLE void pick(const QString &hex);
    Q_INVOKABLE void apply(const QString &hex);
    Q_INVOKABLE void discard();

signals:
    void changed();

private:
    IPut::Client::SettingsContext context() const;
    void revalidate();
    void syncRow();
    QPointer<DeviceHandle> m_device;
    QString m_part, m_defaultName;
    QColor m_current, m_defaultColor;
    QList<ColorEntry> m_row;
    ColorRowModel m_choices;
    IPut::Client::ColorDraft m_draft;
    bool m_enabled = false;
};

class SetupWizard : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(DeviceHandle *device READ device WRITE setDevice NOTIFY changed)
    Q_PROPERTY(BrowserModel *folders READ folders WRITE setFolders NOTIFY changed)
    Q_PROPERTY(int step READ step NOTIFY changed)
    Q_PROPERTY(QString name READ name NOTIFY changed)
    Q_PROPERTY(QString nameText READ nameText NOTIFY changed)
    Q_PROPERTY(QString plugAction READ plugAction NOTIFY changed)
    Q_PROPERTY(QString plugActionLabel READ plugActionLabel NOTIFY changed)
    Q_PROPERTY(QString framingLabel READ framingLabel NOTIFY changed)
    Q_PROPERTY(int blockedPlugChoice READ blockedPlugChoice NOTIFY changed)
    Q_PROPERTY(QVariantList reachableTabs READ reachableTabs NOTIFY changed)
    Q_PROPERTY(bool backEnabled READ backEnabled NOTIFY changed)
    Q_PROPERTY(bool skipEnabled READ skipEnabled NOTIFY changed)
    Q_PROPERTY(bool continueEnabled READ continueEnabled NOTIFY changed)
    Q_PROPERTY(QString blockedReason READ blockedReason NOTIFY changed)

public:
    explicit SetupWizard(QObject *parent = nullptr);
    DeviceHandle *device() const { return m_device; }
    BrowserModel *folders() const { return m_folders; }
    void setDevice(DeviceHandle *device);
    void setFolders(BrowserModel *folders);
    int step() const { return m_setup.step(); }
    QString name() const { return m_setup.name(); }
    QString nameText() const { return m_setup.nameText(); }
    QString plugAction() const { return m_setup.plugAction(); }
    QString plugActionLabel() const;
    QString framingLabel() const;
    int blockedPlugChoice() const;
    QVariantList reachableTabs() const;
    bool backEnabled() const { return m_setup.backEnabled(); }
    bool skipEnabled() const { return m_setup.skipEnabled(); }
    bool continueEnabled() const { return m_setup.continueEnabled(); }
    QString blockedReason() const {
        return m_setup.blockedReason(IPut::Client::SetupDraft::Action::Continue);
    }
    Q_INVOKABLE QString colorName(const QString &part, const QColor &color,
                                  const QColor &defaultColor, const QVariantList &palette) const;
    Q_INVOKABLE void editName(const QString &text);
    Q_INVOKABLE void finishNameEditing();
    Q_INVOKABLE void pickPlugAction(const QString &key);
    Q_INVOKABLE void selectTab(int index);
    Q_INVOKABLE void back();
    Q_INVOKABLE void skip();
    Q_INVOKABLE void advance();

signals:
    void changed();

private:
    void sync();
    void apply(const QJsonObject &patch);
    AppSession &m_session;
    QPointer<DeviceHandle> m_device;
    QPointer<BrowserModel> m_folders;
    IPut::Client::SetupDraft m_setup;
};
