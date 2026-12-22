import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

Rectangle {
    id: panel
    required property var workspace
    signal requestOpenSaveTemplateDialog()

    // 0 = Media, 1 = Templates, 2 = Captions, 3 = Transitions, 4 = Filters
    property int activeTab: 0

    color: "#11141B"
    border.color: "#222736"
    border.width: 1

    FileDialog {
        id: importMediaDialog
        title: "Import Media Files"
        fileMode: FileDialog.OpenFiles
        nameFilters: [
            "Media Files (*.mp4 *.mov *.mkv *.avi *.webm *.m4v *.wav *.mp3 *.m4a *.aac *.flac)",
            "All Files (*)"
        ]
        onAccepted: panel.workspace.mediaBin.importUrls(selectedFiles)
    }

    FileDialog {
        id: importStickerDialog
        title: "Import Custom Sticker (PNG / GIF / SVG / JPEG)"
        fileMode: FileDialog.OpenFile
        nameFilters: [
            "Stickers & Images (*.png *.gif *.svg *.jpg *.jpeg *.bmp *.ico *.json)",
            "All Files (*)"
        ]
        onAccepted: panel.workspace.timeline.addStickerFromUrl(selectedFile, -1.0, 3.0)
    }

    FileDialog {
        id: importTemplateDialog
        title: "Import CutPro Template (.cptpl)"
        fileMode: FileDialog.OpenFile
        nameFilters: ["CutPro Template (*.cptpl)", "All Files (*)"]
        onAccepted: panel.workspace.templates.importTemplateUrl(selectedFile)
    }

    FileDialog {
        id: browseWhisperModelDialog
        title: "Select Local Whisper GGML Model (.bin)"
        fileMode: FileDialog.OpenFile
        nameFilters: ["Whisper GGML Models (*.bin)", "All Files (*)"]
        onAccepted: panel.workspace.captions.setCustomModelFileUrl(selectedFile)
    }

    FileDialog {
        id: importSubtitlesDialog
        title: "Import Subtitles (.srt / .vtt)"
        fileMode: FileDialog.OpenFile
        nameFilters: ["Subtitles (*.srt *.vtt)", "All Files (*)"]
        onAccepted: panel.workspace.captions.importSubtitlesUrl(selectedFile)
    }

    FileDialog {
        id: exportSrtDialog
        title: "Export SubRip Subtitles (.srt)"
        fileMode: FileDialog.SaveFile
        nameFilters: ["SubRip Subtitles (*.srt)"]
        onAccepted: panel.workspace.captions.exportSubtitlesUrl(selectedFile)
    }

    FileDialog {
        id: exportVttDialog
        title: "Export WebVTT Subtitles (.vtt)"
        fileMode: FileDialog.SaveFile
        nameFilters: ["WebVTT Subtitles (*.vtt)"]
        onAccepted: panel.workspace.captions.exportSubtitlesUrl(selectedFile)
    }

    Popup {
        id: confirmApplyTemplatePopup
        property string pendingTemplateId: ""
        property string pendingTemplateName: ""

        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        width: 390
        padding: 16

        background: Rectangle {
            radius: 8
            color: "#161B26"
            border.color: "#3B4259"
        }

        contentItem: ColumnLayout {
            spacing: 10

            Text {
                text: "Apply Template '" + confirmApplyTemplatePopup.pendingTemplateName + "'?"
                color: "#F9FAFB"
                font.pixelSize: 14
                font.weight: Font.Bold
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
            }

            Text {
                text: "Your current project has unsaved changes. Applying a template will start a fresh project from this template."
                color: "#D1D5DB"
                font.pixelSize: 11
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Item { Layout.fillWidth: true }

                Button {
                    text: "Cancel"
                    onClicked: confirmApplyTemplatePopup.close()
                }

                Button {
                    text: "Replace & Apply"
                    onClicked: {
                        panel.workspace.templates.applyTemplate(confirmApplyTemplatePopup.pendingTemplateId)
                        confirmApplyTemplatePopup.close()
                    }
                    background: Rectangle {
                        radius: 5
                        color: parent.hovered ? "#4F46E5" : "#4338CA"
                    }
                    contentItem: Text {
                        leftPadding: 10
                        rightPadding: 10
                        text: parent.text
                        color: "#FFFFFF"
                        font.pixelSize: 11
                        font.weight: Font.Bold
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }
        }
    }

    DropArea {
        anchors.fill: parent
        onDropped: function(drop) {
            if (drop.hasUrls) {
                panel.activeTab = 0
                panel.workspace.mediaBin.importUrls(drop.urls)
            }
        }
    }

    component PanelTabBtn: Button {
        id: tabBtn
        required property int tabIndex
        Layout.fillWidth: true
        implicitHeight: 28
        onClicked: panel.activeTab = tabBtn.tabIndex
        background: Rectangle {
            radius: 5
            color: panel.activeTab === tabBtn.tabIndex ? "#2563EB" : (tabBtn.hovered ? "#1E2434" : "#151924")
            border.color: panel.activeTab === tabBtn.tabIndex ? "#60A5FA" : "#283044"
        }
        contentItem: Text {
            text: tabBtn.text
            color: panel.activeTab === tabBtn.tabIndex ? "#FFFFFF" : "#9CA3AF"
            font.pixelSize: 10
            font.weight: panel.activeTab === tabBtn.tabIndex ? Font.Bold : Font.Medium
            elide: Text.ElideRight
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 10
        spacing: 8

        // Top 5-Tab Studio Switcher: Media | Templates | Captions | Transitions | Filters
        RowLayout {
            Layout.fillWidth: true
            spacing: 3

            PanelTabBtn { tabIndex: 0; text: "Media (" + panel.workspace.mediaBin.count + ")" }
            PanelTabBtn {
                tabIndex: 1
                text: panel.workspace.templates.unfilledSlotCount > 0
                      ? ("Templates (" + panel.workspace.templates.unfilledSlotCount + ")")
                      : "Templates"
            }
            PanelTabBtn {
                tabIndex: 2
                text: panel.workspace.captions.cueCount > 0
                      ? ("Captions (" + panel.workspace.captions.cueCount + ")")
                      : "Captions"
            }
            PanelTabBtn { tabIndex: 3; text: "Transitions" }
            PanelTabBtn { tabIndex: 4; text: "Filters" }
        }

        // =========================================================
        // TAB 0: MEDIA BIN + TITLES & STICKERS
        // =========================================================
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 8
            visible: panel.activeTab === 0

            RowLayout {
                Layout.fillWidth: true
                spacing: 6

                Button {
                    Layout.fillWidth: true
                    implicitHeight: 30
                    text: panel.workspace.mediaBin.busyImporting ? "Importing..." : "+ Import Media"
                    onClicked: importMediaDialog.open()
                    background: Rectangle {
                        radius: 6
                        color: parent.down ? "#1E3A8A" : (parent.hovered ? "#1F2E52" : "#19233C")
                        border.color: "#2F477A"
                    }
                    contentItem: Text {
                        text: parent.text
                        color: "#93C5FD"
                        font.pixelSize: 12
                        font.weight: Font.DemiBold
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }

                CheckBox {
                    id: autoProxyChk
                    checked: panel.workspace.mediaBin.autoGenerateProxies
                    onToggled: panel.workspace.mediaBin.autoGenerateProxies = checked
                    indicator: Rectangle {
                        implicitWidth: 14
                        implicitHeight: 14
                        y: parent.height / 2 - height / 2
                        radius: 3
                        color: autoProxyChk.checked ? "#2563EB" : "#1A1E29"
                        border.color: autoProxyChk.checked ? "#60A5FA" : "#3B4256"
                    }
                    contentItem: Text {
                        leftPadding: autoProxyChk.indicator.width + 5
                        text: "Auto Proxy"
                        color: "#9CA3AF"
                        font.pixelSize: 11
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }

            // Creative Titles & Stickers Quick Strip
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 66
                radius: 6
                color: "#151924"
                border.color: "#252C3E"

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 6
                    spacing: 5

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 5

                        Text {
                            text: "TITLES & STICKERS"
                            color: "#9CA3AF"
                            font.pixelSize: 9
                            font.weight: Font.Bold
                            Layout.fillWidth: true
                        }

                        Button {
                            text: "+ Title"
                            implicitHeight: 22
                            implicitWidth: 58
                            onClicked: panel.workspace.timeline.addTextClip("Title Text", -1.0, 3.0)
                            background: Rectangle {
                                radius: 4
                                color: parent.hovered ? "#7E22CE" : "#6B21A8"
                            }
                            contentItem: Text {
                                text: parent.text
                                color: "#FFFFFF"
                                font.pixelSize: 10
                                font.weight: Font.Bold
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                        }

                        Button {
                            text: "+ File..."
                            implicitHeight: 22
                            implicitWidth: 58
                            onClicked: importStickerDialog.open()
                            background: Rectangle {
                                radius: 4
                                color: parent.hovered ? "#2B3348" : "#1F2536"
                                border.color: "#38415C"
                            }
                            contentItem: Text {
                                text: parent.text
                                color: "#E5E7EB"
                                font.pixelSize: 10
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 4

                        Repeater {
                            model: panel.workspace.timeline.builtInStickers

                            delegate: Button {
                                id: stkBtn
                                required property var modelData
                                Layout.fillWidth: true
                                implicitHeight: 22
                                text: (modelData.animated ? "✦ " : "") + modelData.name.split(" ")[0]
                                onClicked: panel.workspace.timeline.addStickerClip(modelData.id, -1.0, 3.0)
                                background: Rectangle {
                                    radius: 4
                                    color: stkBtn.hovered ? "#3A2618" : "#261B14"
                                    border.color: "#9A3412"
                                }
                                contentItem: Text {
                                    text: stkBtn.text
                                    color: "#FDBA74"
                                    font.pixelSize: 10
                                    elide: Text.ElideRight
                                    horizontalAlignment: Text.AlignHCenter
                                    verticalAlignment: Text.AlignVCenter
                                }
                            }
                        }
                    }
                }
            }

            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true

                Text {
                    anchors.centerIn: parent
                    width: parent.width - 24
                    visible: panel.workspace.mediaBin.count === 0
                    text: "Drop video or audio files here\nor click '+ Import Media'"
                    color: "#6B7280"
                    font.pixelSize: 12
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                }

                ListView {
                    id: assetList
                    anchors.fill: parent
                    clip: true
                    spacing: 6
                    model: panel.workspace.mediaBin

                    delegate: Rectangle {
                        id: card
                        required property string assetId
                        required property string name
                        required property string durationText
                        required property string resolutionText
                        required property bool isVfr
                        required property bool hasVideo
                        required property string thumbnailUrl
                        required property string proxyStatusText
                        required property int proxyStatusCode

                        readonly property bool isSelectedAsset: panel.workspace.mediaBin.selectedAssetId === card.assetId

                        width: assetList.width
                        height: 76
                        radius: 6
                        color: isSelectedAsset ? "#1C2438" : (cardHover.hovered ? "#1B202C" : "#161A24")
                        border.color: isSelectedAsset ? "#60A5FA" : "#272D3D"
                        border.width: isSelectedAsset ? 2 : 1

                        HoverHandler { id: cardHover }

                        MouseArea {
                            anchors.fill: parent
                            onClicked: panel.workspace.mediaBin.selectedAssetId = card.assetId
                        }

                        // Floating scene-wide drag proxy for dropping onto Template Slots or Timeline SLOT clips
                        Rectangle {
                            id: dragProxy
                            property string cutproAssetId: card.assetId
                            parent: (assetDragArea.drag.active && card.Window.contentItem)
                                    ? card.Window.contentItem
                                    : card
                            visible: assetDragArea.drag.active
                            z: 999
                            width: 148
                            height: 26
                            radius: 5
                            color: "#E61E3A8A"
                            border.color: "#93C5FD"

                            Drag.active: assetDragArea.drag.active
                            Drag.source: dragProxy
                            Drag.hotSpot.x: 16
                            Drag.hotSpot.y: 13
                            Drag.keys: ["text/x-cutpro-asset-id"]

                            Text {
                                anchors.centerIn: parent
                                width: parent.width - 12
                                text: "🎬 " + card.name
                                color: "#FFFFFF"
                                font.pixelSize: 10
                                font.weight: Font.Bold
                                elide: Text.ElideMiddle
                                horizontalAlignment: Text.AlignHCenter
                            }
                        }

                        RowLayout {
                            anchors.fill: parent
                            anchors.margins: 6
                            spacing: 8

                            Rectangle {
                                Layout.preferredWidth: 90
                                Layout.preferredHeight: 60
                                radius: 4
                                color: "#0B0D12"
                                border.color: "#252B3B"
                                clip: true

                                Image {
                                    anchors.fill: parent
                                    source: card.thumbnailUrl
                                    fillMode: Image.PreserveAspectCrop
                                    asynchronous: true
                                    visible: card.thumbnailUrl.length > 0
                                }

                                Text {
                                    anchors.centerIn: parent
                                    visible: card.thumbnailUrl.length === 0
                                    text: card.hasVideo ? "VIDEO" : "AUDIO"
                                    color: "#4B5563"
                                    font.pixelSize: 10
                                    font.weight: Font.Bold
                                }

                                Rectangle {
                                    anchors.right: parent.right
                                    anchors.bottom: parent.bottom
                                    anchors.margins: 3
                                    radius: 3
                                    color: "#CC090B10"
                                    width: durTxt.implicitWidth + 8
                                    height: 15

                                    Text {
                                        id: durTxt
                                        anchors.centerIn: parent
                                        text: card.durationText
                                        color: "#E5E7EB"
                                        font.pixelSize: 10
                                    }
                                }
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                spacing: 3

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 4

                                    Text {
                                        Layout.fillWidth: true
                                        text: card.name
                                        color: "#F3F4F6"
                                        font.pixelSize: 12
                                        font.weight: Font.Medium
                                        elide: Text.ElideMiddle
                                    }

                                    // Drag handle pill for dragging media onto Template Slots / Timeline SLOT clips
                                    Rectangle {
                                        implicitWidth: 38
                                        implicitHeight: 16
                                        radius: 3
                                        color: assetDragArea.containsMouse || assetDragArea.pressed ? "#312E81" : "#1E2436"
                                        border.color: "#4F46E5"

                                        Text {
                                            anchors.centerIn: parent
                                            text: "⠿ Slot"
                                            color: "#C7D2FE"
                                            font.pixelSize: 9
                                            font.weight: Font.Bold
                                        }

                                        MouseArea {
                                            id: assetDragArea
                                            anchors.fill: parent
                                            hoverEnabled: true
                                            cursorShape: pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor
                                            drag.target: dragProxy

                                            onPressed: function(mouse) {
                                                panel.workspace.mediaBin.selectedAssetId = card.assetId
                                                if (card.Window.contentItem) {
                                                    var scenePt = assetDragArea.mapToItem(
                                                        card.Window.contentItem, mouse.x, mouse.y)
                                                    dragProxy.x = scenePt.x - 16
                                                    dragProxy.y = scenePt.y - 13
                                                }
                                            }
                                            onReleased: {
                                                dragProxy.Drag.drop()
                                                dragProxy.x = 0
                                                dragProxy.y = 0
                                            }
                                            onCanceled: {
                                                dragProxy.x = 0
                                                dragProxy.y = 0
                                            }
                                        }
                                    }
                                }

                                RowLayout {
                                    spacing: 5
                                    Text {
                                        text: card.resolutionText
                                        color: "#9CA3AF"
                                        font.pixelSize: 10
                                    }

                                    Rectangle {
                                        visible: card.isVfr
                                        radius: 3
                                        color: "#422006"
                                        border.color: "#D97706"
                                        implicitWidth: 28
                                        implicitHeight: 14

                                        Text {
                                            anchors.centerIn: parent
                                            text: "VFR"
                                            color: "#FBBF24"
                                            font.pixelSize: 9
                                            font.weight: Font.Bold
                                        }
                                    }
                                }

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 5

                                    Rectangle {
                                        radius: 3
                                        color: card.proxyStatusCode === 3 ? "#0F3528" :
                                               (card.proxyStatusCode === 1 || card.proxyStatusCode === 2 ? "#3B280C" : "#1F2433")
                                        implicitWidth: proxyLbl.implicitWidth + 8
                                        implicitHeight: 16

                                        Text {
                                            id: proxyLbl
                                            anchors.centerIn: parent
                                            text: card.proxyStatusText
                                            color: card.proxyStatusCode === 3 ? "#6EE7B7" :
                                                   (card.proxyStatusCode === 1 || card.proxyStatusCode === 2 ? "#FCD34D" : "#9CA3AF")
                                            font.pixelSize: 9
                                        }
                                    }

                                    Item { Layout.fillWidth: true }

                                    Button {
                                        visible: card.hasVideo && card.proxyStatusCode !== 3
                                        implicitHeight: 20
                                        implicitWidth: 46
                                        text: (card.proxyStatusCode === 1 || card.proxyStatusCode === 2) ? "Stop" : "Proxy"
                                        onClicked: {
                                            if (card.proxyStatusCode === 1 || card.proxyStatusCode === 2) {
                                                panel.workspace.mediaBin.cancelProxy(card.assetId)
                                            } else {
                                                panel.workspace.mediaBin.generateProxy(card.assetId)
                                            }
                                        }
                                        background: Rectangle {
                                            radius: 4
                                            color: parent.hovered ? "#2A3144" : "#202636"
                                            border.color: "#363F57"
                                        }
                                        contentItem: Text {
                                            text: parent.text
                                            color: "#D1D5DB"
                                            font.pixelSize: 10
                                            horizontalAlignment: Text.AlignHCenter
                                            verticalAlignment: Text.AlignVCenter
                                        }
                                    }

                                    Button {
                                        implicitHeight: 20
                                        implicitWidth: 46
                                        text: "+ Add"
                                        onClicked: {
                                            panel.workspace.mediaBin.selectedAssetId = card.assetId
                                            panel.workspace.timeline.addAssetToTimeline(card.assetId, "", -1.0)
                                        }
                                        background: Rectangle {
                                            radius: 4
                                            color: parent.hovered ? "#2563EB" : "#1D4ED8"
                                        }
                                        contentItem: Text {
                                            text: parent.text
                                            color: "#FFFFFF"
                                            font.pixelSize: 10
                                            font.weight: Font.DemiBold
                                            horizontalAlignment: Text.AlignHCenter
                                            verticalAlignment: Text.AlignVCenter
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        // =========================================================
        // TAB 1: REUSABLE PROJECT TEMPLATES & PLACEHOLDER SLOTS
        // =========================================================
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 8
            visible: panel.activeTab === 1

            RowLayout {
                Layout.fillWidth: true
                spacing: 6

                Button {
                    Layout.fillWidth: true
                    implicitHeight: 28
                    text: "+ Import .cptpl"
                    onClicked: importTemplateDialog.open()
                    background: Rectangle {
                        radius: 5
                        color: parent.hovered ? "#232B3E" : "#181E2C"
                        border.color: "#34405A"
                    }
                    contentItem: Text {
                        text: parent.text
                        color: "#E5E7EB"
                        font.pixelSize: 11
                        font.weight: Font.Medium
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }

                Button {
                    Layout.fillWidth: true
                    implicitHeight: 28
                    text: "Save as Template..."
                    onClicked: panel.requestOpenSaveTemplateDialog()
                    background: Rectangle {
                        radius: 5
                        color: parent.hovered ? "#4338CA" : "#312E81"
                        border.color: "#6366F1"
                    }
                    contentItem: Text {
                        text: parent.text
                        color: "#E0E7FF"
                        font.pixelSize: 11
                        font.weight: Font.DemiBold
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }

            // Active Project Placeholder Slots Section
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(230, slotsInnerCol.implicitHeight + 16)
                visible: panel.workspace.templates.activeProjectHasPlaceholders
                radius: 6
                color: "#141927"
                border.color: "#3730A3"

                ColumnLayout {
                    id: slotsInnerCol
                    anchors.fill: parent
                    anchors.margins: 8
                    spacing: 6

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 6

                        Text {
                            Layout.fillWidth: true
                            text: "ACTIVE SLOTS (" + panel.workspace.templates.filledSlotCount +
                                  "/" + panel.workspace.templates.totalSlotCount + ")"
                            color: "#A5B4FC"
                            font.pixelSize: 10
                            font.weight: Font.Bold
                        }

                        Button {
                            implicitHeight: 20
                            text: "Trim"
                            onClicked: panel.workspace.templates.durationPolicyIndex = 0
                            background: Rectangle {
                                radius: 3
                                color: panel.workspace.templates.durationPolicyIndex === 0 ? "#4338CA" : "#1E2436"
                                border.color: "#4F46E5"
                            }
                            contentItem: Text {
                                leftPadding: 6
                                rightPadding: 6
                                text: parent.text
                                color: "#FFFFFF"
                                font.pixelSize: 9
                            }
                        }

                        Button {
                            implicitHeight: 20
                            text: "Fit Speed"
                            onClicked: panel.workspace.templates.durationPolicyIndex = 1
                            background: Rectangle {
                                radius: 3
                                color: panel.workspace.templates.durationPolicyIndex === 1 ? "#4338CA" : "#1E2436"
                                border.color: "#4F46E5"
                            }
                            contentItem: Text {
                                leftPadding: 6
                                rightPadding: 6
                                text: parent.text
                                color: "#FFFFFF"
                                font.pixelSize: 9
                            }
                        }
                    }

                    Text {
                        Layout.fillWidth: true
                        visible: panel.workspace.templates.lastSwapWarning.length > 0
                        text: "⚠ " + panel.workspace.templates.lastSwapWarning
                        color: "#FBBF24"
                        font.pixelSize: 10
                        wrapMode: Text.WordWrap
                    }

                    ListView {
                        id: activeSlotsList
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        implicitHeight: Math.min(168, contentHeight)
                        clip: true
                        spacing: 5
                        model: panel.workspace.templates.activePlaceholderSlots

                        delegate: Rectangle {
                            id: slotCard
                            required property var modelData
                            width: activeSlotsList.width
                            height: 48
                            radius: 5
                            color: slotDropArea.containsDrag
                                   ? "#262E52"
                                   : (slotCard.modelData.filled ? "#122620" : "#1A2033")
                            border.width: slotDropArea.containsDrag ? 2 : 1
                            border.color: slotDropArea.containsDrag
                                          ? "#818CF8"
                                          : (slotCard.modelData.filled ? "#10B981" : "#4F46E5")

                            DropArea {
                                id: slotDropArea
                                anchors.fill: parent
                                keys: ["text/x-cutpro-asset-id"]
                                onDropped: function(drop) {
                                    var aid = (drop.source && drop.source.cutproAssetId)
                                              ? drop.source.cutproAssetId
                                              : ""
                                    if (aid.length > 0) {
                                        panel.workspace.templates.replacePlaceholderSlot(
                                            slotCard.modelData.slotId, aid, -1)
                                        drop.acceptProposedAction()
                                    }
                                }
                            }

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 8
                                anchors.rightMargin: 8
                                spacing: 6

                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 2

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 5

                                        Rectangle {
                                            radius: 3
                                            color: slotCard.modelData.filled ? "#065F46" : "#312E81"
                                            implicitWidth: stTxt.implicitWidth + 8
                                            implicitHeight: 14
                                            Text {
                                                id: stTxt
                                                anchors.centerIn: parent
                                                text: slotCard.modelData.filled ? "FILLED" : "EMPTY"
                                                color: slotCard.modelData.filled ? "#A7F3D0" : "#C7D2FE"
                                                font.pixelSize: 8
                                                font.weight: Font.Bold
                                            }
                                        }

                                        Text {
                                            Layout.fillWidth: true
                                            text: slotCard.modelData.label
                                            color: "#F3F4F6"
                                            font.pixelSize: 11
                                            font.weight: Font.DemiBold
                                            elide: Text.ElideRight
                                        }
                                    }

                                    Text {
                                        Layout.fillWidth: true
                                        text: slotCard.modelData.expectedType + " • " +
                                              slotCard.modelData.durationText +
                                              (slotCard.modelData.filled && slotCard.modelData.assetName.length > 0
                                               ? (" • " + slotCard.modelData.assetName)
                                               : (slotCard.modelData.hint.length > 0 ? (" • " + slotCard.modelData.hint) : ""))
                                        color: "#9CA3AF"
                                        font.pixelSize: 9
                                        elide: Text.ElideRight
                                    }
                                }

                                Button {
                                    text: "Replace"
                                    implicitHeight: 24
                                    implicitWidth: 58
                                    onClicked: {
                                        if (panel.workspace.mediaBin.count === 0) {
                                            importMediaDialog.open()
                                        } else {
                                            panel.workspace.templates.replacePlaceholderSlot(
                                                slotCard.modelData.slotId, "", -1)
                                        }
                                    }
                                    background: Rectangle {
                                        radius: 4
                                        color: parent.hovered ? "#4F46E5" : "#4338CA"
                                    }
                                    contentItem: Text {
                                        text: parent.text
                                        color: "#FFFFFF"
                                        font.pixelSize: 10
                                        font.weight: Font.Bold
                                        horizontalAlignment: Text.AlignHCenter
                                        verticalAlignment: Text.AlignVCenter
                                    }
                                }
                            }
                        }
                    }
                }
            }

            Text {
                text: "STARTER & USER TEMPLATES"
                color: "#9CA3AF"
                font.pixelSize: 10
                font.weight: Font.Bold
            }

            ListView {
                id: templateCatalogList
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                spacing: 6
                model: panel.workspace.templates.availableTemplates

                delegate: Rectangle {
                    id: tplCard
                    required property var modelData
                    width: templateCatalogList.width
                    height: 68
                    radius: 6
                    color: tplHover.hovered ? "#1D2231" : "#161A25"
                    border.color: "#283046"

                    HoverHandler { id: tplHover }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 8
                        spacing: 8

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 5

                                Rectangle {
                                    radius: 3
                                    color: tplCard.modelData.aspectLabel === "9:16" ? "#4C1D95" : "#1E3A8A"
                                    implicitWidth: aspTxt.implicitWidth + 8
                                    implicitHeight: 15
                                    Text {
                                        id: aspTxt
                                        anchors.centerIn: parent
                                        text: tplCard.modelData.aspectLabel
                                        color: "#E0E7FF"
                                        font.pixelSize: 9
                                        font.weight: Font.Bold
                                    }
                                }

                                Text {
                                    Layout.fillWidth: true
                                    text: tplCard.modelData.name
                                    color: "#F3F4F6"
                                    font.pixelSize: 12
                                    font.weight: Font.DemiBold
                                    elide: Text.ElideRight
                                }
                            }

                            Text {
                                Layout.fillWidth: true
                                text: tplCard.modelData.category + "  •  " +
                                      tplCard.modelData.durationText + "  •  " +
                                      tplCard.modelData.slotCount + " slots"
                                color: "#93C5FD"
                                font.pixelSize: 10
                                elide: Text.ElideRight
                            }

                            Text {
                                Layout.fillWidth: true
                                text: tplCard.modelData.description
                                color: "#9CA3AF"
                                font.pixelSize: 9
                                elide: Text.ElideRight
                            }
                        }

                        Button {
                            text: "Use"
                            implicitHeight: 26
                            implicitWidth: 48
                            onClicked: {
                                if (panel.workspace.project.isDirty) {
                                    confirmApplyTemplatePopup.pendingTemplateId = tplCard.modelData.templateId
                                    confirmApplyTemplatePopup.pendingTemplateName = tplCard.modelData.name
                                    confirmApplyTemplatePopup.open()
                                } else {
                                    panel.workspace.templates.applyTemplate(tplCard.modelData.templateId)
                                }
                            }
                            background: Rectangle {
                                radius: 4
                                color: parent.hovered ? "#2563EB" : "#1D4ED8"
                            }
                            contentItem: Text {
                                text: parent.text
                                color: "#FFFFFF"
                                font.pixelSize: 10
                                font.weight: Font.Bold
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                        }
                    }
                }
            }
        }

        // =========================================================
        // TAB 2: ON-DEVICE AUTO CAPTIONS (whisper.cpp) & CUE EDITOR
        // =========================================================
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 7
            visible: panel.activeTab === 2

            Rectangle {
                Layout.fillWidth: true
                implicitHeight: aiCapCol.implicitHeight + 16
                radius: 6
                color: "#151924"
                border.color: "#26314A"

                ColumnLayout {
                    id: aiCapCol
                    anchors.fill: parent
                    anchors.margins: 8
                    spacing: 6

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 6

                        Text {
                            text: "AUTO CAPTIONS (WHISPER)"
                            color: "#93C5FD"
                            font.pixelSize: 10
                            font.weight: Font.Bold
                            Layout.fillWidth: true
                        }

                        // Live Ephemeral AI RAM Residency Badge (8–16 GB RAM verification)
                        Rectangle {
                            radius: 3
                            color: panel.workspace.captions.modelCurrentlyLoaded ? "#422006" : "#0F2F24"
                            border.color: panel.workspace.captions.modelCurrentlyLoaded ? "#F59E0B" : "#10B981"
                            implicitWidth: ramBadgeTxt.implicitWidth + 10
                            implicitHeight: 16

                            Text {
                                id: ramBadgeTxt
                                anchors.centerIn: parent
                                text: panel.workspace.captions.modelCurrentlyLoaded
                                      ? ("AI RAM: " + Math.round(panel.workspace.captions.loadedModelMegabytes) + " MB")
                                      : "AI RAM: 0 MB (Idle)"
                                color: panel.workspace.captions.modelCurrentlyLoaded ? "#FDE68A" : "#6EE7B7"
                                font.pixelSize: 9
                                font.weight: Font.Bold
                            }
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 5

                        ComboBox {
                            id: whisperModelCombo
                            Layout.fillWidth: true
                            implicitHeight: 26
                            enabled: !panel.workspace.captions.isTranscribing
                            model: panel.workspace.captions.modelPresets
                            textRole: "name"
                            valueRole: "id"
                            Component.onCompleted: {
                                var idx = indexOfValue(panel.workspace.captions.selectedModelId)
                                if (idx >= 0) currentIndex = idx
                            }
                            onActivated: panel.workspace.captions.selectedModelId = currentValue
                        }

                        Button {
                            text: ".bin..."
                            implicitHeight: 26
                            implicitWidth: 48
                            enabled: !panel.workspace.captions.isTranscribing
                            onClicked: browseWhisperModelDialog.open()
                        }
                    }

                    Text {
                        Layout.fillWidth: true
                        text: panel.workspace.captions.modelStatusHint
                        color: panel.workspace.captions.selectedModelAvailable ? "#6EE7B7" : "#9CA3AF"
                        font.pixelSize: 9
                        elide: Text.ElideMiddle
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 5

                        ComboBox {
                            Layout.fillWidth: true
                            implicitHeight: 26
                            enabled: !panel.workspace.captions.isTranscribing
                            model: panel.workspace.captions.supportedLanguages
                            textRole: "label"
                            valueRole: "code"
                            onActivated: panel.workspace.captions.selectedLanguage = currentValue
                        }

                        Button {
                            implicitHeight: 26
                            text: panel.workspace.captions.sourceMode === 0 ? "Src: Timeline" : "Src: Clip"
                            enabled: !panel.workspace.captions.isTranscribing
                            onClicked: panel.workspace.captions.sourceMode =
                                       (panel.workspace.captions.sourceMode === 0 ? 1 : 0)
                            background: Rectangle {
                                radius: 4
                                color: "#1E2538"
                                border.color: "#36415C"
                            }
                            contentItem: Text {
                                leftPadding: 8
                                rightPadding: 8
                                text: parent.text
                                color: "#E5E7EB"
                                font.pixelSize: 10
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 6

                        CheckBox {
                            id: whChk
                            checked: panel.workspace.captions.wordHighlightEnabled
                            onToggled: panel.workspace.captions.wordHighlightEnabled = checked
                            contentItem: Text {
                                leftPadding: whChk.indicator.width + 4
                                text: "Word Highlight"
                                color: "#D1D5DB"
                                font.pixelSize: 10
                                verticalAlignment: Text.AlignVCenter
                            }
                        }

                        CheckBox {
                            id: whPillChk
                            checked: panel.workspace.captions.wordHighlightPillEnabled
                            enabled: panel.workspace.captions.wordHighlightEnabled
                            onToggled: panel.workspace.captions.wordHighlightPillEnabled = checked
                            contentItem: Text {
                                leftPadding: whPillChk.indicator.width + 4
                                text: "Pill"
                                color: "#D1D5DB"
                                font.pixelSize: 10
                                verticalAlignment: Text.AlignVCenter
                            }
                        }

                        Item { Layout.fillWidth: true }

                        Repeater {
                            model: ["#FFD91A", "#38BDF8", "#4ADE80", "#F472B6"]
                            delegate: Rectangle {
                                required property string modelData
                                width: 14
                                height: 14
                                radius: 7
                                color: modelData
                                border.width: panel.workspace.captions.highlightColorHex === modelData ? 2 : 1
                                border.color: panel.workspace.captions.highlightColorHex === modelData ? "#FFFFFF" : "#11141B"
                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: panel.workspace.captions.highlightColorHex = parent.modelData
                                }
                            }
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 6

                        Button {
                            Layout.fillWidth: true
                            implicitHeight: 28
                            visible: !panel.workspace.captions.isTranscribing
                            text: "✦ Generate Auto Captions"
                            onClicked: panel.workspace.captions.startAutoCaptions()
                            background: Rectangle {
                                radius: 5
                                color: parent.hovered ? "#0284C7" : "#0369A1"
                                border.color: "#38BDF8"
                            }
                            contentItem: Text {
                                text: parent.text
                                color: "#FFFFFF"
                                font.pixelSize: 11
                                font.weight: Font.Bold
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                        }

                        Button {
                            Layout.fillWidth: true
                            implicitHeight: 28
                            visible: panel.workspace.captions.isTranscribing
                            text: "Cancel (" + Math.round(panel.workspace.captions.progress * 100) + "%)"
                            onClicked: panel.workspace.captions.cancelAutoCaptions()
                            background: Rectangle {
                                radius: 5
                                color: parent.hovered ? "#B91C1C" : "#991B1B"
                                border.color: "#F87171"
                            }
                            contentItem: Text {
                                text: parent.text
                                color: "#FFFFFF"
                                font.pixelSize: 11
                                font.weight: Font.Bold
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                        }
                    }

                    ProgressBar {
                        Layout.fillWidth: true
                        visible: panel.workspace.captions.isTranscribing
                        from: 0.0
                        to: 1.0
                        value: panel.workspace.captions.progress
                    }
                }
            }

            // Subtitle Import / Export Toolbar (.srt / .vtt)
            RowLayout {
                Layout.fillWidth: true
                spacing: 5

                Button {
                    Layout.fillWidth: true
                    implicitHeight: 24
                    text: "Import .srt/.vtt"
                    onClicked: importSubtitlesDialog.open()
                }

                Button {
                    implicitHeight: 24
                    text: "Export .srt"
                    enabled: panel.workspace.captions.cueCount > 0
                    onClicked: exportSrtDialog.open()
                }

                Button {
                    implicitHeight: 24
                    text: "Export .vtt"
                    enabled: panel.workspace.captions.cueCount > 0
                    onClicked: exportVttDialog.open()
                }
            }

            // Scrollable Inline Caption Cue List
            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true

                Text {
                    anchors.centerIn: parent
                    width: parent.width - 20
                    visible: panel.workspace.captions.cueCount === 0
                    text: "No captions yet.\nGenerate Auto Captions or import a .srt / .vtt file."
                    color: "#6B7280"
                    font.pixelSize: 11
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                }

                ListView {
                    id: cueListView
                    anchors.fill: parent
                    clip: true
                    spacing: 5
                    model: panel.workspace.captions.captionCues

                    delegate: Rectangle {
                        id: cueRow
                        required property var modelData
                        readonly property bool activeAtPlayhead:
                            panel.workspace.playback.playheadSeconds >= modelData.startSec &&
                            panel.workspace.playback.playheadSeconds < modelData.endSec

                        width: cueListView.width
                        height: 60
                        radius: 5
                        color: activeAtPlayhead ? "#132E3D" : "#161A25"
                        border.width: activeAtPlayhead ? 2 : 1
                        border.color: activeAtPlayhead ? "#22D3EE" : "#273046"

                        ColumnLayout {
                            anchors.fill: parent
                            anchors.margins: 6
                            spacing: 4

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 6

                                Rectangle {
                                    radius: 3
                                    color: "#0E4152"
                                    implicitWidth: tsLbl.implicitWidth + 10
                                    implicitHeight: 16

                                    Text {
                                        id: tsLbl
                                        anchors.centerIn: parent
                                        text: "#" + cueRow.modelData.index + "  " + cueRow.modelData.timeRangeText
                                        color: "#A5F3FC"
                                        font.family: "Consolas"
                                        font.pixelSize: 9
                                        font.weight: Font.Bold
                                    }

                                    MouseArea {
                                        anchors.fill: parent
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: panel.workspace.captions.seekToCue(cueRow.modelData.clipId)
                                    }
                                }

                                Item { Layout.fillWidth: true }

                                Button {
                                    text: "✕"
                                    implicitWidth: 20
                                    implicitHeight: 16
                                    onClicked: panel.workspace.captions.deleteCue(cueRow.modelData.clipId)
                                }
                            }

                            TextField {
                                Layout.fillWidth: true
                                implicitHeight: 24
                                text: cueRow.modelData.text
                                color: "#F3F4F6"
                                font.pixelSize: 11
                                selectByMouse: true
                                onEditingFinished: {
                                    if (text !== cueRow.modelData.text) {
                                        panel.workspace.captions.updateCueText(cueRow.modelData.clipId, text)
                                    }
                                }
                                background: Rectangle {
                                    radius: 4
                                    color: "#0E1118"
                                    border.color: "#283248"
                                }
                            }
                        }
                    }
                }
            }
        }

        // =========================================================
        // TAB 3: GPU TRANSITIONS CATALOG
        // =========================================================
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 6
            visible: panel.activeTab === 3

            Text {
                Layout.fillWidth: true
                text: "Select a clip or cut on the timeline, then click Apply:"
                color: "#9CA3AF"
                font.pixelSize: 11
                wrapMode: Text.WordWrap
            }

            ListView {
                id: transList
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                spacing: 5
                model: panel.workspace.timeline.builtInTransitions

                delegate: Rectangle {
                    id: trCard
                    required property var modelData
                    width: transList.width
                    height: 44
                    radius: 6
                    color: trHover.hovered ? "#1D2231" : "#161A25"
                    border.color: "#283046"

                    HoverHandler { id: trHover }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 8
                        spacing: 8

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 1

                            Text {
                                text: trCard.modelData.name
                                color: "#F3F4F6"
                                font.pixelSize: 12
                                font.weight: Font.Medium
                            }
                            Text {
                                text: trCard.modelData.category + "  •  " + trCard.modelData.defaultDurationSec.toFixed(1) + "s"
                                color: "#9CA3AF"
                                font.pixelSize: 10
                            }
                        }

                        Button {
                            text: "Apply"
                            implicitHeight: 24
                            implicitWidth: 54
                            enabled: panel.workspace.timeline.selectedClipId.length > 0 ||
                                     panel.workspace.timeline.selectedTransitionId.length > 0
                            onClicked: panel.workspace.timeline.applyTransitionToSelection(trCard.modelData.id, -1.0)
                            background: Rectangle {
                                radius: 4
                                color: !parent.enabled ? "#1E222F" : (parent.hovered ? "#DB2777" : "#BE185D")
                            }
                            contentItem: Text {
                                text: parent.text
                                color: parent.enabled ? "#FFFFFF" : "#6B7280"
                                font.pixelSize: 10
                                font.weight: Font.Bold
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                        }
                    }
                }
            }
        }

        // =========================================================
        // TAB 4: 1-CLICK VISUAL FILTERS CATALOG
        // =========================================================
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 6
            visible: panel.activeTab === 4

            RowLayout {
                Layout.fillWidth: true
                spacing: 6

                Text {
                    Layout.fillWidth: true
                    text: panel.workspace.inspector.hasActiveFilter
                          ? ("Active: " + panel.workspace.inspector.activeFilterName)
                          : "Select a visual clip to apply a 1-click filter"
                    color: panel.workspace.inspector.hasActiveFilter ? "#38BDF8" : "#9CA3AF"
                    font.pixelSize: 11
                    elide: Text.ElideRight
                }

                Button {
                    visible: panel.workspace.inspector.hasActiveFilter
                    text: "Clear"
                    implicitHeight: 22
                    implicitWidth: 48
                    onClicked: panel.workspace.inspector.clearFilter()
                }
            }

            RowLayout {
                Layout.fillWidth: true
                visible: panel.workspace.inspector.hasActiveFilter
                spacing: 6

                Text { text: "Intensity:"; color: "#9CA3AF"; font.pixelSize: 11 }
                Slider {
                    Layout.fillWidth: true
                    from: 0.0
                    to: 1.0
                    value: panel.workspace.inspector.filterIntensity
                    onMoved: panel.workspace.inspector.filterIntensity = value
                }
                Text {
                    text: Math.round(panel.workspace.inspector.filterIntensity * 100) + "%"
                    color: "#E5E7EB"
                    font.family: "Consolas"
                    font.pixelSize: 11
                }
            }

            ListView {
                id: filterList
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                spacing: 5
                model: panel.workspace.timeline.builtInFilterPresets

                delegate: Rectangle {
                    id: fltCard
                    required property var modelData
                    readonly property bool isCurrent: panel.workspace.inspector.activeFilterId === modelData.id

                    width: filterList.width
                    height: 44
                    radius: 6
                    color: isCurrent ? "#172E47" : (fltHover.hovered ? "#1D2231" : "#161A25")
                    border.width: isCurrent ? 2 : 1
                    border.color: isCurrent ? "#38BDF8" : "#283046"

                    HoverHandler { id: fltHover }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 8
                        spacing: 8

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 1

                            Text {
                                text: fltCard.modelData.name
                                color: "#F3F4F6"
                                font.pixelSize: 12
                                font.weight: Font.Medium
                            }
                            Text {
                                text: fltCard.modelData.category
                                color: "#9CA3AF"
                                font.pixelSize: 10
                            }
                        }

                        Button {
                            text: fltCard.isCurrent ? "Applied" : "Apply"
                            implicitHeight: 24
                            implicitWidth: 58
                            enabled: panel.workspace.inspector.isVisualClip
                            onClicked: panel.workspace.inspector.applyFilterPreset(fltCard.modelData.id, 1.0)
                            background: Rectangle {
                                radius: 4
                                color: !parent.enabled ? "#1E222F" : (fltCard.isCurrent ? "#0284C7" : (parent.hovered ? "#2563EB" : "#1D4ED8"))
                            }
                            contentItem: Text {
                                text: parent.text
                                color: parent.enabled ? "#FFFFFF" : "#6B7280"
                                font.pixelSize: 10
                                font.weight: Font.Bold
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                        }
                    }
                }
            }
        }
    }
}
