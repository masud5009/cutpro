import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

Rectangle {
    id: panel
    required property var workspace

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

    DropArea {
        anchors.fill: parent
        onDropped: function(drop) {
            if (drop.hasUrls) {
                panel.workspace.mediaBin.importUrls(drop.urls)
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 10
        spacing: 8

        RowLayout {
            Layout.fillWidth: true
            spacing: 6

            Text {
                text: "Media Bin (" + panel.workspace.mediaBin.count + ")"
                color: "#E5E7EB"
                font.pixelSize: 13
                font.weight: Font.DemiBold
                Layout.fillWidth: true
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

        Button {
            Layout.fillWidth: true
            implicitHeight: 32
            text: panel.workspace.mediaBin.busyImporting ? "Importing & Probing..." : "+ Import Media"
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

                    width: assetList.width
                    height: 76
                    radius: 6
                    color: cardHover.hovered ? "#1B202C" : "#161A24"
                    border.color: "#272D3D"
                    border.width: 1

                    HoverHandler { id: cardHover }

                    RowLayout {
                        anchors.fill: parent
                        anchors.margins: 6
                        spacing: 8

                        Rectangle {
                            Layout.preferredWidth: 96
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

                            Text {
                                Layout.fillWidth: true
                                text: card.name
                                color: "#F3F4F6"
                                font.pixelSize: 12
                                font.weight: Font.Medium
                                elide: Text.ElideMiddle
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
                                    implicitWidth: 48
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
                                    onClicked: panel.workspace.timeline.addAssetToTimeline(card.assetId, "", -1.0)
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
}
