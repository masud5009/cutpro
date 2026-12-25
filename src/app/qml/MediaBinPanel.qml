import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import CutPro.App

// CapCut Desktop Pro-Style Left Icon Rail (56px) + Clean Studio Content Browser
Rectangle {
    id: panel
    required property var workspace
    signal requestOpenSaveTemplateDialog()

    // 0 = Media, 1 = Text, 2 = Stickers, 3 = Effects, 4 = Captions, 5 = Templates, 6 = Audio, 7 = Images, 8 = Stock
    property int activeRail: 0
    // Inside Effects (rail 3): 0 = Filters, 1 = Video FX, 2 = Transitions
    property int effectsSubTab: 0

    property string mediaSearchQuery: ""
    property string effectsSearchQuery: ""
    property string stickerCategoryFilter: "All"
    property string filterCategory: "All"

    // "Favorites" is not a category of the catalogs: it picks from all of them
    readonly property string favoritesName: "Favorites"
    property bool vfxFavorites: false
    property bool transitionFavorites: false
    function withFavorites(categories) {
        return [categories[0], panel.favoritesName].concat(categories.slice(1))
    }
    // The items, or the marked ones among them; `revision` updates the list when a mark changes
    function onlyFavorites(on, kind, items) {
        return on && panel.workspace.favorites.revision >= 0 ? panel.workspace.favorites.pick(kind, items) : items
    }

    // Cards with a 16:9 preview over one line of text
    function previewCellHeight(cellWidth) {
        return Math.round((cellWidth - 20) * 9 / 16) + 42
    }

    color: Theme.bgPanel
    border.color: Theme.borderSubtle
    border.width: 1

    FileDialog {
        id: importMediaDialog
        title: "Import Media Files"
        fileMode: FileDialog.OpenFiles
        nameFilters: [
            "Media Files (*.mp4 *.mov *.mkv *.avi *.webm *.m4v *.wav *.mp3 *.m4a *.aac *.flac *.png *.jpg *.jpeg)",
            "All Files (*)"
        ]
        onAccepted: panel.workspace.mediaBin.importUrls(selectedFiles)
    }

    FileDialog {
        id: importStickerDialog
        title: "Import Custom Sticker / Graphic"
        fileMode: FileDialog.OpenFile
        nameFilters: [
            "Stickers & Images (*.png *.gif *.svg *.jpg *.jpeg *.bmp *.ico *.json)",
            "All Files (*)"
        ]
        onAccepted: panel.workspace.timeline.addStickerFromUrl(selectedFile, -1.0, 3.0)
    }

    FileDialog {
        id: importTransitionDialog
        title: "Import Transition Preset (.cptran)"
        fileMode: FileDialog.OpenFile
        nameFilters: ["CutPro Transition Preset (*.cptran)"]
        onAccepted: panel.workspace.transitionPresets.importPresetUrl(selectedFile, false)
    }

    FileDialog {
        id: exportTransitionDialog
        property string presetId: ""
        title: "Export Transition Preset (.cptran)"
        fileMode: FileDialog.SaveFile
        defaultSuffix: "cptran"
        nameFilters: ["CutPro Transition Preset (*.cptran)"]
        onAccepted: panel.workspace.transitionPresets.exportPresetToUrl(presetId, selectedFile)
    }

    Popup {
        id: confirmDeleteTransitionPopup
        property string presetId: ""
        property string presetName: ""

        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        width: 360
        padding: 16

        background: Rectangle {
            radius: Theme.radiusModal
            color: Theme.bgPopup
            border.color: Theme.borderStrong
            border.width: 1
        }

        contentItem: ColumnLayout {
            spacing: 12

            Text {
                text: "Delete '" + confirmDeleteTransitionPopup.presetName + "'?"
                textFormat: Text.PlainText
                color: Theme.textPrimary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeHeading
                font.weight: Font.DemiBold
                Layout.fillWidth: true
                wrapMode: Text.Wrap
            }

            Text {
                text: "The preset is removed from your library. Transitions already on a timeline keep their look."
                color: Theme.textSecondary
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeBody
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Item { Layout.fillWidth: true }

                StudioButton {
                    text: "Cancel"
                    onClicked: confirmDeleteTransitionPopup.close()
                }

                StudioButton {
                    danger: true
                    text: "Delete"
                    onClicked: {
                        panel.workspace.transitionPresets.deletePreset(confirmDeleteTransitionPopup.presetId)
                        confirmDeleteTransitionPopup.close()
                    }
                }
            }
        }
    }

    // Asset Right-Click Context Menu (keeps asset cards calm & uncluttered!)
    Menu {
        id: assetContextMenu
        property string targetAssetId: ""
        property bool targetHasVideo: false
        property int targetProxyCode: 0
        width: 205
        topPadding: 4
        bottomPadding: 4
        leftPadding: 4
        rightPadding: 4

        delegate: MenuItem {
            id: cmItem
            implicitHeight: 28
            contentItem: Text {
                text: cmItem.text
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeBody
                color: !cmItem.enabled
                       ? Theme.textMuted
                       : (cmItem.highlighted ? Theme.textPrimary : Theme.textSecondary)
                leftPadding: 8
                verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                radius: 4
                color: cmItem.highlighted && cmItem.enabled ? Theme.bgHover : "transparent"
            }
        }

        background: Rectangle {
            radius: Theme.radiusCard
            color: Theme.bgPopup
            border.color: Theme.borderStrong
            border.width: 1
        }

        MenuItem {
            text: "Add to Timeline"
            onTriggered: {
                panel.workspace.mediaBin.selectedAssetId = assetContextMenu.targetAssetId
                panel.workspace.timeline.addAssetToTimeline(assetContextMenu.targetAssetId, "", -1.0)
            }
        }

        MenuItem {
            text: "Open in Source Monitor"
            onTriggered: panel.workspace.source.open(assetContextMenu.targetAssetId)
        }

        MenuItem {
            text: "Insert at Playhead"
            onTriggered: panel.workspace.source.insertFile(assetContextMenu.targetAssetId)
        }

        MenuItem {
            text: "Replace Selected Clip"
            enabled: panel.workspace.clipTools.canReplace
            onTriggered: panel.workspace.clipTools.replaceWith(assetContextMenu.targetAssetId, 0.0, false)
        }

        MenuItem {
            text: "Insert & Detect Scene Cuts"
            enabled: assetContextMenu.targetHasVideo && !panel.workspace.vfx.isDetectingScenes
            onTriggered: {
                panel.workspace.mediaBin.selectedAssetId = assetContextMenu.targetAssetId
                panel.workspace.vfx.insertAndDetectScenesForAsset(assetContextMenu.targetAssetId)
            }
        }

        MenuSeparator {
            contentItem: Rectangle { implicitHeight: 1; color: Theme.divider }
        }

        MenuItem {
            text: (assetContextMenu.targetProxyCode === 1 || assetContextMenu.targetProxyCode === 2)
                  ? "Stop Proxy Generation"
                  : "Generate 540p Proxy"
            enabled: assetContextMenu.targetHasVideo && assetContextMenu.targetProxyCode !== 3
            onTriggered: {
                if (assetContextMenu.targetProxyCode === 1 || assetContextMenu.targetProxyCode === 2) {
                    panel.workspace.mediaBin.cancelProxy(assetContextMenu.targetAssetId)
                } else {
                    panel.workspace.mediaBin.generateProxy(assetContextMenu.targetAssetId)
                }
            }
        }
    }

    DropArea {
        anchors.fill: parent
        onDropped: function(drop) {
            if (drop.hasUrls) {
                panel.activeRail = 0
                panel.workspace.mediaBin.importUrls(drop.urls)
            }
        }
    }

    component RailItem: Item {
        id: railBtn
        required property int railIndex
        required property string iconName
        required property string label
        property int badgeCount: 0

        readonly property bool isCurrent: panel.activeRail === railBtn.railIndex
        Layout.fillWidth: true
        implicitHeight: 50

        Rectangle {
            anchors.fill: parent
            anchors.margins: 4
            radius: Theme.radiusControl
            color: railBtn.isCurrent
                   ? Theme.bgHover
                   : (railMouse.containsMouse ? "#151923" : "transparent")
        }

        // Crisp left active accent bar
        Rectangle {
            visible: railBtn.isCurrent
            width: 3
            height: 22
            radius: 1.5
            x: 1
            anchors.verticalCenter: parent.verticalCenter
            color: Theme.accent
        }

        ColumnLayout {
            anchors.centerIn: parent
            spacing: 3

            Item {
                Layout.alignment: Qt.AlignHCenter
                width: 20
                height: 18

                StudioIcon {
                    anchors.centerIn: parent
                    name: railBtn.iconName
                    size: 17
                    iconColor: railBtn.isCurrent
                               ? Theme.accent
                               : (railMouse.containsMouse ? Theme.textPrimary : Theme.textSecondary)
                }

                Rectangle {
                    visible: railBtn.badgeCount > 0
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.rightMargin: -6
                    anchors.topMargin: -3
                    width: 13
                    height: 13
                    radius: 6.5
                    color: Theme.accent

                    Text {
                        anchors.centerIn: parent
                        text: String(Math.min(99, railBtn.badgeCount))
                        color: "#FFFFFF"
                        font.family: Theme.fontMono
                        font.pixelSize: 8
                        font.weight: Font.Bold
                    }
                }
            }

            Text {
                Layout.alignment: Qt.AlignHCenter
                text: railBtn.label
                color: railBtn.isCurrent
                       ? Theme.textPrimary
                       : (railMouse.containsMouse ? Theme.textSecondary : Theme.textMuted)
                font.family: Theme.fontUi
                font.pixelSize: Theme.sizeMicro
                font.weight: railBtn.isCurrent ? Font.DemiBold : Font.Medium
            }
        }

        MouseArea {
            id: railMouse
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: function(mouse) {
                void(mouse)
                panel.activeRail = railBtn.railIndex
            }
        }
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        // =========================================================
        // FAR-LEFT 56px VERTICAL STUDIO ICON RAIL
        // =========================================================
        Rectangle {
            Layout.preferredWidth: 56
            Layout.fillHeight: true
            color: Theme.bgRecessed

            ColumnLayout {
                anchors.fill: parent
                anchors.topMargin: 6
                anchors.bottomMargin: 8
                spacing: 2

                RailItem {
                    railIndex: 0
                    iconName: "media"
                    label: "Media"
                    badgeCount: panel.workspace.mediaBin.count
                }
                RailItem {
                    railIndex: 6
                    iconName: "music"
                    label: "Audio"
                }
                RailItem {
                    railIndex: 1
                    iconName: "text"
                    label: "Text"
                }
                RailItem {
                    railIndex: 8
                    iconName: "folder"
                    label: "Stock"
                }
                RailItem {
                    railIndex: 7
                    iconName: "image"
                    label: "Images"
                }
                RailItem {
                    railIndex: 2
                    iconName: "sticker"
                    label: "Stickers"
                }
                RailItem {
                    railIndex: 3
                    iconName: "effects"
                    label: "Effects"
                }
                RailItem {
                    railIndex: 4
                    iconName: "captions"
                    label: "Captions"
                    badgeCount: panel.workspace.captions.cueCount
                }
                RailItem {
                    railIndex: 5
                    iconName: "templates"
                    label: "Templates"
                    badgeCount: panel.workspace.templates.unfilledSlotCount
                }

                Item { Layout.fillHeight: true }
            }

            Rectangle {
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                width: 1
                color: Theme.borderSubtle
            }
        }

        // =========================================================
        // RIGHT CONTENT BROWSER PANE
        // =========================================================
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            // -----------------------------------------------------
            // RAIL 0: MEDIA LIBRARY
            // -----------------------------------------------------
            ColumnLayout {
                anchors.fill: parent
                anchors.margins: Theme.sp12
                spacing: Theme.sp8
                visible: panel.activeRail === 0

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6

                    Text {
                        text: "MEDIA"
                        color: Theme.textSecondary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.sizeSection
                        font.weight: Font.Bold
                        font.letterSpacing: 0.8
                        Layout.fillWidth: true
                    }

                    StudioComboBox {
                        id: proxyCombo
                        implicitWidth: 122
                        implicitHeight: 26
                        font.pixelSize: Theme.sizeSection
                        model: ["Never", "Heavy clips", "All clips"]
                        displayText: ["Proxies: off", "Proxies: heavy", "Proxies: all"][currentIndex]
                        currentIndex: panel.workspace.mediaBin.proxyMode
                        onActivated: function(idx) { panel.workspace.mediaBin.proxyMode = idx }
                        ToolTip.visible: hovered && !popup.visible
                        ToolTip.delay: 400
                        ToolTip.text: "Which clips get a small copy that plays easily. Exports always use the original."
                    }

                    StudioButton {
                        primary: true
                        controlHeight: 26
                        iconName: "plus"
                        iconSize: 13
                        text: panel.workspace.mediaBin.busyImporting ? "Importing..." : "Import"
                        onClicked: importMediaDialog.open()
                    }
                }

                // Search bar
                Rectangle {
                    Layout.fillWidth: true
                    height: 28
                    radius: Theme.radiusControl
                    color: Theme.bgRecessed
                    border.color: mediaSearchField.activeFocus ? Theme.borderFocus : Theme.borderSubtle
                    border.width: 1

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 8
                        anchors.rightMargin: 6
                        spacing: 6

                        StudioIcon {
                            name: "search"
                            size: 13
                            iconColor: Theme.textMuted
                        }

                        TextInput {
                            id: mediaSearchField
                            Layout.fillWidth: true
                            color: Theme.textPrimary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.sizeBody
                            selectByMouse: true
                            clip: true
                            onTextChanged: panel.mediaSearchQuery = text

                            Text {
                                visible: mediaSearchField.text.length === 0
                                text: "Search imported media..."
                                color: Theme.textMuted
                                font.family: Theme.fontUi
                                font.pixelSize: Theme.sizeBody
                            }
                        }

                        StudioIconButton {
                            visible: mediaSearchField.text.length > 0
                            iconName: "close"
                            buttonSize: 18
                            iconSize: 11
                            onClicked: mediaSearchField.text = ""
                        }
                    }
                }

                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true

                    ColumnLayout {
                        anchors.centerIn: parent
                        width: parent.width - 24
                        spacing: 8
                        visible: panel.workspace.mediaBin.count === 0

                        StudioIcon {
                            Layout.alignment: Qt.AlignHCenter
                            name: "media"
                            size: 28
                            iconColor: Theme.textMuted
                        }

                        Text {
                            Layout.fillWidth: true
                            text: "Drop video, audio, or image files here\nor click Import to start editing"
                            color: Theme.textMuted
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.sizeBody
                            horizontalAlignment: Text.AlignHCenter
                            wrapMode: Text.WordWrap
                        }
                    }

                    ListView {
                        id: assetList
                        anchors.fill: parent
                        clip: true
                        spacing: 6
                        model: panel.workspace.mediaBin
                        ScrollBar.vertical: StudioScrollBar {}

                        delegate: Item {
                            id: cardWrap
                            required property string assetId
                            required property string name
                            required property string durationText
                            required property string resolutionText
                            required property bool isVfr
                            required property bool hasVideo
                            required property string thumbnailUrl
                            required property string proxyStatusText
                            required property int proxyStatusCode

                            readonly property bool matchesFilter:
                                panel.mediaSearchQuery.trim().length === 0 ||
                                cardWrap.name.toLowerCase().indexOf(panel.mediaSearchQuery.trim().toLowerCase()) >= 0
                            readonly property bool isSelectedAsset:
                                panel.workspace.mediaBin.selectedAssetId === cardWrap.assetId

                            visible: matchesFilter
                            width: assetList.width
                            height: matchesFilter ? 68 : 0

                            Rectangle {
                                id: card
                                anchors.fill: parent
                                radius: Theme.radiusCard
                                color: cardWrap.isSelectedAsset
                                       ? "#1C2436"
                                       : (cardHover.hovered ? Theme.bgHover : Theme.bgElevated)
                                border.width: 1
                                border.color: cardWrap.isSelectedAsset ? Theme.accent : Theme.borderSubtle

                                HoverHandler { id: cardHover }

                                // Floating drag proxy for dropping onto Template Slots
                                Rectangle {
                                    id: dragProxy
                                    property string cutproAssetId: cardWrap.assetId
                                    parent: (cardMouseArea.drag.active && card.Window.contentItem)
                                            ? card.Window.contentItem
                                            : card
                                    visible: cardMouseArea.drag.active
                                    z: 999
                                    width: 156
                                    height: 28
                                    radius: Theme.radiusControl
                                    color: Theme.accentSubtle
                                    border.color: Theme.accent

                                    Drag.active: cardMouseArea.drag.active
                                    Drag.source: dragProxy
                                    Drag.hotSpot.x: 16
                                    Drag.hotSpot.y: 14
                                    Drag.keys: ["text/x-cutpro-asset-id"]

                                    RowLayout {
                                        anchors.fill: parent
                                        anchors.leftMargin: 8
                                        anchors.rightMargin: 8
                                        spacing: 6

                                        StudioIcon {
                                            name: "media"
                                            size: 13
                                            iconColor: Theme.accent
                                        }

                                        Text {
                                            Layout.fillWidth: true
                                            text: cardWrap.name
                                            color: Theme.textPrimary
                                            font.family: Theme.fontUi
                                            font.pixelSize: Theme.sizeSection
                                            font.weight: Font.DemiBold
                                            elide: Text.ElideMiddle
                                        }
                                    }
                                }

                                MouseArea {
                                    id: cardMouseArea
                                    anchors.fill: parent
                                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                                    drag.target: dragProxy
                                    onPressed: function(mouse) {
                                        panel.workspace.mediaBin.selectedAssetId = cardWrap.assetId
                                        if (mouse.button === Qt.LeftButton && card.Window.contentItem) {
                                            var pt = cardMouseArea.mapToItem(card.Window.contentItem, mouse.x, mouse.y)
                                            dragProxy.x = pt.x - 16
                                            dragProxy.y = pt.y - 14
                                        }
                                    }
                                    onClicked: function(mouse) {
                                        if (mouse.button === Qt.RightButton) {
                                            assetContextMenu.targetAssetId = cardWrap.assetId
                                            assetContextMenu.targetHasVideo = cardWrap.hasVideo
                                            assetContextMenu.targetProxyCode = cardWrap.proxyStatusCode
                                            assetContextMenu.popup()
                                        }
                                    }
                                    onDoubleClicked: function(mouse) {
                                        if (mouse.button === Qt.LeftButton) {
                                            panel.workspace.timeline.addAssetToTimeline(cardWrap.assetId, "", -1.0)
                                        }
                                    }
                                    onReleased: function(mouse) {
                                        void(mouse)
                                        if (dragProxy.Drag.active) {
                                            dragProxy.Drag.drop()
                                        }
                                        dragProxy.x = 0
                                        dragProxy.y = 0
                                    }
                                    onCanceled: {
                                        dragProxy.x = 0
                                        dragProxy.y = 0
                                    }
                                }

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.margins: 6
                                    spacing: 8

                                    // 16:9 Thumbnail + Corner Monospace Duration Pill
                                    Rectangle {
                                        Layout.preferredWidth: 92
                                        Layout.preferredHeight: 54
                                        radius: 5
                                        color: Theme.bgCanvas
                                        border.color: Theme.borderSubtle
                                        clip: true

                                        Image {
                                            anchors.fill: parent
                                            source: cardWrap.thumbnailUrl
                                            fillMode: Image.PreserveAspectCrop
                                            asynchronous: true
                                            visible: cardWrap.thumbnailUrl.length > 0
                                        }

                                        StudioIcon {
                                            anchors.centerIn: parent
                                            visible: cardWrap.thumbnailUrl.length === 0
                                            name: cardWrap.hasVideo ? "media" : "volume"
                                            size: 18
                                            iconColor: Theme.textMuted
                                        }

                                        Rectangle {
                                            anchors.right: parent.right
                                            anchors.bottom: parent.bottom
                                            anchors.margins: 3
                                            radius: 3
                                            color: "#D90B0D11"
                                            implicitWidth: durTxt.implicitWidth + 8
                                            implicitHeight: 15

                                            Text {
                                                id: durTxt
                                                anchors.centerIn: parent
                                                text: cardWrap.durationText
                                                color: Theme.textPrimary
                                                font.family: Theme.fontMono
                                                font.pixelSize: Theme.sizeMicro
                                            }
                                        }
                                    }

                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        Layout.fillHeight: true
                                        spacing: 3

                                        Text {
                                            Layout.fillWidth: true
                                            text: cardWrap.name
                                            color: Theme.textPrimary
                                            font.family: Theme.fontUi
                                            font.pixelSize: Theme.sizeBody
                                            font.weight: Font.Medium
                                            elide: Text.ElideMiddle
                                        }

                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 5

                                            Text {
                                                text: cardWrap.resolutionText
                                                color: Theme.textSecondary
                                                font.family: Theme.fontMono
                                                font.pixelSize: Theme.sizeMicro
                                            }

                                            StudioBadge {
                                                visible: cardWrap.isVfr
                                                text: "VFR"
                                                pillColor: Theme.warningSubtle
                                                pillBorder: "#78350F"
                                                labelColor: "#FCD34D"
                                            }

                                            StudioBadge {
                                                visible: cardWrap.proxyStatusCode === 3
                                                text: "Proxy"
                                                pillColor: Theme.tealSubtle
                                                pillBorder: "#115E59"
                                                labelColor: "#5EEAD4"
                                            }

                                            StudioBadge {
                                                visible: cardWrap.proxyStatusCode === 1 || cardWrap.proxyStatusCode === 2
                                                text: cardWrap.proxyStatusText
                                                pillColor: Theme.warningSubtle
                                                pillBorder: "#78350F"
                                                labelColor: "#FDE68A"
                                            }
                                        }
                                    }

                                    // Clean Hover Action Cluster (`•••` Menu + `+` Add to Timeline)
                                    RowLayout {
                                        spacing: 3
                                        opacity: (cardHover.hovered || cardWrap.isSelectedAsset) ? 1.0 : 0.0
                                        Behavior on opacity { NumberAnimation { duration: 100 } }

                                        StudioIconButton {
                                            iconName: "play"
                                            buttonSize: 24
                                            iconSize: 12
                                            tooltipText: "Open in the source monitor, to choose the part you need"
                                            onClicked: {
                                                panel.workspace.mediaBin.selectedAssetId = cardWrap.assetId
                                                panel.workspace.source.open(cardWrap.assetId)
                                            }
                                        }

                                        StudioIconButton {
                                            iconName: "more-horizontal"
                                            buttonSize: 24
                                            iconSize: 13
                                            tooltipText: "Proxy & Scene Detection Options"
                                            onClicked: {
                                                assetContextMenu.targetAssetId = cardWrap.assetId
                                                assetContextMenu.targetHasVideo = cardWrap.hasVideo
                                                assetContextMenu.targetProxyCode = cardWrap.proxyStatusCode
                                                assetContextMenu.popup()
                                            }
                                        }

                                        Rectangle {
                                            width: 24
                                            height: 24
                                            radius: 12
                                            color: addHover.hovered ? Theme.accentHover : Theme.accent

                                            HoverHandler { id: addHover }

                                            StudioIcon {
                                                anchors.centerIn: parent
                                                name: "plus"
                                                size: 13
                                                iconColor: "#FFFFFF"
                                                strokeWidth: 2.0
                                            }

                                            MouseArea {
                                                anchors.fill: parent
                                                cursorShape: Qt.PointingHandCursor
                                                onClicked: function(mouse) {
                                                    void(mouse)
                                                    panel.workspace.mediaBin.selectedAssetId = cardWrap.assetId
                                                    panel.workspace.timeline.addAssetToTimeline(cardWrap.assetId, "", -1.0)
                                                }
                                            }

                                            ToolTip.visible: addHover.hovered
                                            ToolTip.text: "Add to Timeline"
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // -----------------------------------------------------
            // RAIL 6: MUSIC, SOUND EFFECTS & RECORDING
            // -----------------------------------------------------
            AudioBrowser {
                anchors.fill: parent
                anchors.margins: Theme.sp12
                visible: panel.activeRail === 6
                workspace: panel.workspace
            }

            ImagePanel {
                anchors.fill: parent
                anchors.margins: Theme.sp12
                visible: panel.activeRail === 7
                workspace: panel.workspace
            }

            // -----------------------------------------------------
            // RAIL 1: TEXT & TITLES
            // -----------------------------------------------------
            TextPresetBrowser {
                anchors.fill: parent
                anchors.margins: Theme.sp12
                visible: panel.activeRail === 1
                workspace: panel.workspace
            }

            // -----------------------------------------------------
            // RAIL 2: STICKERS & ELEMENTS
            // -----------------------------------------------------
            ColumnLayout {
                anchors.fill: parent
                anchors.margins: Theme.sp12
                spacing: Theme.sp8
                visible: panel.activeRail === 2

                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        text: "STICKERS & ELEMENTS"
                        color: Theme.textSecondary
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.sizeSection
                        font.weight: Font.Bold
                        font.letterSpacing: 0.8
                        Layout.fillWidth: true
                    }

                    StudioButton {
                        controlHeight: 26
                        iconName: "folder"
                        iconSize: 13
                        text: "Import..."
                        tooltipText: "Import PNG, GIF, SVG, or Sprite Sheet Sticker"
                        onClicked: importStickerDialog.open()
                    }
                }

                StudioTextField {
                    id: stickerSearch
                    Layout.fillWidth: true
                    placeholderText: "Search stickers..."
                }

                StudioChips {
                    Layout.fillWidth: true
                    model: panel.withFavorites(panel.workspace.timeline.stickerCategories)
                    current: panel.stickerCategoryFilter
                    onSelected: function(name) { panel.stickerCategoryFilter = name }
                }

                // Scrollable 2-Column Creator Stickers & Elements Grid
                Flickable {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    contentWidth: width
                    contentHeight: stkGrid.implicitHeight
                    clip: true
                    ScrollBar.vertical: StudioScrollBar {}

                    GridLayout {
                        id: stkGrid
                        width: parent.width
                        columns: 2
                        rowSpacing: 8
                        columnSpacing: 8

                        Repeater {
                            model: panel.onlyFavorites(
                                       panel.stickerCategoryFilter === panel.favoritesName, "sticker",
                                       panel.workspace.timeline.queryBuiltInStickers(
                                           panel.stickerCategoryFilter === panel.favoritesName
                                               ? "All" : panel.stickerCategoryFilter,
                                           stickerSearch.text))

                            delegate: Rectangle {
                                id: stkCard
                                required property var modelData
                                readonly property string svgSrc: String(modelData.svgUrl || "")
                                readonly property bool isAnim: Boolean(modelData.animated)

                                Layout.fillWidth: true
                                height: 84
                                radius: Theme.radiusCard
                                color: stkHover.hovered ? Theme.bgHover : Theme.bgElevated
                                border.color: stkHover.hovered ? Theme.accentBorder : Theme.borderSubtle
                                border.width: 1

                                HoverHandler { id: stkHover }

                                ColumnLayout {
                                    anchors.fill: parent
                                    anchors.margins: 6
                                    spacing: 5

                                    Rectangle {
                                        Layout.fillWidth: true
                                        Layout.fillHeight: true
                                        radius: 5
                                        color: Theme.bgCanvas
                                        clip: true

                                        Image {
                                            anchors.fill: parent
                                            anchors.margins: 6
                                            visible: stkCard.svgSrc.length > 0
                                            source: stkCard.svgSrc
                                            fillMode: Image.PreserveAspectFit
                                            sourceSize.width: 160
                                            sourceSize.height: 96
                                            asynchronous: true
                                        }

                                        StudioIcon {
                                            anchors.centerIn: parent
                                            visible: stkCard.svgSrc.length === 0
                                            name: stkCard.isAnim ? "wand" : "sticker"
                                            size: 18
                                            iconColor: stkCard.isAnim ? Theme.teal : Theme.accent
                                        }

                                        StudioBadge {
                                            visible: stkCard.isAnim
                                            anchors.left: parent.left
                                            anchors.top: parent.top
                                            anchors.margins: 4
                                            text: "MOTION"
                                            pillColor: Theme.tealSubtle
                                            pillBorder: "#115E59"
                                            labelColor: "#5EEAD4"
                                        }

                                        Rectangle {
                                            anchors.right: parent.right
                                            anchors.bottom: parent.bottom
                                            anchors.margins: 4
                                            width: 18
                                            height: 18
                                            radius: 4
                                            color: stkHover.hovered ? Theme.accent : "#AA0B0D11"
                                            border.width: 1
                                            border.color: stkHover.hovered ? Theme.accentHover : "#44FFFFFF"

                                            StudioIcon {
                                                anchors.centerIn: parent
                                                name: "plus"
                                                size: 11
                                                iconColor: "#FFFFFF"
                                            }
                                        }
                                    }

                                    Text {
                                        Layout.fillWidth: true
                                        text: String(stkCard.modelData.name)
                                        color: Theme.textPrimary
                                        font.family: Theme.fontUi
                                        font.pixelSize: Theme.sizeSection
                                        font.weight: Font.Medium
                                        elide: Text.ElideRight
                                    }
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: function(mouse) {
                                        void(mouse)
                                        panel.workspace.timeline.addStickerClip(
                                            String(stkCard.modelData.id), -1.0, 3.0)
                                    }
                                }

                                FavoriteButton {
                                    anchors.right: parent.right
                                    anchors.top: parent.top
                                    anchors.margins: 9
                                    favorites: panel.workspace.favorites
                                    kind: "sticker"
                                    itemId: String(stkCard.modelData.id)
                                    cardHovered: stkHover.hovered
                                }
                            }
                        }
                    }
                }
            }

            // -----------------------------------------------------
            // RAIL 3: EFFECTS (FILTERS | VIDEO FX | TRANSITIONS)
            // -----------------------------------------------------
            ColumnLayout {
                anchors.fill: parent
                anchors.margins: Theme.sp12
                spacing: Theme.sp8
                visible: panel.activeRail === 3

                StudioSegmentedControl {
                    Layout.fillWidth: true
                    currentValue: panel.effectsSubTab
                    items: [
                        { label: "Filters",     value: 0, icon: "color-wheels" },
                        { label: "Video FX",    value: 1, icon: "effects" },
                        { label: "Transitions", value: 2, icon: "transition" }
                    ]
                    onSelected: function(val) { panel.effectsSubTab = val }
                }

                // Search bar for Filters / Video FX / Transitions
                Rectangle {
                    Layout.fillWidth: true
                    height: 28
                    radius: Theme.radiusControl
                    color: Theme.bgRecessed
                    border.color: fxSearchInput.activeFocus ? Theme.borderFocus : Theme.borderSubtle
                    border.width: 1

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 8
                        anchors.rightMargin: 6
                        spacing: 6

                        StudioIcon { name: "search"; size: 13; iconColor: Theme.textMuted }

                        TextInput {
                            id: fxSearchInput
                            Layout.fillWidth: true
                            color: Theme.textPrimary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.sizeBody
                            selectByMouse: true
                            clip: true
                            onTextChanged: {
                                panel.effectsSearchQuery = text
                                panel.workspace.vfx.videoFxSearchQuery = text
                                panel.workspace.transitionPresets.searchQuery = text
                            }

                            Text {
                                visible: fxSearchInput.text.length === 0
                                text: panel.effectsSubTab === 0
                                      ? "Search color filters..."
                                      : (panel.effectsSubTab === 1
                                         ? "Search 30 procedural GPU effects..."
                                         : "Search transitions...")
                                color: Theme.textMuted
                                font.family: Theme.fontUi
                                font.pixelSize: Theme.sizeBody
                            }
                        }

                        StudioIconButton {
                            visible: fxSearchInput.text.length > 0
                            iconName: "close"
                            buttonSize: 18
                            iconSize: 11
                            onClicked: fxSearchInput.text = ""
                        }
                    }
                }

                // Active Filter Intensity Strip
                Rectangle {
                    visible: panel.effectsSubTab === 0 && panel.workspace.inspector.hasActiveFilter
                    Layout.fillWidth: true
                    implicitHeight: activeFltCol.implicitHeight + 14
                    radius: Theme.radiusCard
                    color: Theme.bgElevated
                    border.color: Theme.accentBorder

                    ColumnLayout {
                        id: activeFltCol
                        anchors.fill: parent
                        anchors.margins: 7
                        spacing: 4

                        RowLayout {
                            Layout.fillWidth: true
                            Text {
                                text: panel.workspace.inspector.activeFilterName
                                color: Theme.textPrimary
                                font.family: Theme.fontUi
                                font.pixelSize: Theme.sizeSection
                                font.weight: Font.DemiBold
                                Layout.fillWidth: true
                            }
                            StudioButton {
                                controlHeight: 20
                                fontPixelSize: Theme.sizeMicro
                                text: "Remove"
                                onClicked: panel.workspace.inspector.clearFilter()
                            }
                        }

                        StudioSlider {
                            label: "Intensity"
                            value: panel.workspace.inspector.filterIntensity * 100.0
                            minVal: 0.0
                            maxVal: 100.0
                            defaultValue: 100.0
                            decimals: 0
                            suffix: "%"
                            onEdited: function(v) { panel.workspace.inspector.filterIntensity = v / 100.0 }
                        }
                    }
                }

                StudioChips {
                    visible: panel.effectsSubTab === 0
                    Layout.fillWidth: true
                    model: panel.withFavorites(panel.workspace.timeline.filterCategories)
                    current: panel.filterCategory
                    onSelected: function(name) { panel.filterCategory = name }
                }

                // Sub-Tab 0: Filters on a sample picture. GridView only creates the cards in view.
                GridView {
                    id: filterGrid
                    visible: panel.effectsSubTab === 0
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    cellWidth: Math.floor(width / 2)
                    cellHeight: panel.previewCellHeight(cellWidth)
                    model: panel.onlyFavorites(
                               panel.filterCategory === panel.favoritesName, "filter",
                               panel.workspace.timeline.queryFilterPresets(
                                   panel.filterCategory === panel.favoritesName ? "All" : panel.filterCategory,
                                   panel.effectsSearchQuery))
                    ScrollBar.vertical: StudioScrollBar {}

                    Text {
                        anchors.centerIn: parent
                        visible: filterGrid.count === 0
                        text: panel.filterCategory === panel.favoritesName ? "Click the heart on a card to keep it here" : "No matching filters"
                        color: Theme.textMuted
                        font.family: Theme.fontUi
                        font.pixelSize: Theme.sizeBody
                    }

                    delegate: Item {
                        id: fltCell
                        required property var modelData
                        width: filterGrid.cellWidth
                        height: filterGrid.cellHeight

                        Rectangle {
                            id: fltCard
                            readonly property bool isCur:
                                panel.workspace.inspector.activeFilterId === String(fltCell.modelData.id)

                            anchors.fill: parent
                            anchors.rightMargin: 8
                            anchors.bottomMargin: 8
                            radius: Theme.radiusCard
                            color: fltCard.isCur ? Theme.accentSubtle : (fltHov.hovered ? Theme.bgHover : Theme.bgElevated)
                            border.width: fltCard.isCur ? 1.5 : 1
                            border.color: fltCard.isCur ? Theme.accent : Theme.borderSubtle

                            HoverHandler { id: fltHov }
                            ToolTip.visible: fltHov.hovered && !panel.workspace.inspector.isVisualClip
                            ToolTip.delay: 380
                            ToolTip.text: "Select a clip first"

                            ColumnLayout {
                                anchors.fill: parent
                                anchors.margins: 6
                                spacing: 5

                                LibraryPreview {
                                    Layout.fillWidth: true
                                    Layout.fillHeight: true
                                    kind: "filter"
                                    itemId: fltCell.modelData.id
                                }
                                RowLayout {
                                    Layout.fillWidth: true
                                    Text {
                                        text: String(fltCell.modelData.name)
                                        color: Theme.textPrimary
                                        font.family: Theme.fontUi
                                        font.pixelSize: Theme.sizeSection
                                        font.weight: fltCard.isCur ? Font.DemiBold : Font.Medium
                                        elide: Text.ElideRight
                                        Layout.fillWidth: true
                                    }
                                    StudioIcon {
                                        visible: fltCard.isCur
                                        name: "check"
                                        size: 12
                                        iconColor: Theme.accent
                                    }
                                }
                            }

                            MouseArea {
                                anchors.fill: parent
                                enabled: panel.workspace.inspector.isVisualClip
                                cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                                onClicked: function(mouse) {
                                    void(mouse)
                                    panel.workspace.inspector.applyFilterPreset(String(fltCell.modelData.id), 1.0)
                                }
                            }

                            FavoriteButton {
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.margins: 9
                                favorites: panel.workspace.favorites
                                kind: "filter"
                                itemId: String(fltCell.modelData.id)
                                cardHovered: fltHov.hovered
                            }
                        }
                    }
                }

                // Sub-Tab 1: Procedural GPU Video FX (Scrollable Category Pills + 2-Col Cards)
                ColumnLayout {
                    visible: panel.effectsSubTab === 1
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    spacing: 8

                    StudioChips {
                        Layout.fillWidth: true
                        model: panel.withFavorites(panel.workspace.vfx.videoFxCategories)
                        current: panel.vfxFavorites ? panel.favoritesName : panel.workspace.vfx.videoFxCategoryFilter
                        onSelected: function(name) {
                            panel.vfxFavorites = name === panel.favoritesName
                            panel.workspace.vfx.videoFxCategoryFilter = panel.vfxFavorites ? "All" : name
                        }
                    }

                    // Active Clip Stack Summary Strip
                    Rectangle {
                        visible: panel.workspace.vfx.activeClipVideoFxCount > 0
                        Layout.fillWidth: true
                        height: 26
                        radius: Theme.radiusControl
                        color: Theme.bgElevated
                        border.color: Theme.accentBorder
                        border.width: 1

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 8
                            anchors.rightMargin: 8
                            spacing: 6

                            StudioIcon {
                                name: "effects"
                                size: 12
                                iconColor: Theme.accent
                            }

                            Text {
                                Layout.fillWidth: true
                                text: panel.workspace.vfx.activeClipVideoFxCount +
                                      " Video FX stacked on clip"
                                color: Theme.textPrimary
                                font.family: Theme.fontUi
                                font.pixelSize: Theme.sizeSection
                                elide: Text.ElideRight
                            }

                            Text {
                                text: "Inspector -> FX"
                                color: Theme.textMuted
                                font.family: Theme.fontMono
                                font.pixelSize: Theme.sizeMicro
                            }
                        }
                    }

                    // 2-Column Procedural GPU Video FX Card Grid
                    Flickable {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        contentWidth: width
                        contentHeight: vfxGrid.implicitHeight
                        clip: true
                        ScrollBar.vertical: StudioScrollBar {}

                        GridLayout {
                            id: vfxGrid
                            width: parent.width
                            columns: 2
                            rowSpacing: 8
                            columnSpacing: 8

                            Repeater {
                                id: vfxCards
                                model: panel.onlyFavorites(panel.vfxFavorites, "effect", panel.workspace.vfx.filteredVideoFx)

                                delegate: Rectangle {
                                    id: vfxCard
                                    required property var modelData
                                    readonly property bool canAdd: panel.workspace.vfx.canApplyVideoFx

                                    Layout.fillWidth: true
                                    implicitHeight: panel.previewCellHeight(vfxGrid.width / 2) - 8
                                    radius: Theme.radiusCard
                                    color: vfxHov.hovered && vfxCard.canAdd ? Theme.bgHover : Theme.bgElevated
                                    border.width: 1
                                    border.color: vfxHov.hovered && vfxCard.canAdd
                                                  ? Theme.accentBorder
                                                  : Theme.borderSubtle

                                    HoverHandler { id: vfxHov }

                                    ColumnLayout {
                                        anchors.fill: parent
                                        anchors.margins: 6
                                        spacing: 5

                                        LibraryPreview {
                                            Layout.fillWidth: true
                                            Layout.fillHeight: true
                                            kind: "effect"
                                            itemId: vfxCard.modelData.id
                                            playing: vfxHov.hovered

                                            // Subtle `HOT` pill on Trending picks (zero emojis!)
                                            Rectangle {
                                                visible: Boolean(vfxCard.modelData.isTrending)
                                                anchors.left: parent.left
                                                anchors.top: parent.top
                                                anchors.margins: 4
                                                height: 14
                                                width: hotLbl.implicitWidth + 8
                                                radius: 3
                                                color: "#B80B0D11"
                                                border.width: 1
                                                border.color: "#66F59E0B"

                                                Text {
                                                    id: hotLbl
                                                    anchors.centerIn: parent
                                                    text: "HOT"
                                                    color: "#FCD34D"
                                                    font.family: Theme.fontMono
                                                    font.pixelSize: 8
                                                    font.weight: Font.Bold
                                                }
                                            }

                                            // 1-Click `+` Badge on Hover
                                            Rectangle {
                                                visible: vfxCard.canAdd
                                                anchors.right: parent.right
                                                anchors.bottom: parent.bottom
                                                anchors.margins: 4
                                                width: 18
                                                height: 18
                                                radius: 4
                                                color: vfxHov.hovered ? Theme.accent : "#AA0B0D11"
                                                border.width: 1
                                                border.color: vfxHov.hovered ? Theme.accentHover : "#44FFFFFF"

                                                StudioIcon {
                                                    anchors.centerIn: parent
                                                    name: "plus"
                                                    size: 11
                                                    iconColor: "#FFFFFF"
                                                }
                                            }
                                        }

                                        Text {
                                            Layout.fillWidth: true
                                            text: String(vfxCard.modelData.name)
                                            color: vfxCard.canAdd ? Theme.textPrimary : Theme.textMuted
                                            font.family: Theme.fontUi
                                            font.pixelSize: Theme.sizeSection
                                            font.weight: Font.Medium
                                            elide: Text.ElideRight
                                        }
                                    }

                                    MouseArea {
                                        anchors.fill: parent
                                        enabled: vfxCard.canAdd
                                        cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                                        onClicked: function(mouse) {
                                            void(mouse)
                                            panel.workspace.vfx.addVideoFx(String(vfxCard.modelData.id))
                                        }
                                    }

                                    FavoriteButton {
                                        anchors.right: parent.right
                                        anchors.top: parent.top
                                        anchors.margins: 9
                                        favorites: panel.workspace.favorites
                                        kind: "effect"
                                        itemId: String(vfxCard.modelData.id)
                                        cardHovered: vfxHov.hovered
                                    }

                                    ToolTip.visible: vfxHov.hovered
                                    ToolTip.delay: 380
                                    ToolTip.text: vfxCard.canAdd
                                                  ? ("Add " + String(vfxCard.modelData.name) + " to selected clip / Adjustment Layer")
                                                  : "Select a timeline clip or Adjustment Layer first"
                                }
                            }
                        }
                    }
                }

                // Sub-Tab 2: Transition Browser (category chips, built-in + custom preset cards)
                ColumnLayout {
                    id: transBrowser
                    readonly property var presets: panel.workspace.transitionPresets

                    visible: panel.effectsSubTab === 2
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    spacing: 8

                    StudioChips {
                        Layout.fillWidth: true
                        model: panel.withFavorites(transBrowser.presets.categories)
                        current: panel.transitionFavorites ? panel.favoritesName : transBrowser.presets.categoryFilter
                        onSelected: function(name) {
                            panel.transitionFavorites = name === panel.favoritesName
                            transBrowser.presets.categoryFilter = panel.transitionFavorites ? "All" : name
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 6

                        Text {
                            Layout.fillWidth: true
                            text: transBrowser.presets.statusText.length > 0
                                  ? transBrowser.presets.statusText
                                  : (transGrid.count + " transitions")
                            textFormat: Text.PlainText
                            color: transBrowser.presets.statusIsError ? Theme.warning : Theme.textMuted
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.sizeMicro
                            elide: Text.ElideRight
                        }
                        StudioIconButton {
                            visible: transBrowser.presets.statusText.length > 0
                            iconName: "close"
                            buttonSize: 18
                            iconSize: 10
                            tooltipText: "Dismiss"
                            onClicked: transBrowser.presets.clearStatus()
                        }
                        StudioButton {
                            controlHeight: 22
                            fontPixelSize: Theme.sizeMicro
                            text: "Import .cptran..."
                            onClicked: importTransitionDialog.open()
                        }
                    }

                    // GridView only creates the cards in view
                    GridView {
                        id: transGrid
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        cellWidth: Math.floor(width / 2)
                        cellHeight: panel.previewCellHeight(cellWidth)
                        model: panel.onlyFavorites(panel.transitionFavorites, "transition", transBrowser.presets.transitions)
                        ScrollBar.vertical: StudioScrollBar {}

                        Text {
                            anchors.centerIn: parent
                            visible: transGrid.count === 0
                            text: panel.transitionFavorites ? "Click the heart on a card to keep it here" : "No matching transitions"
                            color: Theme.textMuted
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.sizeBody
                        }

                        delegate: Item {
                            id: trCell
                            required property var modelData
                            width: transGrid.cellWidth
                            height: transGrid.cellHeight

                            Rectangle {
                                id: trCard
                                readonly property bool canApplyTr:
                                    panel.workspace.timeline.selectedClipId.length > 0 ||
                                    panel.workspace.timeline.selectedTransitionId.length > 0

                                anchors.fill: parent
                                anchors.rightMargin: 8
                                anchors.bottomMargin: 8
                                radius: Theme.radiusCard
                                color: trHov.hovered && canApplyTr ? Theme.bgHover : Theme.bgElevated
                                border.color: trHov.hovered && canApplyTr ? Theme.borderStrong : Theme.borderSubtle
                                border.width: 1

                                HoverHandler { id: trHov }

                                MouseArea {
                                    anchors.fill: parent
                                    enabled: trCard.canApplyTr
                                    cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                                    onClicked: function(mouse) {
                                        void(mouse)
                                        transBrowser.presets.applyTransition(String(trCell.modelData.id))
                                    }
                                }

                                ColumnLayout {
                                    anchors.fill: parent
                                    anchors.margins: 6
                                    spacing: 5

                                    LibraryPreview {
                                        Layout.fillWidth: true
                                        Layout.fillHeight: true
                                        kind: "transition"
                                        itemId: trCell.modelData.previewId
                                        playing: trHov.hovered
                                        frameMs: 80

                                        Text {
                                            anchors.right: parent.right
                                            anchors.bottom: parent.bottom
                                            anchors.margins: 4
                                            text: Number(trCell.modelData.defaultDurationSec).toFixed(1) + "s"
                                            color: "#FFFFFF"
                                            style: Text.Outline
                                            styleColor: "#A0000000"
                                            font.family: Theme.fontMono
                                            font.pixelSize: 9
                                        }

                                        FavoriteButton {
                                            anchors.left: parent.left
                                            anchors.top: parent.top
                                            anchors.margins: 3
                                            favorites: panel.workspace.favorites
                                            kind: "transition"
                                            itemId: String(trCell.modelData.id)
                                            cardHovered: trHov.hovered
                                        }

                                        Row {
                                            visible: trCell.modelData.isPreset && trHov.hovered
                                            anchors.right: parent.right
                                            anchors.top: parent.top
                                            anchors.margins: 2
                                            spacing: 2

                                            StudioIconButton {
                                                iconName: "export"
                                                buttonSize: 18
                                                iconSize: 10
                                                tooltipText: "Export .cptran..."
                                                onClicked: {
                                                    exportTransitionDialog.presetId = trCell.modelData.id
                                                    exportTransitionDialog.open()
                                                }
                                            }
                                            StudioIconButton {
                                                iconName: "trash"
                                                buttonSize: 18
                                                iconSize: 10
                                                tooltipText: "Delete preset"
                                                onClicked: {
                                                    confirmDeleteTransitionPopup.presetId = trCell.modelData.id
                                                    confirmDeleteTransitionPopup.presetName = trCell.modelData.name
                                                    confirmDeleteTransitionPopup.open()
                                                }
                                            }
                                        }
                                    }

                                    Text {
                                        Layout.fillWidth: true
                                        text: String(trCell.modelData.name)
                                        textFormat: Text.PlainText
                                        color: trCard.canApplyTr ? Theme.textPrimary : Theme.textMuted
                                        font.family: Theme.fontUi
                                        font.pixelSize: Theme.sizeSection
                                        elide: Text.ElideRight
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // -----------------------------------------------------
            // RAIL 4: CAPTIONS, TRANSCRIPT, TRANSLATION & SPEECH
            // -----------------------------------------------------
            CaptionsPanel {
                anchors.fill: parent
                anchors.margins: Theme.sp12
                visible: panel.activeRail === 4
                workspace: panel.workspace
            }

            // -----------------------------------------------------
            // RAIL 5: TEMPLATES & THEIR OPEN PLACES
            // -----------------------------------------------------
            TemplateBrowser {
                anchors.fill: parent
                anchors.margins: Theme.sp12
                visible: panel.activeRail === 5
                workspace: panel.workspace
                onSaveRequested: panel.requestOpenSaveTemplateDialog()
                onMediaRequested: importMediaDialog.open()
            }

            // -----------------------------------------------------
            // RAIL 8: STOCK VIDEOS & PICTURES
            // -----------------------------------------------------
            StockBrowser {
                anchors.fill: parent
                anchors.margins: Theme.sp12
                visible: panel.activeRail === 8
                workspace: panel.workspace
            }
        }
    }
}
