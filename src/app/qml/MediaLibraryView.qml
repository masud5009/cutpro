pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CutPro.App

// The files of the project, sorted into folders.
Item {
    id: view
    required property var workspace
    readonly property var browser: view.workspace.mediaBrowser
    readonly property bool searching: view.browser.query.length > 0
    signal importRequested()
    signal missingFilesRequested()
    signal collectRequested()

    function askToRemove() {
        var what = view.browser.removalOfSelection()
        if (what.files === 0) return
        if (what.clips === 0 && what.editedPictures === 0 && what.multicams === 0) {
            view.browser.removeSelection() // Can be undone
        } else {
            removeDialog.what = what
            removeDialog.open()
        }
    }
    function askForName(title, folderId, name, withSelection) {
        nameDialog.title = title
        nameDialog.folderId = folderId
        nameDialog.withSelection = withSelection
        nameField.text = name
        nameDialog.open()
        nameField.forceActiveFocus()
        nameField.selectAll()
    }

    component Label: Text {
        color: Theme.textSecondary
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeBody
        textFormat: Text.PlainText
        wrapMode: Text.WordWrap
    }
    component ViewMenu: Menu {
        width: 230
        topPadding: 4
        bottomPadding: 4
        leftPadding: 4
        rightPadding: 4
        background: Rectangle {
            radius: Theme.radiusCard
            color: Theme.bgPopup
            border.color: Theme.borderStrong
            border.width: 1
        }
    }
    component Line: MenuSeparator {
        contentItem: Rectangle { implicitHeight: 1; color: Theme.divider }
    }

    // ---- Windows ----

    StudioDialog {
        id: nameDialog
        property string folderId: "" // Empty: a new folder
        property bool withSelection: false
        width: 360
        iconName: "folder"

        function finish() {
            if (nameField.text.trim().length === 0) return
            var done = nameDialog.folderId.length > 0
                ? view.browser.renameFolder(nameDialog.folderId, nameField.text)
                : view.browser.createFolder(nameField.text, nameDialog.withSelection).length > 0
            if (done) nameDialog.close()
        }

        StudioTextField {
            id: nameField
            Layout.fillWidth: true
            maximumLength: 60
            placeholderText: "Folder name"
            onAccepted: nameDialog.finish()
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Item { Layout.fillWidth: true }
            StudioButton { text: "Cancel"; onClicked: nameDialog.close() }
            StudioButton {
                primary: true
                enabled: nameField.text.trim().length > 0
                text: nameDialog.folderId.length > 0 ? "Rename" : "Create"
                onClicked: nameDialog.finish()
            }
        }
    }

    StudioDialog {
        id: moveDialog
        width: 380
        iconName: "folder"
        title: "Move to folder"

        ListView {
            id: placeList
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(300, Math.max(60, contentHeight))
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            model: view.browser.allFolders
            ScrollBar.vertical: StudioScrollBar {}
            delegate: Rectangle {
                id: place
                required property var modelData
                width: placeList.width
                height: 30
                radius: Theme.radiusControl
                color: placeMouse.containsMouse ? Theme.bgHover : "transparent"
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 8 + place.modelData.depth * 16
                    anchors.rightMargin: 8
                    spacing: 8
                    StudioIcon { name: "folder"; size: 14; iconColor: Theme.textSecondary }
                    Label {
                        Layout.fillWidth: true
                        text: place.modelData.name
                        color: Theme.textPrimary
                        wrapMode: Text.NoWrap
                        elide: Text.ElideRight
                    }
                }
                MouseArea {
                    id: placeMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        view.browser.moveSelection(place.modelData.id)
                        moveDialog.close()
                    }
                }
            }
        }
        StudioButton {
            text: "New folder"
            iconName: "plus"
            onClicked: {
                moveDialog.close()
                view.askForName("New folder with selection", "", "", true)
            }
        }
    }

    StudioDialog {
        id: removeDialog
        property var what: ({ files: 0, clips: 0, lockedClips: 0, editedPictures: 0, multicams: 0, name: "" })
        width: 420
        iconName: "trash"
        title: removeDialog.what.files === 1 ? "Remove this file?" : "Remove " + removeDialog.what.files + " files?"
        subtitle: removeDialog.what.name

        Label {
            Layout.fillWidth: true
            color: Theme.textPrimary
            text: {
                var w = removeDialog.what
                var gone = []
                if (w.clips > 0) gone.push(w.clips === 1 ? "1 clip on the timeline" : w.clips + " clips on the timeline")
                if (w.editedPictures > 0) gone.push(w.editedPictures === 1 ? "1 edited picture" : w.editedPictures + " edited pictures")
                if (w.multicams > 0) gone.push(w.multicams === 1 ? "its angle in a multi-camera clip" : "its angles in " + w.multicams + " multi-camera clips")
                return "This also removes " + gone.join(", ") + "."
            }
        }
        Label {
            Layout.fillWidth: true
            color: removeDialog.what.lockedClips > 0 ? Theme.warning : Theme.textSecondary
            text: removeDialog.what.lockedClips > 0
                  ? "Some of the clips are on a locked track. Unlock the track first."
                  : "The files stay on your disk, and you can undo this."
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Item { Layout.fillWidth: true }
            StudioButton { text: "Cancel"; onClicked: removeDialog.close() }
            StudioButton {
                danger: true
                enabled: removeDialog.what.lockedClips === 0
                text: "Remove"
                onClicked: {
                    view.browser.removeSelection()
                    removeDialog.close()
                }
            }
        }
    }

    StudioDialog {
        id: unusedDialog
        property var names: []
        width: 420
        iconName: "trash"
        title: unusedDialog.names.length === 0 ? "Every file is used"
               : (unusedDialog.names.length === 1 ? "Remove 1 unused file?" : "Remove " + unusedDialog.names.length + " unused files?")

        Label {
            Layout.fillWidth: true
            text: unusedDialog.names.length === 0
                  ? "There is nothing to remove."
                  : "These are on no timeline. The files stay on your disk, and you can undo this."
        }
        ListView {
            id: unusedList
            visible: unusedDialog.names.length > 0
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(200, contentHeight)
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            model: unusedDialog.names
            ScrollBar.vertical: StudioScrollBar {}
            delegate: Label {
                required property string modelData
                width: unusedList.width - 12
                height: 22
                text: modelData
                color: Theme.textPrimary
                wrapMode: Text.NoWrap
                elide: Text.ElideMiddle
            }
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Item { Layout.fillWidth: true }
            StudioButton { text: unusedDialog.names.length > 0 ? "Cancel" : "Close"; onClicked: unusedDialog.close() }
            StudioButton {
                visible: unusedDialog.names.length > 0
                danger: true
                text: "Remove"
                onClicked: {
                    view.browser.removeUnused()
                    unusedDialog.close()
                }
            }
        }
    }

    StudioDialog {
        id: inputColorDialog
        property string targetAssetId: ""
        width: 390
        iconName: "camera"
        title: view.browser.selectedVisualFiles > 1
               ? "Input color for " + view.browser.selectedVisualFiles + " files"
               : "Input color"

        Label {
            Layout.fillWidth: true
            text: view.browser.selectedVisualFiles <= 1 && inputColorDialog.targetAssetId.length > 0
                  ? "File metadata: " + view.browser.assetDetectedInputColorName(inputColorDialog.targetAssetId)
                  : "Applies to the selected video files as one undo step."
        }

        ListView {
            id: inputProfileList
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(310, Math.max(80, contentHeight))
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            model: view.browser.inputColorProfiles
            ScrollBar.vertical: StudioScrollBar {}
            delegate: Rectangle {
                id: profRow
                required property var modelData
                readonly property string currentId: view.browser.selectedVisualFiles > 1
                                                    ? view.browser.selectionInputColorId
                                                    : view.browser.assetInputColorProfileId(inputColorDialog.targetAssetId)
                readonly property bool chosen: String(profRow.modelData.id) === profRow.currentId
                width: inputProfileList.width
                height: 28
                radius: Theme.radiusControl
                color: profRow.chosen ? Theme.accentSubtle : (profMouse.containsMouse ? Theme.bgHover : "transparent")
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 10
                    spacing: 8
                    Label {
                        Layout.fillWidth: true
                        text: String(profRow.modelData.name)
                        color: profRow.chosen ? Theme.textPrimary : Theme.textSecondary
                        wrapMode: Text.NoWrap
                        elide: Text.ElideRight
                    }
                    StudioIcon {
                        visible: profRow.chosen
                        name: "check"
                        size: 13
                        iconColor: Theme.accent
                    }
                }
                MouseArea {
                    id: profMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        if (view.browser.selectedVisualFiles > 1) {
                            view.browser.setSelectionInputColorProfile(String(profRow.modelData.id))
                        } else {
                            view.browser.setAssetInputColorProfile(inputColorDialog.targetAssetId, String(profRow.modelData.id))
                        }
                        inputColorDialog.close()
                    }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            StudioButton { text: "Close"; onClicked: inputColorDialog.close() }
        }
    }

    // ---- Menus ----

    ViewMenu {
        id: folderMenu
        property string folderId: ""
        property string folderName: ""
        StudioMenuItem { text: "Open"; onTriggered: view.browser.openFolder(folderMenu.folderId) }
        StudioMenuItem { text: "Rename..."; onTriggered: view.askForName("Rename folder", folderMenu.folderId, folderMenu.folderName, false) }
        StudioMenuItem { text: "Move to Folder..."; onTriggered: moveDialog.open() }
        Line {}
        StudioMenuItem { text: "Remove Folder, Keep Files"; onTriggered: view.browser.removeFolder(folderMenu.folderId) }
    }

    ViewMenu {
        id: moreMenu
        StudioMenuItem { text: "Select All"; enabled: view.browser.count > 0; onTriggered: view.browser.selectAll() }
        StudioMenuItem {
            text: "Remove Unused Files..."
            enabled: view.workspace.mediaBin.count > 0
            onTriggered: {
                unusedDialog.names = view.browser.unusedNames()
                unusedDialog.open()
            }
        }
        Line {}
        StudioMenuItem { text: "Find Missing Files..."; onTriggered: view.missingFilesRequested() }
        StudioMenuItem { text: "Collect Project in One Folder..."; onTriggered: view.collectRequested() }
    }

    ViewMenu {
        id: assetContextMenu
        property string targetAssetId: ""
        property bool targetHasVideo: false
        property bool targetIsMissing: false
        property int targetProxyCode: 0

        StudioMenuItem {
            text: "Add to Timeline"
            onTriggered: {
                view.workspace.mediaBin.selectedAssetId = assetContextMenu.targetAssetId
                view.workspace.timeline.addAssetToTimeline(assetContextMenu.targetAssetId, "", -1.0)
            }
        }

        StudioMenuItem {
            text: "Open in Source Monitor"
            onTriggered: view.workspace.source.open(assetContextMenu.targetAssetId)
        }

        StudioMenuItem {
            text: "Insert at Playhead"
            onTriggered: view.workspace.source.insertFile(assetContextMenu.targetAssetId)
        }

        StudioMenuItem {
            text: "Replace Selected Clip"
            enabled: view.workspace.clipTools.canReplace
            onTriggered: view.workspace.clipTools.replaceWith(assetContextMenu.targetAssetId, 0.0, false)
        }

        StudioMenuItem {
            text: "Insert & Detect Scene Cuts"
            enabled: assetContextMenu.targetHasVideo && !view.workspace.vfx.isDetectingScenes
            onTriggered: {
                view.workspace.mediaBin.selectedAssetId = assetContextMenu.targetAssetId
                view.workspace.vfx.insertAndDetectScenesForAsset(assetContextMenu.targetAssetId)
            }
        }

        Line {}

        StudioMenuItem {
            text: (assetContextMenu.targetProxyCode === 1 || assetContextMenu.targetProxyCode === 2)
                  ? "Stop Proxy Generation"
                  : "Generate 540p Proxy"
            enabled: assetContextMenu.targetHasVideo && assetContextMenu.targetProxyCode !== 3
            onTriggered: {
                if (assetContextMenu.targetProxyCode === 1 || assetContextMenu.targetProxyCode === 2) {
                    view.workspace.mediaBin.cancelProxy(assetContextMenu.targetAssetId)
                } else {
                    view.workspace.mediaBin.generateProxy(assetContextMenu.targetAssetId)
                }
            }
        }

        StudioMenuItem {
            text: "Input Color..."
            enabled: assetContextMenu.targetHasVideo
            onTriggered: {
                inputColorDialog.targetAssetId = assetContextMenu.targetAssetId
                inputColorDialog.open()
            }
        }

        Line {}

        StudioMenuItem { text: "Move to Folder..."; onTriggered: moveDialog.open() }
        StudioMenuItem {
            visible: assetContextMenu.targetIsMissing
            height: visible ? implicitHeight : 0
            text: "Find Missing File..."
            onTriggered: view.missingFilesRequested()
        }
        StudioMenuItem {
            text: view.browser.selectionCount > 1 ? "Remove Selected from Project" : "Remove from Project"
            onTriggered: view.askToRemove()
        }
    }

    // ---- Content ----

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.sp8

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
                currentIndex: view.workspace.mediaBin.proxyMode
                onActivated: function(idx) { view.workspace.mediaBin.proxyMode = idx }
                ToolTip.visible: hovered && !popup.visible
                ToolTip.delay: 400
                ToolTip.text: "Which clips get a small copy that plays easily. Exports always use the original."
            }

            StudioButton {
                primary: true
                controlHeight: 26
                iconName: "plus"
                iconSize: 13
                text: view.workspace.mediaBin.busyImporting ? "Importing..." : "Import"
                onClicked: view.importRequested()
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 4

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
                        text: view.browser.query
                        onTextEdited: view.browser.query = text

                        Text {
                            visible: mediaSearchField.text.length === 0
                            text: "Search all media..."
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
                        onClicked: view.browser.query = ""
                    }
                }
            }

            StudioIconButton {
                iconName: "folder-plus"
                tooltipText: "New folder"
                onClicked: view.askForName("New folder", "", "", false)
            }
            StudioIconButton {
                id: sortButton
                iconName: "sort"
                tooltipText: "Sort by"
                activeState: view.browser.sorting !== 0
                onClicked: sortMenu.popup(sortButton, 0, sortButton.height + 2)
                ViewMenu {
                    id: sortMenu
                    width: 170
                    Repeater {
                        model: ["As Added", "Name", "Length", "Kind"]
                        delegate: StudioMenuItem {
                            required property int index
                            required property string modelData
                            implicitWidth: 162
                            text: modelData
                            keys: view.browser.sorting === index ? "Now" : ""
                            onTriggered: view.browser.sorting = index
                        }
                    }
                }
            }
            StudioIconButton {
                id: moreButton
                iconName: "more-horizontal"
                tooltipText: "More"
                onClicked: moreMenu.popup(moreButton, moreButton.width - moreMenu.width, moreButton.height + 2)
            }
        }

        // Missing files
        Rectangle {
            visible: view.workspace.files.missingCount > 0
            Layout.fillWidth: true
            implicitHeight: 34
            radius: Theme.radiusControl
            color: Theme.warningSubtle
            border.color: "#78350F"
            border.width: 1
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 4
                spacing: 8
                StudioIcon { name: "warning"; size: 14; iconColor: Theme.warning }
                Label {
                    Layout.fillWidth: true
                    text: view.workspace.files.missingCount === 1 ? "1 file is missing" : view.workspace.files.missingCount + " files are missing"
                    color: Theme.textPrimary
                    elide: Text.ElideRight
                    wrapMode: Text.NoWrap
                }
                StudioButton { controlHeight: 26; text: "Find"; onClicked: view.missingFilesRequested() }
            }
        }

        // Where we are
        Flow {
            id: crumbs
            visible: !view.searching && view.browser.path.length > 1
            Layout.fillWidth: true
            spacing: 2
            Repeater {
                model: view.browser.path
                delegate: Row {
                    id: crumb
                    required property var modelData
                    required property int index
                    readonly property bool here: crumb.index === view.browser.path.length - 1
                    spacing: 2
                    StudioIcon {
                        visible: crumb.index > 0
                        anchors.verticalCenter: parent.verticalCenter
                        name: "chevron-right"
                        size: 11
                        iconColor: Theme.textMuted
                    }
                    Rectangle {
                        width: Math.min(crumbs.width - 16, crumbText.implicitWidth + 12)
                        height: 22
                        radius: 4
                        color: crumbDrop.containsDrag ? Theme.accentSubtle : (crumbMouse.containsMouse && !crumb.here ? Theme.bgHover : "transparent")
                        Text {
                            id: crumbText
                            anchors.fill: parent
                            anchors.leftMargin: 6
                            anchors.rightMargin: 6
                            text: crumb.modelData.name
                            textFormat: Text.PlainText
                            color: crumb.here ? Theme.textPrimary : Theme.textSecondary
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.sizeBody
                            font.weight: crumb.here ? Font.DemiBold : Font.Medium
                            verticalAlignment: Text.AlignVCenter
                            elide: Text.ElideRight
                        }
                        MouseArea {
                            id: crumbMouse
                            anchors.fill: parent
                            enabled: !crumb.here
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: view.browser.openFolder(crumb.modelData.id)
                        }
                        DropArea {
                            id: crumbDrop
                            anchors.fill: parent
                            enabled: !crumb.here
                            keys: ["text/x-cutpro-asset-id"]
                            onDropped: function(drop) {
                                var id = drop.source ? drop.source.cutproAssetId : ""
                                drop.accept()
                                Qt.callLater(function() { view.browser.dropOnFolder(id, crumb.modelData.id) })
                            }
                        }
                    }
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
                visible: view.browser.count === 0

                StudioIcon {
                    Layout.alignment: Qt.AlignHCenter
                    name: view.searching ? "search" : (view.browser.path.length > 1 ? "folder" : "media")
                    size: 28
                    iconColor: Theme.textMuted
                }
                Label {
                    Layout.fillWidth: true
                    text: view.searching ? "No file or folder with this name"
                          : (view.browser.path.length > 1 ? "This folder is empty.\nNew files are added to the open folder."
                                                          : "Drop video, audio, or image files here\nor click Import to start editing")
                    color: Theme.textMuted
                    horizontalAlignment: Text.AlignHCenter
                }
            }

            ListView {
                id: assetList
                property real keptY: 0
                anchors.fill: parent
                clip: true
                spacing: 6
                model: view.browser
                ScrollBar.vertical: StudioScrollBar {}

                // Stays at its place when a file comes or goes
                Connections {
                    target: view.browser
                    function onModelAboutToBeReset() { assetList.keptY = assetList.contentY }
                    function onRowsChanged() {
                        assetList.forceLayout()
                        assetList.contentY = Math.max(0, Math.min(assetList.keptY, assetList.contentHeight - assetList.height))
                    }
                    function onFolderChanged() { assetList.keptY = 0 }
                }

                delegate: Item {
                    id: cardWrap
                    required property string key
                    required property bool isFolder
                    required property bool isSelected
                    required property int itemCount
                    required property string folderId
                    required property bool isMissing
                    required property string assetId
                    required property string name
                    required property string durationText
                    required property string resolutionText
                    required property bool isVfr
                    required property bool hasVideo
                    required property string thumbnailUrl
                    required property string proxyStatusText
                    required property int proxyStatusCode
                    required property string inputColorProfile
                    required property string inputColorLabel
                    required property string inputColorBadge

                    readonly property bool isSelectedAsset: cardWrap.isSelected
                    readonly property bool alone: view.browser.selectionCount < 2 || !cardWrap.isSelected

                    function showMenu() {
                        if (!cardWrap.isSelected) view.browser.select(cardWrap.key)
                        if (cardWrap.isFolder) {
                            folderMenu.folderId = cardWrap.folderId
                            folderMenu.folderName = cardWrap.name
                            folderMenu.popup()
                            return
                        }
                        assetContextMenu.targetAssetId = cardWrap.assetId
                        assetContextMenu.targetHasVideo = cardWrap.hasVideo
                        assetContextMenu.targetIsMissing = cardWrap.isMissing
                        assetContextMenu.targetProxyCode = cardWrap.proxyStatusCode
                        assetContextMenu.popup()
                    }

                    width: assetList.width
                    height: cardWrap.isFolder ? 40 : 68
                    Accessible.role: Accessible.Button
                    Accessible.name: (cardWrap.isFolder ? "Folder: " : "Media: ") + cardWrap.name
                    Accessible.onPressAction: view.browser.select(cardWrap.key)

                    Rectangle {
                        id: card
                        anchors.fill: parent
                        radius: Theme.radiusCard
                        color: cardWrap.isSelectedAsset
                               ? "#1C2436"
                               : (cardHover.hovered ? Theme.bgHover : Theme.bgElevated)
                        border.width: 1
                        border.color: cardWrap.isSelectedAsset || folderDrop.containsDrag ? Theme.accent : Theme.borderSubtle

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
                                    text: cardWrap.alone ? cardWrap.name : view.browser.selectionCount + " selected"
                                    textFormat: Text.PlainText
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
                            drag.target: cardWrap.isFolder ? null : dragProxy
                            drag.smoothed: false // The label stays exactly under the mouse
                            onPressed: function(mouse) {
                                var add = (mouse.modifiers & Qt.ControlModifier) !== 0
                                var upTo = (mouse.modifiers & Qt.ShiftModifier) !== 0
                                // A press on one of several can be the start of a drag
                                if (!cardWrap.isSelected || (mouse.button === Qt.LeftButton && (add || upTo))) {
                                    view.browser.select(cardWrap.key, add, upTo)
                                }
                                if (mouse.button === Qt.LeftButton) {
                                    // Under the mouse. Still inside the card here: the window takes it when the drag starts.
                                    dragProxy.x = mouse.x - 16
                                    dragProxy.y = mouse.y - 14
                                }
                            }
                            onClicked: function(mouse) {
                                if (mouse.button === Qt.RightButton) {
                                    cardWrap.showMenu()
                                } else if (mouse.modifiers === Qt.NoModifier) {
                                    view.browser.select(cardWrap.key)
                                }
                            }
                            onDoubleClicked: function(mouse) {
                                if (mouse.button === Qt.LeftButton && cardWrap.isFolder) {
                                    view.browser.openFolder(cardWrap.folderId)
                                } else if (mouse.button === Qt.LeftButton) {
                                    view.workspace.timeline.addAssetToTimeline(cardWrap.assetId, "", -1.0)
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

                        DropArea {
                            id: folderDrop
                            anchors.fill: parent
                            enabled: cardWrap.isFolder
                            keys: ["text/x-cutpro-asset-id"]
                            onDropped: function(drop) {
                                var id = drop.source ? drop.source.cutproAssetId : ""
                                var folder = cardWrap.folderId
                                drop.accept()
                                // After the mouse has finished with the card that was dragged
                                Qt.callLater(function() { view.browser.dropOnFolder(id, folder) })
                            }
                        }

                        RowLayout {
                            visible: cardWrap.isFolder
                            anchors.fill: parent
                            anchors.leftMargin: 12
                            anchors.rightMargin: 8
                            spacing: 10
                            StudioIcon { name: "folder"; size: 17; iconColor: Theme.accent }
                            Label {
                                Layout.fillWidth: true
                                text: cardWrap.name
                                color: Theme.textPrimary
                                font.weight: Font.Medium
                                wrapMode: Text.NoWrap
                                elide: Text.ElideRight
                            }
                            Label { text: cardWrap.itemCount; font.family: Theme.fontMono; font.pixelSize: Theme.sizeSection }
                            StudioIconButton {
                                opacity: cardHover.hovered || cardWrap.isSelected ? 1.0 : 0.0
                                iconName: "more-horizontal"
                                buttonSize: 24
                                iconSize: 13
                                tooltipText: "Folder options"
                                onClicked: cardWrap.showMenu()
                            }
                        }

                        RowLayout {
                            visible: !cardWrap.isFolder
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
                                    name: cardWrap.isMissing ? "warning" : (cardWrap.hasVideo ? "media" : "volume")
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
                                        visible: cardWrap.isMissing
                                        text: "Missing"
                                        pillColor: Theme.dangerSubtle
                                        pillBorder: Theme.danger
                                        labelColor: "#FCA5A5"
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

                                    StudioBadge {
                                        visible: cardWrap.inputColorBadge.length > 0
                                        text: cardWrap.inputColorBadge
                                        pillColor: Theme.accentSubtle
                                        pillBorder: Theme.accent
                                        labelColor: "#67E8F9"
                                    }
                                }
                            }

                            // Clean Hover Action Cluster (`•••` Menu + `+` Add to Timeline)
                            RowLayout {
                                spacing: 3
                                visible: cardHover.hovered || cardWrap.isSelectedAsset // The name gets the room otherwise

                                StudioIconButton {
                                    iconName: "play"
                                    buttonSize: 24
                                    iconSize: 12
                                    tooltipText: "Open in the source monitor, to choose the part you need"
                                    onClicked: {
                                        view.workspace.mediaBin.selectedAssetId = cardWrap.assetId
                                        view.workspace.source.open(cardWrap.assetId)
                                    }
                                }

                                StudioIconButton {
                                    iconName: "more-horizontal"
                                    buttonSize: 24
                                    iconSize: 13
                                    tooltipText: "More options"
                                    onClicked: {
                                        cardWrap.showMenu()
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
                                            view.workspace.mediaBin.selectedAssetId = cardWrap.assetId
                                            view.workspace.timeline.addAssetToTimeline(cardWrap.assetId, "", -1.0)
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

        RowLayout {
            visible: view.browser.selectedVisualFiles > 0
            Layout.fillWidth: true
            spacing: 6

            Label {
                text: "Input Color"
                color: Theme.textSecondary
                wrapMode: Text.NoWrap
            }

            StudioComboBox {
                id: binInputColorCombo
                Layout.fillWidth: true
                implicitHeight: 26
                Accessible.name: "Media Input Color"
                textRole: "name"
                model: view.browser.inputColorProfiles
                displayText: view.browser.selectionInputColorId === "mixed"
                             ? "Mixed (" + view.browser.selectedVisualFiles + " files)"
                             : view.browser.selectionInputColorSummary

                function syncSelectionColorIndex() {
                    var list = view.browser.inputColorProfiles
                    var wanted = view.browser.selectionInputColorId
                    for (var i = 0; i < list.length; ++i) {
                        if (String(list[i].id) === wanted) {
                            currentIndex = i
                            return
                        }
                    }
                    currentIndex = -1
                }

                Component.onCompleted: syncSelectionColorIndex()
                Connections {
                    target: view.browser
                    function onInputColorChanged() { binInputColorCombo.syncSelectionColorIndex() }
                }

                onActivated: function(idx) {
                    var list = view.browser.inputColorProfiles
                    if (idx >= 0 && idx < list.length) {
                        view.browser.setSelectionInputColorProfile(String(list[idx].id))
                    }
                }
            }
        }

        RowLayout {
            visible: view.browser.selectionCount > 1
            Layout.fillWidth: true
            spacing: 6
            Label { Layout.fillWidth: true; text: view.browser.selectionCount + " selected"; color: Theme.textPrimary }
            StudioButton { controlHeight: 26; text: "Move"; iconName: "folder"; onClicked: moveDialog.open() }
            StudioButton { controlHeight: 26; enabled: view.browser.selectedFiles > 0; text: "Remove"; iconName: "trash"; onClicked: view.askToRemove() }
        }
    }
}
