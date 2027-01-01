import QtQuick
import QtQuick.Controls
import QtQuick.Effects
import QtQuick.Layouts
import CutPro.App

// CapCut-inspired startup hub: Create New Project hero card + Recent Projects grid.
Rectangle {
    id: home
    objectName: "homeScreen"
    required property var workspace

    signal requestCreateProject(string canvasPresetId)
    signal requestOpenProjectDialog()
    signal requestOpenRecentProject(string filePath)
    signal requestRecoverSession()

    property string selectedPresetId: "16x9_1080p"
    property string searchQuery: ""
    property string pendingRemovePath: ""
    property string pendingRemoveName: ""

    readonly property var filteredProjects: {
        var all = home.workspace.recentProjects.items || []
        var q = home.searchQuery.trim().toLowerCase()
        if (q.length === 0) return all
        var out = []
        for (var i = 0; i < all.length; ++i) {
            var it = all[i]
            var name = String(it.name || "").toLowerCase()
            var path = String(it.path || "").toLowerCase()
            if (name.indexOf(q) >= 0 || path.indexOf(q) >= 0) {
                out.push(it)
            }
        }
        return out
    }

    color: Theme.bgCanvas

    // Subtle ambient studio backdrop glow behind the hero area
    Rectangle {
        anchors.top: parent.top
        anchors.horizontalCenter: parent.horizontalCenter
        width: Math.min(parent.width, 1280)
        height: 320
        gradient: Gradient {
            GradientStop { position: 0.0; color: "#1400AEB8" }
            GradientStop { position: 1.0; color: "#00121212" }
        }
        enabled: false
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // =========================================================
        // 1. CLEAN STUDIO HEADER
        // =========================================================
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 56
            color: Theme.bgPanelHeader

            Rectangle {
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                anchors.right: parent.right
                height: 1
                color: Theme.divider
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 24
                anchors.rightMargin: 24
                spacing: 10

                Rectangle {
                    width: 30
                    height: 30
                    radius: 8
                    gradient: Gradient {
                        GradientStop { position: 0.0; color: "#00C6D2" }
                        GradientStop { position: 1.0; color: "#008B94" }
                    }

                    StudioIcon {
                        anchors.centerIn: parent
                        name: "cutpro-logo"
                        size: 17
                        iconColor: "#FFFFFF"
                        strokeWidth: 1.8
                    }
                }

                Text {
                    text: "CutPro"
                    color: Theme.textPrimary
                    font.family: Theme.fontUi
                    font.pixelSize: 16
                    font.weight: Font.Bold
                }

                StudioBadge {
                    text: "v" + home.workspace.appVersion
                }

                Item { Layout.fillWidth: true }

                StudioButton {
                    objectName: "homeHeaderOpenBtn"
                    iconName: "folder"
                    iconSize: 13
                    controlHeight: 30
                    text: "Open Project"
                    enabled: !home.workspace.project.isFileIoBusy
                    onClicked: home.requestOpenProjectDialog()
                }
            }
        }

        // Off-UI-Thread Open Progress Strip
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 30
            visible: home.workspace.project.isFileIoBusy
            color: Theme.accentSubtle

            Rectangle {
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                anchors.right: parent.right
                height: 1
                color: Theme.accentBorder
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 24
                anchors.rightMargin: 24
                spacing: 10

                Rectangle {
                    implicitWidth: 92
                    implicitHeight: 4
                    radius: 2
                    color: Theme.bgRecessed
                    clip: true

                    Rectangle {
                        width: 34
                        height: parent.height
                        radius: 2
                        color: Theme.accent

                        SequentialAnimation on x {
                            running: home.workspace.project.isFileIoBusy
                            loops: Animation.Infinite
                            NumberAnimation { from: -34; to: 92; duration: 900; easing.type: Easing.InOutQuad }
                        }
                    }
                }

                Text {
                    text: home.workspace.project.fileIoText
                    color: Theme.textPrimary
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeSection
                    Layout.fillWidth: true
                    elide: Text.ElideRight
                }
            }
        }

        // Crash-Recovery Banner offered directly on the Home screen
        Rectangle {
            objectName: "homeRecoveryBanner"
            Layout.fillWidth: true
            Layout.preferredHeight: 36
            visible: home.workspace.project.hasRecoveryAvailable
            color: Theme.warningSubtle

            Rectangle {
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                anchors.right: parent.right
                height: 1
                color: Theme.warning
            }

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 24
                anchors.rightMargin: 24
                spacing: 8

                StudioIcon {
                    name: "warning"
                    size: 14
                    iconColor: Theme.warning
                }

                Text {
                    text: "Unsaved session recovery found"
                    color: "#FDE68A"
                    font.family: Theme.fontUi
                    font.pixelSize: Theme.sizeBody
                    Layout.fillWidth: true
                    elide: Text.ElideRight
                }

                StudioButton {
                    objectName: "homeRecoverBtn"
                    primary: true
                    controlHeight: 24
                    fontPixelSize: Theme.sizeSection
                    text: "Recover"
                    onClicked: home.requestRecoverSession()
                }

                StudioButton {
                    controlHeight: 24
                    fontPixelSize: Theme.sizeSection
                    text: "Discard"
                    onClicked: home.workspace.project.discardRecovery()
                }
            }
        }

        // =========================================================
        // 2. SCROLLABLE CONTENT (HERO ACTIONS + RECENT PROJECTS)
        // =========================================================
        Flickable {
            id: contentFlick
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: width
            contentHeight: contentColumn.implicitHeight + 56
            clip: true
            boundsBehavior: Flickable.StopAtBounds

            ScrollBar.vertical: StudioScrollBar {}

            ColumnLayout {
                id: contentColumn
                readonly property real sidePad: Math.max(24, Math.round((contentFlick.width - Math.min(contentFlick.width - 48, 1120)) * 0.5))
                x: sidePad
                y: 28
                width: Math.max(320, contentFlick.width - sidePad * 2)
                spacing: 28

                // -------------------------------------------------
                // HERO ROW: CREATE NEW PROJECT + OPEN PROJECT
                // -------------------------------------------------
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 16

                    // Signature CapCut-style Create New Project Hero Card
                    Rectangle {
                        id: createHeroCard
                        objectName: "homeCreateProjectCard"
                        Layout.fillWidth: true
                        Layout.preferredHeight: 112
                        radius: 12
                        antialiasing: true
                        border.width: 1
                        border.color: createHeroHover.hovered ? "#4DD8E0" : "#1896A0"

                        gradient: Gradient {
                            orientation: Gradient.Horizontal
                            GradientStop { position: 0.0; color: createHeroHover.hovered ? "#00BAC5" : "#00A1AC" }
                            GradientStop { position: 0.58; color: createHeroHover.hovered ? "#0095A0" : "#007E88" }
                            GradientStop { position: 1.0; color: createHeroHover.hovered ? "#0D4D54" : "#0B3D43" }
                        }

                        HoverHandler { id: createHeroHover }

                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            enabled: !home.workspace.project.isFileIoBusy
                            onClicked: home.requestCreateProject(home.selectedPresetId)
                        }

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 28
                            anchors.rightMargin: 28
                            spacing: 20

                            Rectangle {
                                Layout.preferredWidth: 52
                                Layout.preferredHeight: 52
                                radius: 13
                                color: "#2EFFFFFF"
                                border.color: "#55FFFFFF"
                                border.width: 1

                                StudioIcon {
                                    anchors.centerIn: parent
                                    name: "plus"
                                    size: 24
                                    iconColor: "#FFFFFF"
                                    strokeWidth: 2.2
                                }
                            }

                            Text {
                                Layout.fillWidth: true
                                text: "Create New Project"
                                color: "#FFFFFF"
                                font.family: Theme.fontUi
                                font.pixelSize: 22
                                font.weight: Font.Bold
                                elide: Text.ElideRight
                            }

                            Rectangle {
                                Layout.preferredWidth: 38
                                Layout.preferredHeight: 38
                                radius: 19
                                color: createHeroHover.hovered ? "#FFFFFF" : "#2EFFFFFF"

                                StudioIcon {
                                    anchors.centerIn: parent
                                    name: "chevron-right"
                                    size: 18
                                    iconColor: createHeroHover.hovered ? "#007E88" : "#FFFFFF"
                                    strokeWidth: 2.2
                                }
                            }
                        }
                    }

                    // Secondary Open Project Card
                    Rectangle {
                        id: openCard
                        objectName: "homeOpenProjectCard"
                        Layout.preferredWidth: 236
                        Layout.preferredHeight: 112
                        radius: 12
                        color: openHover.hovered ? Theme.bgHover : Theme.bgPanel
                        border.width: 1
                        border.color: openHover.hovered ? Theme.borderStrong : Theme.borderSubtle

                        HoverHandler { id: openHover }

                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            enabled: !home.workspace.project.isFileIoBusy
                            onClicked: home.requestOpenProjectDialog()
                        }

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 22
                            anchors.rightMargin: 22
                            spacing: 14

                            Rectangle {
                                Layout.preferredWidth: 42
                                Layout.preferredHeight: 42
                                radius: 10
                                color: Theme.bgElevated
                                border.color: Theme.borderSubtle
                                border.width: 1

                                StudioIcon {
                                    anchors.centerIn: parent
                                    name: "folder"
                                    size: 20
                                    iconColor: Theme.textPrimary
                                }
                            }

                            Text {
                                Layout.fillWidth: true
                                text: "Open Project"
                                color: Theme.textPrimary
                                font.family: Theme.fontUi
                                font.pixelSize: 15
                                font.weight: Font.DemiBold
                                elide: Text.ElideRight
                            }
                        }
                    }
                }

                // -------------------------------------------------
                // RECENT PROJECTS HEADER & SEARCH
                // -------------------------------------------------
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 10

                    Text {
                        text: "Recent Projects"
                        color: Theme.textPrimary
                        font.family: Theme.fontUi
                        font.pixelSize: 15
                        font.weight: Font.DemiBold
                    }

                    StudioBadge {
                        visible: home.workspace.recentProjects.count > 0
                        text: String(home.workspace.recentProjects.count)
                    }

                    Item { Layout.fillWidth: true }

                    StudioTextField {
                        id: searchInput
                        objectName: "homeSearchField"
                        visible: home.workspace.recentProjects.count > 0
                        Layout.preferredWidth: 230
                        placeholderText: "Search projects..."
                        onTextChanged: home.searchQuery = text
                    }

                    StudioIconButton {
                        id: recentMoreBtn
                        objectName: "homeRecentMoreBtn"
                        visible: home.workspace.recentProjects.count > 0
                        iconName: "more-horizontal"
                        buttonSize: 28
                        iconSize: 15
                        tooltipText: "Recent projects options"
                        onClicked: recentMoreMenu.popup(recentMoreBtn, recentMoreBtn.width - recentMoreMenu.width, recentMoreBtn.height + 4)
                    }
                }

                // -------------------------------------------------
                // RECENT PROJECTS RESPONSIVE GRID
                // -------------------------------------------------
                GridLayout {
                    id: recentGrid
                    objectName: "homeRecentGrid"
                    readonly property int minCardW: 236
                    readonly property int colGap: 14
                    readonly property int cols: Math.max(1, Math.floor((contentColumn.width + colGap) / (minCardW + colGap)))
                    readonly property int cardW: Math.floor((contentColumn.width - colGap * (cols - 1)) / cols)

                    Layout.fillWidth: true
                    visible: home.filteredProjects.length > 0
                    columns: cols
                    columnSpacing: colGap
                    rowSpacing: 14

                    Repeater {
                        model: home.filteredProjects

                        delegate: Item {
                            id: projCard
                            objectName: "homeRecentCard"
                            required property var modelData
                            readonly property bool fileExists: Boolean(modelData.exists)
                            readonly property string thumbUrl: String(modelData.thumbnailUrl || "")
                            readonly property bool showThumbnail: thumbUrl.length > 0 && thumbImage.status === Image.Ready

                            Layout.preferredWidth: recentGrid.cardW
                            Layout.preferredHeight: 204

                            // Card base surface inset 1px inside the border overlay
                            Rectangle {
                                anchors.fill: parent
                                anchors.margins: 1
                                radius: 9
                                color: cardHover.hovered ? Theme.bgHover : Theme.bgPanel
                            }

                            HoverHandler { id: cardHover }

                            MouseArea {
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                enabled: !home.workspace.project.isFileIoBusy
                                onClicked: home.requestOpenRecentProject(String(projCard.modelData.path || ""))
                            }

                            ColumnLayout {
                                anchors.fill: parent
                                anchors.margins: 1
                                spacing: 0

                                // CapCut-style full-bleed preview thumbnail header (no inner wireframe border)
                                Rectangle {
                                    id: thumbArea
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 132
                                    topLeftRadius: 9
                                    topRightRadius: 9
                                    bottomLeftRadius: 0
                                    bottomRightRadius: 0
                                    color: Theme.bgRecessed

                                    gradient: Gradient {
                                        GradientStop { position: 0.0; color: cardHover.hovered ? "#303030" : "#262626" }
                                        GradientStop { position: 1.0; color: cardHover.hovered ? "#222222" : "#1C1C1C" }
                                    }

                                    // Rounded mask matching the top corners of the card
                                    Rectangle {
                                        id: thumbMask
                                        anchors.fill: parent
                                        topLeftRadius: 9
                                        topRightRadius: 9
                                        bottomLeftRadius: 0
                                        bottomRightRadius: 0
                                        visible: false
                                        layer.enabled: true
                                    }

                                    // Real rendered project preview frame (full-bleed crop)
                                    Image {
                                        id: thumbImage
                                        objectName: "homeRecentThumbImage"
                                        anchors.fill: parent
                                        source: projCard.thumbUrl
                                        fillMode: Image.PreserveAspectCrop
                                        asynchronous: true
                                        cache: false
                                        smooth: true
                                        mipmap: true
                                        visible: false
                                    }

                                    MultiEffect {
                                        anchors.fill: parent
                                        source: thumbImage
                                        maskEnabled: true
                                        maskSource: thumbMask
                                        visible: projCard.showThumbnail
                                    }

                                    // Subtle top scrim so badge and remove button read crisply on bright previews
                                    Rectangle {
                                        anchors.top: parent.top
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        height: 44
                                        topLeftRadius: 9
                                        topRightRadius: 9
                                        visible: projCard.showThumbnail
                                        gradient: Gradient {
                                            GradientStop { position: 0.0; color: cardHover.hovered ? "#800B0D11" : "#590B0D11" }
                                            GradientStop { position: 1.0; color: "#000B0D11" }
                                        }
                                    }

                                    // Subtle bottom scrim so duration pill and Missing badge stay legible
                                    Rectangle {
                                        anchors.bottom: parent.bottom
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        height: 44
                                        visible: projCard.showThumbnail
                                        gradient: Gradient {
                                            GradientStop { position: 0.0; color: "#000B0D11" }
                                            GradientStop { position: 1.0; color: "#730B0D11" }
                                        }
                                    }

                                    // Clean minimal center icon:
                                    // - without thumbnail: soft centered icon (NO inner bordered rectangle)
                                    // - with thumbnail: subtle circular play badge shown only on hover
                                    Rectangle {
                                        anchors.centerIn: parent
                                        visible: !projCard.showThumbnail || (cardHover.hovered && projCard.fileExists)
                                        width: projCard.showThumbnail ? 38 : 34
                                        height: projCard.showThumbnail ? 38 : 34
                                        radius: 19
                                        color: projCard.showThumbnail
                                               ? "#A80B0D11"
                                               : (projCard.fileExists ? "#1FFFFFFF" : "#24F59E0B")

                                        StudioIcon {
                                            anchors.centerIn: parent
                                            anchors.horizontalCenterOffset: projCard.fileExists ? 1 : 0
                                            name: projCard.fileExists ? "play" : "warning"
                                            size: 16
                                            iconColor: projCard.fileExists
                                                       ? (projCard.showThumbnail ? "#FFFFFF" : (cardHover.hovered ? Theme.textPrimary : Theme.textMuted))
                                                       : Theme.warning
                                        }
                                    }

                                    // Top-left resolution badge
                                    Rectangle {
                                        anchors.top: parent.top
                                        anchors.left: parent.left
                                        anchors.margins: 8
                                        height: 18
                                        width: resTxt.implicitWidth + 10
                                        radius: 4
                                        color: "#CC0B0D11"
                                        border.color: "#33FFFFFF"
                                        border.width: 1

                                        Text {
                                            id: resTxt
                                            anchors.centerIn: parent
                                            text: String(projCard.modelData.resolutionText || "16:9")
                                            color: Theme.textPrimary
                                            font.family: Theme.fontMono
                                            font.pixelSize: 9
                                        }
                                    }

                                    // Top-right remove-from-list button (red background, white X, asks confirmation)
                                    AbstractButton {
                                        id: rmBtn
                                        objectName: "homeRecentRemoveBtn"
                                        anchors.top: parent.top
                                        anchors.right: parent.right
                                        anchors.margins: 8
                                        width: 24
                                        height: 24
                                        z: 5
                                        visible: cardHover.hovered || rmBtn.hovered
                                        hoverEnabled: true

                                        ToolTip.visible: rmBtn.hovered
                                        ToolTip.delay: 300
                                        ToolTip.text: "Remove from recent list"

                                        background: Rectangle {
                                            radius: Theme.radiusControl
                                            color: rmBtn.down ? "#B91C1C" : (rmBtn.hovered ? "#EF4444" : "#DC2626")
                                            border.width: 1
                                            border.color: rmBtn.hovered ? "#FCA5A5" : "#B91C1C"
                                            antialiasing: true
                                        }

                                        contentItem: Item {
                                            StudioIcon {
                                                anchors.centerIn: parent
                                                name: "close"
                                                size: 12
                                                strokeWidth: 2.0
                                                iconColor: "#FFFFFF"
                                            }
                                        }

                                        MouseArea {
                                            anchors.fill: parent
                                            cursorShape: Qt.PointingHandCursor
                                            acceptedButtons: Qt.NoButton
                                        }

                                        onClicked: {
                                            home.pendingRemovePath = String(projCard.modelData.path || "")
                                            home.pendingRemoveName = String(projCard.modelData.name || "Untitled Project")
                                            removeRecentDialog.open()
                                        }
                                    }

                                    // Bottom-left Missing badge (only if file moved or deleted)
                                    Rectangle {
                                        anchors.bottom: parent.bottom
                                        anchors.left: parent.left
                                        anchors.margins: 8
                                        visible: !projCard.fileExists
                                        height: 18
                                        width: missTxt.implicitWidth + 10
                                        radius: 4
                                        color: Theme.warningSubtle
                                        border.color: Theme.warning
                                        border.width: 1

                                        Text {
                                            id: missTxt
                                            anchors.centerIn: parent
                                            text: "Missing"
                                            color: "#FDE68A"
                                            font.family: Theme.fontUi
                                            font.pixelSize: 9
                                            font.weight: Font.DemiBold
                                        }
                                    }

                                    // Bottom-right duration pill
                                    Rectangle {
                                        anchors.bottom: parent.bottom
                                        anchors.right: parent.right
                                        anchors.margins: 8
                                        height: 18
                                        width: durTxt.implicitWidth + 10
                                        radius: 4
                                        color: "#CC0B0D11"
                                        border.color: "#33FFFFFF"
                                        border.width: 1

                                        Text {
                                            id: durTxt
                                            anchors.centerIn: parent
                                            text: String(projCard.modelData.durationText || "00:00")
                                            color: Theme.textPrimary
                                            font.family: Theme.fontMono
                                            font.pixelSize: 9
                                        }
                                    }

                                    Rectangle {
                                        anchors.bottom: parent.bottom
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        height: 1
                                        color: Theme.divider
                                    }
                                }

                                // Metadata Footer (rounded bottom corners, cohesive hover surface)
                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.fillHeight: true
                                    topLeftRadius: 0
                                    topRightRadius: 0
                                    bottomLeftRadius: 9
                                    bottomRightRadius: 9
                                    color: cardHover.hovered ? Theme.bgHover : Theme.bgPanel

                                    ColumnLayout {
                                        anchors.fill: parent
                                        anchors.leftMargin: 12
                                        anchors.rightMargin: 12
                                        anchors.topMargin: 10
                                        anchors.bottomMargin: 10
                                        spacing: 3

                                        Text {
                                            Layout.fillWidth: true
                                            text: String(projCard.modelData.name || "Untitled Project")
                                            textFormat: Text.PlainText
                                            color: Theme.textPrimary
                                            font.family: Theme.fontUi
                                            font.pixelSize: 13
                                            font.weight: Font.DemiBold
                                            elide: Text.ElideRight
                                        }

                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 8

                                            Text {
                                                Layout.fillWidth: true
                                                text: String(projCard.modelData.folder || "")
                                                textFormat: Text.PlainText
                                                color: Theme.textMuted
                                                font.family: Theme.fontUi
                                                font.pixelSize: 10
                                                elide: Text.ElideMiddle
                                            }

                                            Text {
                                                text: String(projCard.modelData.lastOpenedText || "")
                                                color: Theme.textSecondary
                                                font.family: Theme.fontUi
                                                font.pixelSize: 10
                                            }
                                        }
                                    }
                                }
                            }

                            // Crisp uniform border overlay painted above inner surfaces on all 4 sides & corners
                            Rectangle {
                                objectName: "homeRecentCardBorder"
                                anchors.fill: parent
                                z: 10
                                color: "transparent"
                                radius: 10
                                border.width: 1
                                border.color: cardHover.hovered
                                              ? (projCard.fileExists ? Theme.accent : Theme.warning)
                                              : Theme.borderSubtle
                                antialiasing: true
                            }
                        }
                    }
                }

                // -------------------------------------------------
                // CLEAN EMPTY STATE
                // -------------------------------------------------
                Rectangle {
                    objectName: "homeEmptyState"
                    Layout.fillWidth: true
                    Layout.preferredHeight: 196
                    visible: home.filteredProjects.length === 0
                    radius: 12
                    color: Theme.bgPanel
                    border.color: Theme.borderSubtle
                    border.width: 1

                    ColumnLayout {
                        anchors.centerIn: parent
                        spacing: 10

                        Rectangle {
                            Layout.alignment: Qt.AlignHCenter
                            width: 46
                            height: 46
                            radius: 12
                            color: Theme.bgElevated
                            border.color: Theme.borderSubtle
                            border.width: 1

                            StudioIcon {
                                anchors.centerIn: parent
                                name: home.searchQuery.trim().length > 0 ? "search" : "media"
                                size: 20
                                iconColor: Theme.textMuted
                            }
                        }

                        Text {
                            Layout.alignment: Qt.AlignHCenter
                            text: home.searchQuery.trim().length > 0
                                  ? "No matching projects"
                                  : "No recent projects yet"
                            color: Theme.textPrimary
                            font.family: Theme.fontUi
                            font.pixelSize: 14
                            font.weight: Font.DemiBold
                        }

                        Text {
                            Layout.alignment: Qt.AlignHCenter
                            visible: home.searchQuery.trim().length > 0
                            text: "Try a different project name or folder."
                            color: Theme.textMuted
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.sizeBody
                        }
                    }
                }
            }
        }
    }

    // Overflow menu for secondary recent-projects actions
    Menu {
        id: recentMoreMenu
        objectName: "homeRecentMoreMenu"
        width: 224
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

        StudioMenuItem {
            objectName: "homeRemoveMissingMenuItem"
            text: home.workspace.recentProjects.missingCount > 0
                  ? "Remove Missing (" + home.workspace.recentProjects.missingCount + ")"
                  : "Remove Missing"
            enabled: home.workspace.recentProjects.missingCount > 0
            onTriggered: home.workspace.recentProjects.removeMissing()
        }

        MenuSeparator {
            topPadding: 4
            bottomPadding: 4
            leftPadding: 6
            rightPadding: 6
            contentItem: Rectangle {
                implicitHeight: 1
                color: Theme.divider
            }
        }

        StudioMenuItem {
            objectName: "homeClearRecentMenuItem"
            text: "Clear Recent List..."
            enabled: home.workspace.recentProjects.count > 0
            onTriggered: clearRecentDialog.open()
        }
    }

    // Confirmation dialog before removing a single project from recent history
    StudioDialog {
        id: removeRecentDialog
        objectName: "homeRemoveRecentDialog"
        width: 420
        iconName: "trash"
        title: "Remove from recent projects?"

        Text {
            Layout.fillWidth: true
            text: "Remove \"" + home.pendingRemoveName + "\" from this list. Your project file on disk will not be deleted."
            textFormat: Text.PlainText
            color: Theme.textSecondary
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeBody
            wrapMode: Text.WordWrap
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 4
            spacing: 8

            Item { Layout.fillWidth: true }

            StudioButton {
                objectName: "homeRemoveRecentCancelBtn"
                text: "Cancel"
                controlHeight: 30
                onClicked: removeRecentDialog.close()
            }

            StudioButton {
                objectName: "homeRemoveRecentConfirmBtn"
                text: "Remove"
                danger: true
                controlHeight: 30
                onClicked: {
                    home.workspace.recentProjects.remove(home.pendingRemovePath)
                    removeRecentDialog.close()
                }
            }
        }
    }

    // Confirmation dialog before clearing recent projects history
    StudioDialog {
        id: clearRecentDialog
        objectName: "homeClearRecentDialog"
        width: 420
        iconName: "trash"
        title: "Clear recent projects list?"

        Text {
            Layout.fillWidth: true
            text: home.workspace.recentProjects.count === 1
                  ? "Remove 1 project from this list. Your project file on disk will not be deleted."
                  : "Remove all " + home.workspace.recentProjects.count + " projects from this list. Your project files on disk will not be deleted."
            textFormat: Text.PlainText
            color: Theme.textSecondary
            font.family: Theme.fontUi
            font.pixelSize: Theme.sizeBody
            wrapMode: Text.WordWrap
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 4
            spacing: 8

            Item { Layout.fillWidth: true }

            StudioButton {
                objectName: "homeClearRecentCancelBtn"
                text: "Cancel"
                controlHeight: 30
                onClicked: clearRecentDialog.close()
            }

            StudioButton {
                objectName: "homeClearRecentConfirmBtn"
                text: "Clear List"
                danger: true
                controlHeight: 30
                onClicked: {
                    home.workspace.recentProjects.clearAll()
                    clearRecentDialog.close()
                }
            }
        }
    }
}
