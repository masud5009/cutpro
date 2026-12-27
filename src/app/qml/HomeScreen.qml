import QtQuick
import QtQuick.Controls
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

    readonly property var presetOptions: [
        { id: "16x9_1080p", label: "16:9",  detail: "1080p" },
        { id: "9x16_1080p", label: "9:16",  detail: "Vertical" },
        { id: "1x1_1080",   label: "1:1",   detail: "Square" },
        { id: "16x9_4k",    label: "16:9",  detail: "4K" }
    ]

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

    function selectedPresetSummary() {
        for (var i = 0; i < presetOptions.length; ++i) {
            if (presetOptions[i].id === selectedPresetId) {
                return presetOptions[i].label + " · " + presetOptions[i].detail + " · 30 fps"
            }
        }
        return "16:9 · 1080p · 30 fps"
    }

    color: Theme.bgCanvas

    // Subtle ambient studio backdrop glow behind the hero area
    Rectangle {
        anchors.top: parent.top
        anchors.horizontalCenter: parent.horizontalCenter
        width: Math.min(parent.width, 1280)
        height: 360
        gradient: Gradient {
            GradientStop { position: 0.0; color: "#1A2563EB" }
            GradientStop { position: 1.0; color: "#000B0D11" }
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
            color: "#D912151C"
            border.color: Theme.divider
            border.width: 1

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
                        GradientStop { position: 0.0; color: "#3B82F6" }
                        GradientStop { position: 1.0; color: "#1D4ED8" }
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
            border.color: Theme.accentBorder
            border.width: 1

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
            border.color: Theme.warning
            border.width: 1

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
                        Layout.preferredHeight: 152
                        radius: 12
                        clip: true
                        border.width: createHeroHover.hovered ? 1.5 : 1
                        border.color: createHeroHover.hovered ? "#7CB0FF" : "#3B6FD4"

                        gradient: Gradient {
                            orientation: Gradient.Horizontal
                            GradientStop { position: 0.0; color: createHeroHover.hovered ? "#2563EB" : "#1E4FC2" }
                            GradientStop { position: 0.58; color: createHeroHover.hovered ? "#1D4ED8" : "#173A8C" }
                            GradientStop { position: 1.0; color: createHeroHover.hovered ? "#172E6E" : "#132347" }
                        }

                        HoverHandler { id: createHeroHover }

                        // Click anywhere on the card (outside the ratio chips) to create & enter editor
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
                                Layout.preferredWidth: 58
                                Layout.preferredHeight: 58
                                radius: 14
                                color: "#2EFFFFFF"
                                border.color: "#55FFFFFF"
                                border.width: 1

                                StudioIcon {
                                    anchors.centerIn: parent
                                    name: "plus"
                                    size: 26
                                    iconColor: "#FFFFFF"
                                    strokeWidth: 2.2
                                }
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 6

                                Text {
                                    text: "Create New Project"
                                    color: "#FFFFFF"
                                    font.family: Theme.fontUi
                                    font.pixelSize: 22
                                    font.weight: Font.Bold
                                }

                                Text {
                                    text: "Start with a fresh timeline  ·  " + home.selectedPresetSummary()
                                    color: "#DBEAFE"
                                    font.family: Theme.fontUi
                                    font.pixelSize: Theme.sizeBody
                                    elide: Text.ElideRight
                                    Layout.fillWidth: true
                                }

                                // Quick Canvas Aspect Ratio Chips (stay clickable without triggering card create)
                                RowLayout {
                                    Layout.topMargin: 4
                                    spacing: 6

                                    Repeater {
                                        model: home.presetOptions
                                        delegate: Rectangle {
                                            id: ratioChip
                                            required property var modelData
                                            readonly property bool active: home.selectedPresetId === modelData.id
                                            height: 24
                                            width: ratioRow.implicitWidth + 16
                                            radius: 12
                                            color: active ? "#FFFFFF" : (chipHov.hovered ? "#38FFFFFF" : "#22FFFFFF")
                                            border.width: 1
                                            border.color: active ? "#FFFFFF" : "#38FFFFFF"

                                            HoverHandler { id: chipHov }

                                            RowLayout {
                                                id: ratioRow
                                                anchors.centerIn: parent
                                                spacing: 4
                                                Text {
                                                    text: ratioChip.modelData.label
                                                    color: ratioChip.active ? "#1E3A8A" : "#FFFFFF"
                                                    font.family: Theme.fontMono
                                                    font.pixelSize: 10
                                                    font.weight: Font.Bold
                                                }
                                                Text {
                                                    text: ratioChip.modelData.detail
                                                    color: ratioChip.active ? "#2563EB" : "#DBEAFE"
                                                    font.family: Theme.fontUi
                                                    font.pixelSize: 10
                                                    font.weight: Font.Medium
                                                }
                                            }

                                            MouseArea {
                                                anchors.fill: parent
                                                cursorShape: Qt.PointingHandCursor
                                                onClicked: function(mouse) {
                                                    mouse.accepted = true
                                                    home.selectedPresetId = ratioChip.modelData.id
                                                }
                                            }
                                        }
                                    }
                                }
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
                                    iconColor: createHeroHover.hovered ? "#1D4ED8" : "#FFFFFF"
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
                        Layout.preferredHeight: 152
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

                        ColumnLayout {
                            anchors.fill: parent
                            anchors.margins: 22
                            spacing: 8

                            Rectangle {
                                width: 42
                                height: 42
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

                            Item { Layout.fillHeight: true }

                            Text {
                                text: "Open Project"
                                color: Theme.textPrimary
                                font.family: Theme.fontUi
                                font.pixelSize: 15
                                font.weight: Font.DemiBold
                            }

                            Text {
                                text: "Browse a .cutpro file"
                                color: Theme.textSecondary
                                font.family: Theme.fontUi
                                font.pixelSize: Theme.sizeSection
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

                    StudioButton {
                        objectName: "homeClearRecentBtn"
                        visible: home.workspace.recentProjects.count > 0
                        controlHeight: 28
                        fontPixelSize: Theme.sizeSection
                        text: "Clear List"
                        onClicked: home.workspace.recentProjects.clearAll()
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
                    readonly property real cardW: (contentColumn.width - colGap * (cols - 1)) / cols

                    Layout.fillWidth: true
                    visible: home.filteredProjects.length > 0
                    columns: cols
                    columnSpacing: colGap
                    rowSpacing: 14

                    Repeater {
                        model: home.filteredProjects

                        delegate: Rectangle {
                            id: projCard
                            objectName: "homeRecentCard"
                            required property var modelData
                            readonly property bool fileExists: Boolean(modelData.exists)
                            readonly property int projW: Math.max(1, Number(modelData.width || 1920))
                            readonly property int projH: Math.max(1, Number(modelData.height || 1080))
                            readonly property real projAspect: projW / projH

                            Layout.preferredWidth: recentGrid.cardW
                            Layout.preferredHeight: 196
                            radius: 10
                            color: cardHover.hovered ? Theme.bgHover : Theme.bgPanel
                            border.width: 1
                            border.color: cardHover.hovered
                                          ? (projCard.fileExists ? Theme.accent : Theme.warning)
                                          : Theme.borderSubtle
                            clip: true

                            HoverHandler { id: cardHover }

                            MouseArea {
                                anchors.fill: parent
                                cursorShape: Qt.PointingHandCursor
                                enabled: !home.workspace.project.isFileIoBusy
                                onClicked: home.requestOpenRecentProject(String(projCard.modelData.path || ""))
                            }

                            ColumnLayout {
                                anchors.fill: parent
                                spacing: 0

                                // Thumbnail-style Aspect Frame Preview Header
                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 122
                                    color: Theme.bgRecessed
                                    clip: true

                                    gradient: Gradient {
                                        GradientStop { position: 0.0; color: "#151B28" }
                                        GradientStop { position: 1.0; color: "#0D1119" }
                                    }

                                    // Proportional miniature canvas wireframe
                                    Rectangle {
                                        anchors.centerIn: parent
                                        readonly property real maxW: parent.width - 56
                                        readonly property real maxH: parent.height - 34
                                        width: (maxW / maxH > projCard.projAspect)
                                               ? maxH * projCard.projAspect
                                               : maxW
                                        height: (maxW / maxH > projCard.projAspect)
                                                ? maxH
                                                : maxW / projCard.projAspect
                                        radius: 4
                                        color: projCard.fileExists ? "#1B2436" : "#221D16"
                                        border.width: 1
                                        border.color: cardHover.hovered
                                                      ? (projCard.fileExists ? Theme.accent : Theme.warning)
                                                      : Theme.borderStrong

                                        StudioIcon {
                                            anchors.centerIn: parent
                                            name: projCard.fileExists ? "play" : "warning"
                                            size: 16
                                            iconColor: projCard.fileExists
                                                       ? (cardHover.hovered ? Theme.accent : Theme.textMuted)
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
                                        border.color: Theme.borderSubtle
                                        border.width: 1

                                        Text {
                                            id: resTxt
                                            anchors.centerIn: parent
                                            text: String(projCard.modelData.resolutionText || "16:9")
                                            color: Theme.textSecondary
                                            font.family: Theme.fontMono
                                            font.pixelSize: 9
                                        }
                                    }

                                    // Top-right remove-from-list icon (shown on hover)
                                    StudioIconButton {
                                        anchors.top: parent.top
                                        anchors.right: parent.right
                                        anchors.margins: 6
                                        visible: cardHover.hovered || rmBtn.hovered
                                        id: rmBtn
                                        iconName: "close"
                                        buttonSize: 22
                                        iconSize: 12
                                        subtle: false
                                        tooltipText: "Remove from recent list"
                                        onClicked: home.workspace.recentProjects.remove(String(projCard.modelData.path || ""))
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

                                // Metadata Footer
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    Layout.fillHeight: true
                                    Layout.leftMargin: 12
                                    Layout.rightMargin: 12
                                    Layout.topMargin: 10
                                    Layout.bottomMargin: 10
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
                            text: home.searchQuery.trim().length > 0
                                  ? "Try a different project name or folder."
                                  : "Create a new project or open an existing .cutpro file to get started."
                            color: Theme.textMuted
                            font.family: Theme.fontUi
                            font.pixelSize: Theme.sizeBody
                        }
                    }
                }
            }
        }
    }
}
