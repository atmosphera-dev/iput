// SPDX-License-Identifier: GPL-3.0-or-later
pragma Singleton
import QtQuick

QtObject {
    readonly property bool dark: Application.styleHints.colorScheme === Qt.ColorScheme.Dark
    // Qt 6.12+ reports the platform motion preference; older Qt keeps the default motion.
    readonly property bool reducedMotion: (Application.styleHints.accessibility?.motionPreference ?? -1)
        === Qt.ReducedMotion
    readonly property color rail: "#1E222B" // --rail
    readonly property color railInk: "#F2F4F7" // --rail-ink
    readonly property color railRule: "#343A46" // --rail-rule
    readonly property color railEdge: "#2E333D" // .dark .rail
    readonly property color lcdInk: "#202B3D" // supplied lit LCD artwork
    readonly property color appSelected: "#2C313B" // .src.app.sel
    readonly property color deviceSelected: "#2A3B4A" // --acc-rail
    readonly property color canvas: dark ? "#0D0E12" : "#E8ECEF" // --canvas
    readonly property color page: dark ? "#14161C" : "#F7F8FA" // --page
    readonly property color ink: dark ? "#F2F4F7" : "#1E222B" // --ink
    readonly property color muted: dark ? "#A2A9B4" : "#58606C" // --ink2
    readonly property color rule: dark ? "#252932" : "#D6DCE1" // --rule
    readonly property color ruleStrong: dark ? "#3E444F" : "#ADB5BE" // --rule2
    readonly property color hover: dark ? "#1C1F27" : "#EBEEF1" // --hover
    readonly property color field: dark ? "#191C23" : "#FFFFFF" // --field
    readonly property color buttonLine: dark ? "#3E444F" : "#B8C1CA" // --btn-line
    readonly property color disabledSurface: dark ? "#1C2028" : "#E6EAEE"
    readonly property color disabledInk: dark ? "#A9B1BD" : "#5F6B77"
    readonly property color disabledLine: dark ? "#697482" : "#8B97A3"
    readonly property real disabledAccentOpacity: 0.38
    readonly property color quietLine: dark ? "#41566A" : "#A4BFD0" // --btn-line2
    readonly property color free: dark ? "#252932" : "#DCE2E7" // --free
    readonly property color storageLine: dark ? "#576171" : "#9DA8B3"
    readonly property color storageVideoFallback: dark ? "#4F637A" : "#7599B5"
    readonly property color defaultBody: "#79C6EE" // --ipod-body
    readonly property color wheel: "#F7F9FB" // --ipod-wheel
    readonly property color podMenuHighlightInk: "#FFFFFF" // iPod screen artwork
    readonly property real accentTintOpacity: dark ? 0.17 : 0.24 // --acc-tint
    readonly property real playingTintOpacity: dark ? 0.14 : 0.07
    readonly property color linkIdle: muted // Sync + Eject link: icon and bracket, unlinked
    readonly property color linkHover: field // Sync + Eject link: toggle hover fill
    readonly property real linkIdleOpacity: 0.76 // unlinked icon at rest
    readonly property real linkArmsIdleOpacity: 0.34 // bracket, unlinked
    readonly property real linkArmsActiveOpacity: 0.58 // bracket, linked
    readonly property color podScreen: "#E3EBF1" // --ipod-screen
    readonly property color podMiniScreen: "#1C1F25" // #ipod-mini screen
    readonly property color menuGlyph: "#8E99A4" // #scr-menu lines
    readonly property color undoLine: "#66FFFFFF" // .undo .rbtn
    readonly property real swatchOutlineTint: 0.36 // Distinguish the sample before the selection ring
    readonly property color dialogScrim: dark ? "#B0000000" : "#8C111317"
    readonly property color dialogLine: dark ? "#697482" : "#737E89"
    readonly property color letterbox: "#111317" // .fopt letterbox
    readonly property color clear: "transparent"
    readonly property color dangerInk: dark ? "#FF9588" : "#AB2929"
    readonly property color dangerButton: "#AB2929"

    readonly property string fontFamily: "Liberation Sans" // body font-family
    readonly property int titleSize: 32 // h1
    readonly property real titleTracking: -1.12 // h1 letter-spacing
    readonly property int statusSize: 17 // .line, .tabrow h2
    readonly property int headerButtonSize: 16 // .hbtn
    readonly property int bodySize: 15 // .src .nn, .t1, .tab, .fr
    readonly property int labelSize: 15 // .legend, .rbtn, .t2 (rounded)
    readonly property int smallSize: 14 // .src .ns, .tab .n
    readonly property int tinySize: 11 // .gh, .opt .pm
    readonly property int swatchTextSize: 12 // .opt .pn (rounded)

    readonly property int windowWidth: 1280 // .win
    readonly property int windowHeight: 800 // .win
    readonly property int minimumWidth: 1100 // desktop layout: preserve authored columns
    readonly property int minimumHeight: 600 // desktop layout: list remains scrollable
    readonly property int playlistEditorWidth: 940
    readonly property int playlistEditorHeight: 650
    readonly property int railWidth: 76
    readonly property real railDeviceShare: 0.55 // allow many devices to scroll without hiding Settings
    readonly property int brandTargetWidth: 56
    readonly property int brandTargetHeight: 30
    readonly property int wordmarkWidth: 42 // 75% of the approved mock's wordmark
    readonly property int appIconPreview: 40 // app icon choice: a header thumbnail, settingsTab tall
    readonly property int railIcon: 26 // .src .ico
    readonly property int railDeviceHeight: 82 // .pod
    readonly property int railArtwork: 68 // .pod svg[data-art]
    readonly property int contentTypeTarget: 48
    readonly property real libraryMenuTintOpacity: 0.22
    readonly property int railMiniHeight: 42 // wizard summary miniature
    readonly property int brandTop: 26 // .brand
    readonly property int bandTop: 22 // .band
    readonly property int sourceTop: 16 // .src
    readonly property int sourceBottom: 14 // .src
    readonly property int railDividerInset: 14
    readonly property int accentBar: 4 // .src.sel
    readonly property int tabBar: 3 // .tab.on
    readonly property int ruleWidth: 1 // .band, .row, .frow
    readonly property int outlineWidth: 2 // .sw.on
    readonly property int contentInset: 44 // .band, .tabrow
    readonly property int listInset: 32 // .list
    readonly property int pageBottom: 20 // .band.pagehead, .undo, .sbody
    readonly property int bandGap: 36 // .band
    readonly property int legendGap: 21 // .legend
    readonly property int toolWidth: 132 // .band
    readonly property int diagramHeight: 226 // .diagram
    readonly property int headerArtworkHeight: 104
    readonly property int headerDeviceSize: 200
    readonly property int lcdRotationDuration: 1800
    readonly property int footerBodyHeight: 34
    readonly property int statusBarHeight: 34 // with its top rule, whatever the text
    readonly property int statusBarInset: 12
    readonly property int previewHeight: 262 // .preview .diagram
    readonly property int dot: 11 // .line.dot::before, .key::before
    readonly property int meterHeight: 12 // .meter
    readonly property int meterTop: 23 // .meter
    readonly property int meterRadius: 4 // .meter
    readonly property int progressHeight: 6 // .pb
    readonly property int progressWidth: 56 // .pb
    readonly property int statusProgressWidth: 160 // .line .pb
    readonly property int largeButton: 42 // .hbtn
    readonly property int linkTarget: 24 // Sync + Eject link toggle target
    readonly property int linkIcon: 18 // Sync + Eject link icon
    readonly property int linkBracketHeight: 10 // bracket arm drop to the icon's center line
    readonly property int linkBracketRadius: 5 // bracket corner
    readonly property int linkMotion: reducedMotion ? 0 : 140 // ms, face crossfade and link colors
    readonly property var linkEasing: [0.22, 0.75, 0.25, 1, 1, 1] // cubic-bezier(.22,.75,.25,1)
    readonly property int spinnerDuration: 900 // ms per turn of a busy button's glyph
    readonly property int toolTipDelay: 1000 // ms the pointer (or focus) rests before a tooltip shows
    readonly property int buttonHeight: 35 // .rbtn, .input
    readonly property int buttonRadius: 7 // .hbtn, .rbtn
    readonly property int buttonPadding: 13 // .rbtn
    readonly property int buttonContentPadding: gap // around an ActionButton's custom content
    readonly property int headerPadding: 15 // .hbtn, .tab vertical
    readonly property real offlineOpacity: 0.45 // .frow.offl
    readonly property real staleOpacity: 0.55 // .meter.stale
    readonly property int icon: 20 // .icon, .frow svg
    readonly property int artPlaceholderSize: 28
    readonly property int tabIcon: 18 // .tab svg, .st .b
    readonly property int markerIcon: 16 // .st svg.f
    readonly property int tabMiniWidth: 14 // .tab svg.m
    readonly property int tabMiniHeight: 22 // .tab svg.m
    readonly property int pickerMiniWidth: 16 // .hbtn .mini
    readonly property int pickerMiniHeight: 26 // .hbtn .mini
    readonly property int pickerMaxWidth: 280
    readonly property int rowPadding: 12 // .row, .st, .tab
    readonly property int rowGap: 16 // .row
    readonly property int rowRadius: 6 // .row.hov
    readonly property real libraryRowTintOpacity: 0.13
    readonly property int thumbWidth: 64 // .thumb
    readonly property int thumbHeight: 36 // .thumb
    readonly property int coverSize: 48 // .cover
    readonly property int previewCoverSize: 42
    readonly property int previewVideoWidth: 640
    readonly property int previewVideoHeight: 360
    readonly property int previewButtonSize: 30
    readonly property int previewThumbSize: 12
    readonly property int previewHeadingSize: 18
    readonly property int previewTitleLane: 23
    readonly property int previewMetadataLane: rowSubtitleHeight + 2 * hairGap
    readonly property int previewHeaderHeight: 2 * rowPadding + previewTitleLane + tinyGap + previewMetadataLane
    readonly property int previewControlsHeight: buttonHeight + 2 * rowPadding
    readonly property int previewTimeWidth: 50
    readonly property int previewAutoplayWidth: buttonHeight
    readonly property int previewActionWidth: buttonHeight
    readonly property int previewBadgeMaxWidth: 160
    readonly property int previewMetaWidth: 245
    readonly property color previewButtonSurface: "#D909101B"
    readonly property color previewButtonInk: "#FFFFFF"
    readonly property color previewBand: dark ? field : canvas
    readonly property int previewVolumeTrackHeight: 108
    readonly property int previewVolumeArrowHeight: smallGap
    readonly property int previewVolumeArrowWidth: 2 * previewVolumeArrowHeight
    readonly property int artRadius: 3 // .thumb, .cover
    readonly property int editorCoverSize: 82
    readonly property int rowSubtitleHeight: 19 // Subtitle lane fits the status badge
    readonly property int measureWidth: 78 // Shared duration/count column
    readonly property int sizeMeasure: 72 // Library byte sizes
    readonly property int rowStatusWidth: 240 // Shared status and inline Undo column
    readonly property int playsWidth: 120
    readonly property int libraryRowActionsWidth: 4 * buttonHeight + 3 * hairGap
    readonly property int libraryRowStatusWidth: 64
    readonly property int libraryRowPathMinimum: 96
    readonly property int markerHeight: 28 // .st
    readonly property int markerRadius: 14 // .st
    readonly property int undoRadius: 8 // .undo
    readonly property int libraryTrashDialogWidth: 480
    readonly property int libraryTrashTitleSize: 21
    readonly property int libraryTrashTitleInset: 18
    readonly property int libraryTrashTitleLineHeight: 28
    readonly property int libraryTrashCornerRadius: 10
    readonly property int libraryTrashSideInset: 24
    readonly property int libraryTrashPathInset: 15
    readonly property int libraryTrashPathLineHeight: 26
    readonly property int libraryTrashButtonSize: 36
    readonly property int libraryUndoGap: 32
    readonly property int firstSyncDialogWidth: 560
    readonly property int undoInset: 18 // .undo
    readonly property int undoPadding: 7 // .undo
    readonly property int folderTitleWidth: 130 // .frow
    readonly property int settingsLabelWidth: 170 // .fr
    readonly property int settingsPreviewWidth: 200 // .sbody
    readonly property int settingsGap: 40 // .sbody
    readonly property int nameWidth: 320 // .input
    readonly property int settingsRecordWidth: 184 // Name and dated readings in the comparison grid
    readonly property int frameWidth: 120 // .fopt svg
    readonly property int frameHeight: 90 // .fopt svg
    readonly property int frameCardInset: mediumGap // Framing preview leading inset
    readonly property int radioHeight: 32 // .ro
    readonly property int swatch: 28 // .sw
    readonly property int swatchOption: 70 // Shared default and featured swatch columns
    readonly property int hairGap: 2 // .tx, .tabs, .meter
    readonly property int tinyGap: 4 // .src
    readonly property int smallGap: 6 // .key, .picker
    readonly property int gap: 8 // .acts, .line, .frow vertical
    readonly property int mediumGap: 10 // .tools, .ro, .grp
    readonly property int largeGap: 14 // .folders, .slot, .undo
    readonly property int summaryBottom: 9 // .lhead bottom padding
    readonly property int zero: 0

    readonly property string assets: "qrc:/iput/assets/"
    readonly property int wizardTitleSize: 26
    readonly property int wizardSectionGap: 28
    readonly property int wizardFramingWidth: 440

    // Library folders (astra-folders design plan)
    readonly property int settingsHeaderHeight: 72 // title, tabs and Add in one row
    readonly property int settingsTab: 48 // square tabs, smallGap apart
    readonly property int folderListTop: 10 // content below the header
    readonly property int folderRowHeight: 65 // one line per row
    readonly property int folderGap: 14 // between row columns
    readonly property int folderNameWidth: 195
    readonly property int folderNamePathGap: 16
    readonly property int folderTarget: 36 // Open and Remove targets
    readonly property int folderOpenIcon: 23
    readonly property int folderIcon: 19 // trailing icons
    readonly property int folderAddIcon: 21
    readonly property int folderNameSize: 15
    readonly property int folderPathSize: 14
    readonly property int folderKindSize: 15
    readonly property int folderChevron: 16
    readonly property int folderChevronGap: 6
    readonly property real folderWashOpacity: 0.19 // hover and expanded controls
    readonly property int folderEmptyGlyph: 42
    readonly property int folderEmptyTarget: 60
    readonly property int folderEmptyGap: 10
    readonly property int kindMenuMinWidth: 202
    readonly property int kindMenuInset: 5
    readonly property int kindMenuItem: 38
    readonly property int kindMenuRadius: 9
    readonly property int kindMenuOffset: 6
    readonly property int kindIconColumn: 38
    readonly property int kindGlyph: 17
    readonly property real kindPairWidth: 36 * kindGlyph / 24 // i-music-movie.svg viewBox
    readonly property real kindPairHeight: 32 * kindGlyph / 24
    readonly property int kindLabelGap: 10

    // Folders & Files: fixed metric/action lanes, a wrapping identity lane.
    readonly property int filesRow: 68
    readonly property int filesCompactRow: 60
    readonly property int filesTypeColumn: 54
    readonly property int filesMetricColumn: 112
    readonly property int filesRevealedActions: 5 * filesTarget + 4 * hairGap + smallGap // Show to Delete
    readonly property int filesActionsColumn: gap + filesTarget + hairGap + filesRevealedActions // Play first
    readonly property int filesAddColumn: 60
    readonly property int filesSizeColumn: 80
    readonly property int filesTarget: 36
    readonly property int filesActionGlyph: 19
    readonly property int filesFolderGlyph: 28
    readonly property int filesFileGlyph: 23
    readonly property int filesTrashWidth: 566

    // Floating results, shared with Undo (astra-notices).
    readonly property color noticeSurface: dark ? "#303642" : rail
    readonly property color noticeEdge: "#48505D"
    readonly property color noticeMuted: "#C3CBD6"
    readonly property color noticeSuccess: "#87D9BC"
    readonly property color noticePartial: "#FFD087"
    readonly property color noticeError: "#FF978F"
    readonly property color noticeCountSurface: "#12FFFFFF"
    readonly property int noticeMaximumWidth: 520
    readonly property int noticeExpandedWidth: 390
    readonly property int noticeTarget: 36
    readonly property int noticeListRow: 48
    readonly property int noticeIcon: 21
    readonly property int noticeActionIcon: 19
    readonly property int noticeInspectIcon: 22
    readonly property int noticeDetailSize: 13
    readonly property int noticeInset: 10
    readonly property int noticeIconGap: 9
    readonly property int noticeCopyGap: 18
    readonly property int noticeUndoGap: 24
    readonly property int noticeNarrow: 300
    readonly property int noticeProblemsWidth: 640
    readonly property int noticeProblemsHeight: 400

}
