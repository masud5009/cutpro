pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import CutPro.App

Popup {
    id: dashboard
    objectName: "cacheDashboard"
    required property var workspace
    readonly property var monitor: workspace.performance
    readonly property bool playing: workspace.playback.isPlaying
    readonly property bool occupied: playing || monitor.makingRoom
    readonly property bool hasCachedData: monitor.cacheRows.some(row => row.used > 0)

    function amount(bytes) {
        if (bytes > 0 && bytes < 104858)
            return "<0.1"
        return (bytes / 1048576).toFixed(bytes % 1048576 === 0 ? 0 : 1)
    }

    modal: true
    focus: true
    padding: 20
    width: Math.min(460, parent ? parent.width - 24 : 460)
    onOpened: monitor.watchCaches(true)
    onClosed: monitor.watchCaches(false)
    Overlay.modal: Rectangle { color: "#A806080C" }
    background: Rectangle {
        radius: Theme.radiusModal
        color: Theme.bgPopup
        border.color: Theme.borderStrong
    }

    component Caption: Text {
        font.family: Theme.fontUi
        font.pixelSize: Theme.sizeBody
        color: Theme.textSecondary
    }

    component Meter: ColumnLayout {
        required property string label
        required property real used
        required property real limit
        property bool total: false
        id: meter
        Layout.fillWidth: true
        spacing: 6
        RowLayout {
            Layout.fillWidth: true
            Caption {
                Layout.fillWidth: true
                text: meter.label
                color: Theme.textPrimary
                font.weight: meter.total ? Font.DemiBold : Font.Normal
            }
            Caption {
                font.family: Theme.fontMono
                text: (meter.total && !meter.used ? "Reading..." : dashboard.amount(meter.used))
                      + " / " + dashboard.amount(meter.limit) + " MiB"
            }
        }
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: meter.total ? 7 : 4
            radius: height / 2
            color: Theme.bgActive
            Rectangle {
                height: parent.height
                radius: parent.radius
                width: parent.width * (meter.limit > 0 ? Math.min(1, meter.used / meter.limit) : 0)
                color: meter.total ? (dashboard.monitor.memoryLevel > 0 ? Theme.warning : Theme.accent) : Theme.teal
            }
        }
    }

    contentItem: ColumnLayout {
        Accessible.role: Accessible.Dialog
        Accessible.name: "Memory and Caches"
        spacing: 14
        RowLayout {
            Layout.fillWidth: true
            Caption {
                text: "Memory and Caches"
                font.pixelSize: Theme.sizeHeading
                font.weight: Font.DemiBold
                color: Theme.textPrimary
                Layout.fillWidth: true
            }
            StudioIconButton {
                iconName: "close"
                buttonSize: 26
                tooltipText: "Close"
                onClicked: dashboard.close()
            }
        }
        Meter {
            total: true
            label: "CutPro including graphics"
            used: dashboard.monitor.usedBytes
            limit: dashboard.monitor.ceilingBytes
        }
        Caption {
            text: dashboard.monitor.makingRoom ? "Cache limits reduced for background work"
                  : dashboard.monitor.memoryLevel === 2 ? "Very low memory. Cache limits reduced."
                  : dashboard.monitor.memoryLevel === 1 ? "Low memory. Cache limits reduced."
                  : "Normal memory pressure"
            color: dashboard.monitor.memoryLevel > 0 ? Theme.warning : Theme.textSecondary
        }
        Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.divider }
        RowLayout {
            Layout.fillWidth: true
            Caption { text: "Preview RAM"; font.weight: Font.DemiBold; Layout.fillWidth: true }
            Caption { text: "Used / Limit" }
        }
        Repeater {
            model: dashboard.monitor.cacheRows
            delegate: Meter {
                required property var modelData
                label: modelData.label
                used: modelData.used
                limit: modelData.limit
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Caption { text: "GPU texture retention limit"; Layout.fillWidth: true }
            Caption { text: dashboard.amount(dashboard.monitor.textureBudget) + " MiB"; font.family: Theme.fontMono }
        }
        Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.divider }
        Caption {
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            text: dashboard.playing ? "Pause playback before clearing preview RAM."
                  : dashboard.monitor.makingRoom ? "Wait for background work to finish before clearing."
                  : !dashboard.monitor.cacheRows.length ? "Reading preview memory..."
                  : !dashboard.hasCachedData ? "Preview RAM caches are empty."
                  : "Clearing keeps the current picture and all files on disk."
        }
        RowLayout {
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            StudioButton {
                visible: dashboard.playing
                text: "Pause"
                onClicked: dashboard.workspace.playback.pause()
            }
            StudioButton {
                objectName: "clearPreviewRam"
                text: dashboard.monitor.clearing ? "Clearing..." : "Clear preview RAM"
                enabled: !dashboard.occupied && !dashboard.monitor.clearing && dashboard.hasCachedData
                onClicked: dashboard.monitor.clearPreviewCaches()
            }
            StudioButton { text: "Done"; primary: true; onClicked: dashboard.close() }
        }
    }
}
