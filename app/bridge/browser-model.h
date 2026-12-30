// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "device-handle.h"
#include "draft-bridge.h"
#include "file-manager-reveal.h"
#include "preview-player.h"
#include "playlist-draft.h"
#include "row-actions.h"

#include <QAbstractListModel>
#include <QPointer>
#include <QTimer>
#include <QUuid>

class BrowserRow {
    Q_GADGET
    QML_VALUE_TYPE(browserRow)
#define IPUT_ROW_ROLE(Type, name)                                                                  \
    Q_PROPERTY(Type name READ name CONSTANT)                                                       \
    Type name() const {                                                                            \
        return m_row.name;                                                                         \
    }
    IPUT_ROW_ROLE(QString, id)
    IPUT_ROW_ROLE(QString, kind)
    IPUT_ROW_ROLE(QString, title)
    IPUT_ROW_ROLE(QString, state)
    IPUT_ROW_ROLE(QString, subtitle)
    IPUT_ROW_ROLE(QString, image)
    IPUT_ROW_ROLE(QString, countText)
    IPUT_ROW_ROLE(QString, durationText)
    IPUT_ROW_ROLE(QString, sizeText)
    IPUT_ROW_ROLE(QString, playsText)
    IPUT_ROW_ROLE(QString, playsDetail)
    Q_PROPERTY(QString marker READ marker CONSTANT)
    Q_PROPERTY(QString markerIcon READ markerIcon CONSTANT)
    QString marker() const { return m_marker.text; }
    QString markerIcon() const { return m_marker.icon; }
    Q_PROPERTY(bool fileMissing READ fileMissing CONSTANT)
    bool fileMissing() const { return m_row.state == QStringLiteral("missing"); }
    Q_PROPERTY(bool noArtwork READ noArtwork CONSTANT)
    bool noArtwork() const { return m_row.canPreview && m_row.image.isEmpty(); }
    IPUT_ROW_ROLE(QString, needsInfoLabel)
    IPUT_ROW_ROLE(QString, needsInfoReason)
    IPUT_ROW_ROLE(QString, undoLabel)
    IPUT_ROW_ROLE(QString, cleanUpLabel)
    IPUT_ROW_ROLE(QString, editLabel)
    IPUT_ROW_ROLE(QString, path)
    IPUT_ROW_ROLE(QString, displayPath)
    IPUT_ROW_ROLE(QString, openLabel)
    IPUT_ROW_ROLE(QString, folderKind)
    IPUT_ROW_ROLE(QString, kindLabel)
    IPUT_ROW_ROLE(QString, detail)
    IPUT_ROW_ROLE(bool, available)
    IPUT_ROW_ROLE(bool, canPreview)
    IPUT_ROW_ROLE(bool, video)
    IPUT_ROW_ROLE(bool, needsInfo)
    IPUT_ROW_ROLE(bool, needsFix)
    IPUT_ROW_ROLE(bool, showSize)
    IPUT_ROW_ROLE(double, progress)
    // Folders & Files: a file's name; a folder's file counts (all files below it).
    IPUT_ROW_ROLE(QString, fileName)
    IPUT_ROW_ROLE(bool, root)
    IPUT_ROW_ROLE(uint, count)
    IPUT_ROW_ROLE(uint, musicCount)
    IPUT_ROW_ROLE(uint, videoCount)
    IPUT_ROW_ROLE(uint, playlistCount)
    IPUT_ROW_ROLE(uint, needsFixCount)
#undef IPUT_ROW_ROLE
    // A library file's path relative to its library folder, for display; path stays absolute.
    Q_PROPERTY(QString libraryPath MEMBER m_libraryPath CONSTANT)
    Q_PROPERTY(bool directory READ directory CONSTANT)
    Q_PROPERTY(bool media READ media CONSTANT)
    Q_PROPERTY(QString fileSystemName READ fileSystemName CONSTANT)
    Q_PROPERTY(QString fileSystemGlyph READ fileSystemGlyph CONSTANT)
    Q_PROPERTY(QString fileSystemMetric READ fileSystemMetric CONSTANT)
    Q_PROPERTY(QString fileSystemSubtitle READ fileSystemSubtitle CONSTANT)
    Q_PROPERTY(QString fileSystemSize READ fileSystemSize CONSTANT)

public:
    BrowserRow() = default;
    bool directory() const;
    bool media() const; // A song or music video, which has a Play button.
    // The name of its Play button: what a click does, or why the file can't be played.
    Q_INVOKABLE QString previewLabel(bool playing) const;
    QString fileSystemName() const;
    QString fileSystemGlyph() const;
    QString fileSystemMetric() const;
    QString fileSystemSubtitle() const;
    QString fileSystemSize() const;
    BrowserRow(const IPut::Client::Item &row, const IPut::Client::RowMarker &marker,
               QString libraryPath = {})
        : m_row(row), m_marker(marker),
          m_libraryPath(libraryPath.isEmpty() ? row.path : std::move(libraryPath)) {}

private:
    friend class BrowserModel;
    IPut::Client::Item m_row;
    IPut::Client::RowMarker m_marker;
    QString m_libraryPath;
};

class BrowserActions {
    Q_GADGET
    QML_VALUE_TYPE(browserActions)
    Q_PROPERTY(bool opensGroup READ opensGroup CONSTANT)
    Q_PROPERTY(bool showDeviceActions READ showDeviceActions CONSTANT)
    Q_PROPERTY(bool playlistAdd READ playlistAdd CONSTANT)
    bool playlistAdd() const { return m_playlistAdd; }
    bool opensGroup() const { return m_actions.open; }
    bool showDeviceActions() const {
        return m_actions.edit.visible || m_actions.save.visible || m_actions.remove.visible ||
               m_actions.cleanUp.visible || m_playlistAdd;
    }
#define IPUT_ACTION_ROLE(name)                                                                     \
    Q_PROPERTY(bool name##Visible READ name##Visible CONSTANT)                                     \
    Q_PROPERTY(bool name##Enabled READ name##Enabled CONSTANT)                                     \
    bool name##Visible() const {                                                                   \
        return m_actions.name.visible;                                                             \
    }                                                                                              \
    bool name##Enabled() const {                                                                   \
        return m_actions.name.enabled;                                                             \
    }
    IPUT_ACTION_ROLE(add)
    IPUT_ACTION_ROLE(undo)
    IPUT_ACTION_ROLE(edit)
    IPUT_ACTION_ROLE(save)
    IPUT_ACTION_ROLE(remove)
    IPUT_ACTION_ROLE(cleanUp)
    IPUT_ACTION_ROLE(trash)
#undef IPUT_ACTION_ROLE
    Q_PROPERTY(QString cleanUpReason READ cleanUpReason CONSTANT)
    QString cleanUpReason() const { return m_actions.cleanUp.reason; }
    Q_PROPERTY(bool fixing READ fixing CONSTANT)
    bool fixing() const { return m_fixing; }

public:
    BrowserActions() = default;
    explicit BrowserActions(const IPut::Client::RowActions &actions, bool playlistAdd = false,
                            bool fixing = false)
        : m_actions(actions), m_playlistAdd(playlistAdd), m_fixing(fixing) {}

private:
    IPut::Client::RowActions m_actions;
    bool m_playlistAdd = false, m_fixing = false;
};

class BrowserModel : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(DeviceHandle *defaultDevice READ defaultDevice WRITE setDefaultDevice NOTIFY
                   defaultDeviceChanged)
    Q_PROPERTY(DeviceHandle *device READ device NOTIFY deviceChanged)
    Q_PROPERTY(BrowserModel *destinations READ destinations WRITE setDestinations NOTIFY
                   destinationsChanged)
    Q_PROPERTY(bool library READ library WRITE setLibrary NOTIFY libraryChanged)
    Q_PROPERTY(QString view READ view NOTIFY changed)
    Q_PROPERTY(bool filesView READ filesView NOTIFY changed)
    Q_PROPERTY(QString emptyDescription READ emptyDescription NOTIFY changed)
    Q_PROPERTY(QString breadcrumbScopeTitle READ breadcrumbScopeTitle NOTIFY changed)
    Q_PROPERTY(QVariantList breadcrumbTrail READ breadcrumbTrail NOTIFY changed)
    Q_PROPERTY(QString locationKey READ locationKey NOTIFY changed)
    Q_PROPERTY(QString contentType READ contentType NOTIFY changed)
    Q_PROPERTY(QVariantList contentTypes READ contentTypes CONSTANT)
    Q_PROPERTY(QVariantList viewChoices READ viewChoices NOTIFY changed)
    Q_PROPERTY(BrowserModel *folderSource READ folderSource WRITE setFolderSource NOTIFY
                   folderSourceChanged)
    Q_PROPERTY(QVariantList folderChoices READ folderChoices NOTIFY folderChoicesChanged)
    Q_PROPERTY(QVariantList openFolderChoices READ openFolderChoices NOTIFY folderChoicesChanged)
    Q_PROPERTY(bool canOpenInFileManager READ canOpenInFileManager NOTIFY folderChoicesChanged)
    Q_PROPERTY(QString folderScopeTitle READ folderScopeTitle NOTIFY changed)
    Q_PROPERTY(QString viewTitle READ viewTitle NOTIFY changed)
    Q_PROPERTY(int scopeChoiceIndex READ scopeChoiceIndex NOTIFY folderChoicesChanged)
    Q_PROPERTY(int viewChoiceIndex READ viewChoiceIndex NOTIFY changed)
    Q_PROPERTY(bool ready READ ready NOTIFY changed)
    Q_PROPERTY(bool loaded READ loaded NOTIFY changed)
    Q_PROPERTY(QString readError READ readError NOTIFY changed)
    Q_PROPERTY(QString summary READ summary NOTIFY changed)
    Q_PROPERTY(bool inGroup READ inGroup NOTIFY changed)
    Q_PROPERTY(QString groupTitle READ groupTitle NOTIFY changed)
    Q_PROPERTY(QVariantList path READ path NOTIFY changed)
    Q_PROPERTY(QString pathTitle READ pathTitle NOTIFY changed)
    Q_PROPERTY(QString folderScope READ folderScope NOTIFY changed)
    Q_PROPERTY(bool canBack READ canBack NOTIFY changed)
    Q_PROPERTY(bool hasRows READ hasRows NOTIFY changed)
    Q_PROPERTY(bool offline READ offline NOTIFY changed)
    Q_PROPERTY(bool empty READ empty NOTIFY changed)
    Q_PROPERTY(bool showLibraryBrowser READ showLibraryBrowser NOTIFY changed)
    Q_PROPERTY(bool sortedByArtist READ sortedByArtist NOTIFY changed)
    Q_PROPERTY(bool canSort READ canSort NOTIFY changed)
    Q_PROPERTY(bool showPlays READ showPlays NOTIFY changed)
    Q_PROPERTY(QVariantList sortChoices READ sortChoices NOTIFY changed)
    Q_PROPERTY(int sortChoiceIndex READ sortChoiceIndex NOTIFY changed)
    Q_PROPERTY(QString sortSummary READ sortSummary NOTIFY changed)
    Q_PROPERTY(QString categoryCleanUpLabel READ categoryCleanUpLabel NOTIFY changed)
    Q_PROPERTY(bool fixingView READ fixingView NOTIFY changed)
    Q_PROPERTY(bool fixingAll READ fixingAll NOTIFY changed)
    Q_PROPERTY(QString undoMessage READ undoMessage NOTIFY undoMessageChanged)
    Q_PROPERTY(bool undoPaused READ undoPaused WRITE setUndoPaused NOTIFY undoMessageChanged)
    Q_PROPERTY(QString trashPath READ trashPath NOTIFY trashPathChanged)
    Q_PROPERTY(bool trashFolder READ trashFolder NOTIFY trashPathChanged)
    Q_PROPERTY(QString trashDetail READ trashDetail NOTIFY trashPathChanged)
    Q_PROPERTY(uint libraryFixViewCount READ libraryFixViewCount NOTIFY libraryFixCountsChanged)
    Q_PROPERTY(uint libraryFixAllCount READ libraryFixAllCount NOTIFY libraryFixCountsChanged)
    Q_PROPERTY(bool canFixLibraryView READ canFixLibraryView NOTIFY libraryFixCountsChanged)
    Q_PROPERTY(bool canFixLibraryAll READ canFixLibraryAll NOTIFY libraryFixCountsChanged)
    Q_PROPERTY(PreviewPlayer *preview READ preview WRITE setPreview NOTIFY previewPlayerChanged)
    Q_PROPERTY(bool previewVisible READ previewVisible WRITE setPreviewVisible NOTIFY
                   previewVisibilityChanged)
    Q_PROPERTY(int previewIndex READ previewIndex NOTIFY previewChanged)
    Q_PROPERTY(bool audioPreviewActive READ audioPreviewActive NOTIFY previewChanged)
    Q_PROPERTY(bool videoPreviewActive READ videoPreviewActive NOTIFY previewChanged)
    Q_PROPERTY(QString previewBadgeDetails READ previewBadgeDetails NOTIFY previewChanged)
    Q_PROPERTY(QString previewActionText READ previewActionText NOTIFY previewChanged)
    Q_PROPERTY(EditDraft *editDraft READ editDraft CONSTANT)
    Q_PROPERTY(SaveDraft *saveDraft READ saveDraft CONSTANT)
    Q_PROPERTY(PlaylistDraft *playlistDraft READ playlistDraft CONSTANT)
    Q_PROPERTY(bool canNewPlaylist READ canNewPlaylist NOTIFY changed)

public:
    // QML applies the focus/click mechanics after the shared client chooses the action.
    enum Action {
        None = int(IPut::Client::RowAction::None),
        Open = int(IPut::Client::RowAction::Open),
        Add = int(IPut::Client::RowAction::Add),
        Undo = int(IPut::Client::RowAction::Undo),
        Edit = int(IPut::Client::RowAction::Edit),
        Save = int(IPut::Client::RowAction::Save),
        Remove = int(IPut::Client::RowAction::Remove),
        CleanUp = int(IPut::Client::RowAction::CleanUp),
        Trash = int(IPut::Client::RowAction::Trash),
        AddToPlaylist = 100
    };
    Q_ENUM(Action)

    explicit BrowserModel(QObject *parent = nullptr);
    ~BrowserModel() override;
    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    const IPut::Client::Browser &browser() const { return m_browser; }
    const QList<IPut::Client::Item> &destinationRows() const;
    DeviceHandle *defaultDevice() const { return m_defaultDevice; }
    DeviceHandle *device() const { return m_device; }
    BrowserModel *destinations() const { return m_destinations; }
    void setDefaultDevice(DeviceHandle *device);
    void setDestinations(BrowserModel *destinations);
    void setLibrary(bool library);
    bool library() const { return m_library; }
    bool isFolderSource() const;
    QString view() const { return m_browser.view(); }
    bool filesView() const { return view() == QStringLiteral("files"); }
    QString emptyDescription() const;
    QString breadcrumbScopeTitle() const;
    QVariantList breadcrumbTrail() const;
    QString locationKey() const;
    QString contentType() const { return m_browser.contentType(); }
    QVariantList contentTypes() const;
    QVariantList viewChoices() const;
    QVariantList folderChoices() const;
    QVariantList openFolderChoices() const;
    bool canOpenInFileManager() const;
    QString folderScopeTitle() const { return m_browser.folderScopeTitle(); }
    QString viewTitle() const;
    int scopeChoiceIndex() const;
    int viewChoiceIndex() const;
    BrowserModel *folderSource() const { return m_folderSource; }
    void setFolderSource(BrowserModel *model);
    bool ready() const { return m_browser.ready(); }
    bool loaded() const { return m_browser.state() == IPut::Client::Browser::State::Ready; }
    QString readError() const;
    QString summary() const { return m_browser.summary(); }
    bool inGroup() const { return m_browser.inGroup(); }
    QString groupTitle() const { return m_browser.groupTitle(); }
    QVariantList path() const;
    QString pathTitle() const { return m_browser.path().last().title; }
    QString folderScope() const { return m_browser.folderScope(); }
    bool canBack() const { return m_browser.canBack(); }
    bool hasRows() const { return !m_browser.rows().isEmpty(); }
    bool offline() const { return IPut::Client::allRowsOffline(m_browser.rows()); }
    bool empty() const { return m_browser.isEmpty(); }
    bool showLibraryBrowser() const { return m_browser.showLibraryBrowser(); }
    bool sortedByArtist() const { return m_browser.sortedByArtist(); }
    bool canSort() const { return m_browser.canSort(); }
    bool showPlays() const { return !m_browser.sortChoices().isEmpty(); }
    QVariantList sortChoices() const;
    int sortChoiceIndex() const;
    QString sortSummary() const { return m_browser.sortSummary(); }
    Q_INVOKABLE void pickSortChoice(int index);
    QString categoryCleanUpLabel() const { return m_browser.categoryCleanUpLabel(); }
    QString undoMessage() const;
    bool undoPaused() const { return m_undoPaused; }
    void setUndoPaused(bool paused);
    QString trashPath() const { return m_trashSelection ? m_trashSelection->path : QString(); }
    bool trashFolder() const { return m_trashSelection && m_trashSelection->folder; }
    QString trashDetail() const { return m_trashSelection ? m_trashSelection->detail : QString(); }
    uint libraryFixViewCount() const { return m_fixView; }
    uint libraryFixAllCount() const { return m_fixAll; }
    bool fixingView() const;
    bool fixingAll() const;
    bool canFixLibraryView() const { return ready() && !m_countsRequest && m_fixView > 0; }
    bool canFixLibraryAll() const { return ready() && !m_countsRequest && m_fixAll > 0; }
    void submitLibraryEdit(const QString &id, const QVariantMap &fields, const QString &label);
    PreviewPlayer *preview() const { return m_preview; }
    void setPreview(PreviewPlayer *preview);
    bool previewVisible() const { return m_previewVisible; }
    void setPreviewVisible(bool visible);
    int previewIndex() const;
    bool audioPreviewActive() const;
    bool videoPreviewActive() const;
    QString previewBadgeDetails() const;
    QString previewActionText() const;
    EditDraft *editDraft() { return &m_edit; }
    SaveDraft *saveDraft() { return &m_save; }
    PlaylistDraft *playlistDraft() { return &m_playlist; }
    bool canNewPlaylist() const;
    Q_INVOKABLE void newPlaylist();

    Q_INVOKABLE void pickTargetChoice(int index);
    Q_INVOKABLE void selectView(const QString &view);
    Q_INVOKABLE void selectTab(const QString &view);
    Q_INVOKABLE void selectContentType(const QString &type);
    Q_INVOKABLE void selectViewChoice(const QString &view);
    Q_INVOKABLE void selectFolder(const QString &id);
    Q_INVOKABLE void reload();
    Q_INVOKABLE void back();
    Q_INVOKABLE void navigateTo(int index);
    // Show a folder (a folder row, a library folder, or the current folder for "") or a file row
    // selected in its folder, in the desktop's file manager.
    Q_INVOKABLE void showFolder(const QString &id);
    Q_INVOKABLE void showItem(int index, const QString &id);
    Q_INVOKABLE void setCurrentRow(int index);
    // Where a row from before the last reload is now. -1 if it is gone, or if its ID was or is
    // there more than once and rows changed: then it could be any of them.
    Q_INVOKABLE int rowAfterReload(int index) const;
    Q_INVOKABLE Action keyboardAction(int index, const QString &id, bool revealed) const;
    Q_INVOKABLE void act(Action action, int index, const QString &id);
    Q_INVOKABLE void requestPreview(int index, const QString &id);
    Q_INVOKABLE bool toggleAudioPreview();
    Q_INVOKABLE void closeVideoPreview();
    Q_INVOKABLE void activatePreviewAction();
    Q_INVOKABLE void undo();
    Q_INVOKABLE void dismissUndo();
    Q_INVOKABLE void confirmTrash();
    Q_INVOKABLE void cancelTrash();
    Q_INVOKABLE void cleanUpAll();
    Q_INVOKABLE void cleanUpCategory();
    void addFolder(const QString &path, const QString &kind);
    Q_INVOKABLE void removeFolder(const QString &path);
    Q_INVOKABLE void changeVideoKind(const QString &path, const QString &kind);

signals:
    void sortChanged();
    void changed();
    void rowsReplaced(bool contextChanged, int keepRow);
    void undoMessageChanged();
    void trashPathChanged();
    void libraryFixCountsChanged();
    void defaultDeviceChanged();
    void deviceChanged();
    void destinationsChanged();
    void folderSourceChanged();
    void folderChoicesChanged();
    void libraryChanged();
    void previewPlayerChanged();
    void previewVisibilityChanged();
    void previewChanged();
    void revealPreview(int index);

private:
    QPointer<BrowserModel> m_folderSource;
    QMetaObject::Connection m_folderDestroyed;
    QString libraryPath(const QString &path) const;
    void refreshLibraryPaths();
    void pickTarget(const QString &path);
    void syncDevice();
    void updateActions();
    void refreshLibraryFixCounts();
    QStringList rowIds() const;
    int retainedRow() const;
    QString previewContextKey() const;
    void syncPreviewContext(bool rowsReplaced = false);
    QList<iput::preview::PreviewEntry> previewEntries() const;
    const IPut::Client::Item *previewRow() const;
    IPut::Client::RowActions describe(const IPut::Client::Item &row) const;
    bool canAddToPlaylist(const IPut::Client::Item &row) const;
    // Names of this model's Fix buttons, see AppSession::watchIntent.
    QString fixName(const QString &scope, const QString &item = {}) const;
    QString allFix() const { return fixName(QStringLiteral("all")); }
    QString viewFix() const { return fixName(QStringLiteral("view"), locationKey()); }
    QString rowFix(const IPut::Client::Item &row) const {
        return fixName(QStringLiteral("item"), row.id);
    }
    void beginPlaylist(const QString &id, const QString &add = {});
    AppSession &m_session;
    IPut::Client::Browser m_browser;
    int m_currentRow = -1;
    QStringList m_rowIdsBeforeReset;
    IPut::Client::UndoBanner m_undo;
    IPut::Client::LibraryUndoRequests m_libraryUndo;
    QTimer m_libraryUndoTimeout;
    bool m_undoPaused = false;
    int m_undoRemaining = 10000;
    std::optional<IPut::Client::LibraryTrashSelection> m_trashSelection;
    quint64 m_countsRequest = 0;
    uint m_fixView = 0, m_fixAll = 0;
    EditDraft m_edit;
    SaveDraft m_save;
    PlaylistDraft m_playlist;
    QPointer<DeviceHandle> m_defaultDevice, m_device;
    bool m_syncing = false;
    bool m_playlistActionsAvailable = false;
    QPointer<BrowserModel> m_destinations;
    QPointer<PreviewPlayer> m_preview;
    const QUuid m_previewScope = QUuid::createUuid();
    QString m_previewContext;
    bool m_previewVisible = false;
    QString m_pickedTarget;
    bool m_library = false;
    iput::app::FileManagerReveal m_reveal;
};
