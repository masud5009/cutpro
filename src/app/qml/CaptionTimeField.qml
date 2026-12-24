import QtQuick
import CutPro.App

// A time in seconds, shown and typed as minutes:seconds ("1:02.50" or "62.5").
StudioTextField {
    id: root
    required property double seconds
    signal timeEntered(double newSeconds)

    function timeText(seconds) {
        var hundredths = Math.round(seconds * 100)
        var minutes = Math.floor(hundredths / 6000)
        var rest = (hundredths % 6000) / 100
        return minutes + ":" + (rest < 10 ? "0" : "") + rest.toFixed(2)
    }
    // "1:02.5" or "62.5"; NaN when it is neither
    function parseTime(text) {
        var parts = text.trim().replace(",", ".").split(":")
        var seconds = 0
        for (var i = 0; i < parts.length; ++i) {
            if (parts[i].length === 0) return NaN
            seconds = seconds * 60 + Number(parts[i])
        }
        return seconds
    }

    mono: true
    implicitWidth: 62
    implicitHeight: 20
    leftPadding: 5
    rightPadding: 5
    font.pixelSize: Theme.sizeMicro
    text: root.timeText(root.seconds)
    onSecondsChanged: root.text = root.timeText(root.seconds)
    onEditingFinished: {
        var entered = root.parseTime(root.text)
        if (!isNaN(entered) && Math.abs(entered - root.seconds) > 0.004) {
            root.timeEntered(entered)
        }
        // A time that was refused or adjusted does not stay in the field
        root.text = root.timeText(root.seconds)
    }
}
