import QtQuick
import QtQuick.Shapes
import CutPro.App

// Crisp GPU CurveRenderer monochrome vector icon primitive (`assets/icons/<name>.svg`).
// Zero offscreen FBO allocations, arbitrary state tinting, and crisp fractional scaling.
Item {
    id: root
    property string name: "plus"
    property int size: 16
    property color iconColor: Theme.textSecondary
    property real strokeWidth: 1.75
    property bool filled: false

    implicitWidth: root.size
    implicitHeight: root.size
    width: root.size
    height: root.size

    function svgPathFor(iconId) {
        switch (iconId) {
        case "cutpro-logo":     return "M 17 7 A 7.5 7.5 0 1 0 17 17 M 11 8.5 L 17.5 11.4 L 11 13.7 Z M 11 15.6 L 17.2 13.4 L 11 16.5 Z"
        case "home":            return "M 3.5 11 L 12 3.5 L 20.5 11 M 6 9.5 L 6 20 L 18 20 L 18 9.5 M 10 20 L 10 14 L 14 14 L 14 20"
        case "cloud-up":        return "M 7.5 18 L 17.5 18 C 19.7 18 21.5 16.2 21.5 14 C 21.5 12 20 10.3 18 10 C 17.4 6.6 14.5 4 11 4 C 7.2 4 4.1 6.9 3.9 10.6 C 2.3 11.4 1.5 13 1.5 14.6 C 1.5 16.5 3.1 18 5 18 L 7.5 18 M 12 19 L 12 11 M 9 14 L 12 11 L 15 14"
        case "media":           return "M 3 7 L 21 7 L 21 19 L 3 19 Z M 3 7 L 5 3 L 19 3 L 21 7 M 8 3 L 10 7 M 14 3 L 16 7 M 10 10.5 L 15 13 L 10 15.5 Z"
        case "image":           return "M 3 5 L 21 5 L 21 19 L 3 19 Z M 3 16 L 8.5 11 L 13 15 L 16 12.5 L 21 17 M 15 8.5 L 16.5 8.5"
        case "brush":           return "M 20 4 L 11 13 M 20 4 L 13 15 L 9 11 Z M 9 13 C 5 13 6 18 3 19 C 7 21 12 19 11 15"
        case "text":            return "M 4 6 L 4 4 L 20 4 L 20 6 M 12 4 L 12 20 M 9 20 L 15 20"
        case "sticker":         return "M 12 3 L 14.2 8.5 L 20 9.2 L 15.6 13.1 L 16.9 19 L 12 15.9 L 7.1 19 L 8.4 13.1 L 4 9.2 L 9.8 8.5 Z"
        case "effects":         return "M 4 20 L 14 10 M 15 4 L 15 7 M 13.5 5.5 L 16.5 5.5 M 19 9 L 19 11 M 18 10 L 20 10 M 9 4 L 9 6 M 8 5 L 10 5"
        case "captions":        return "M 4 6 L 20 6 L 20 18 L 4 18 Z M 10.5 10.2 C 9.7 9.6 8.2 9.8 7.6 10.8 C 7 11.8 7 12.8 7.6 13.6 C 8.2 14.4 9.7 14.6 10.5 13.9 M 16.8 10.2 C 16 9.6 14.5 9.8 13.9 10.8 C 13.3 11.8 13.3 12.8 13.9 13.6 C 14.5 14.4 16 14.6 16.8 13.9"
        case "templates":       return "M 4 4 L 11 4 L 11 11 L 4 11 Z M 13 4 L 20 4 L 20 9 L 13 9 Z M 13 11 L 20 11 L 20 20 L 13 20 Z M 4 13 L 11 13 L 11 20 L 4 20 Z"
        case "plus":            return "M 12 5 L 12 19 M 5 12 L 19 12"
        case "minus":           return "M 5 12 L 19 12"
        case "close":           return "M 6 6 L 18 18 M 18 6 L 6 18"
        case "check":           return "M 5 12.5 L 9.5 17 L 19 7.5"
        case "chevron-down":    return "M 6 9 L 12 15 L 18 9"
        case "chevron-up":      return "M 6 15 L 12 9 L 18 15"
        case "chevron-left":    return "M 15 6 L 9 12 L 15 18"
        case "chevron-right":   return "M 9 6 L 15 12 L 9 18"
        case "search":          return "M 11 5 C 14.3 5 17 7.7 17 11 C 17 14.3 14.3 17 11 17 C 7.7 17 5 14.3 5 11 C 5 7.7 7.7 5 11 5 Z M 15.5 15.5 L 20 20"
        case "folder":          return "M 3 6 L 9 6 L 11 8.5 L 21 8.5 L 21 18.5 L 3 18.5 Z"
        case "folder-plus":     return "M 3 6 L 9 6 L 11 8.5 L 21 8.5 L 21 18.5 L 3 18.5 Z M 12 10.8 L 12 16.2 M 9.3 13.5 L 14.7 13.5"
        case "sort":            return "M 7 5 L 7 19 M 4 16 L 7 19 L 10 16 M 13 6 L 21 6 M 13 11 L 19 11 M 13 16 L 17 16"
        case "undo":            return "M 9 14 L 4 9 L 9 4 M 4 9 L 15 9 C 17.8 9 20 11.2 20 14 C 20 16.8 17.8 19 15 19 L 11 19"
        case "redo":            return "M 15 14 L 20 9 L 15 4 M 20 9 L 9 9 C 6.2 9 4 11.2 4 14 C 4 16.8 6.2 19 9 19 L 13 19"
        case "aspect-ratio":    return "M 3 6 L 21 6 L 21 18 L 3 18 Z M 7 10 L 7 8.5 L 9.5 8.5 M 17 14 L 17 15.5 L 14.5 15.5"
        case "proxy":           return "M 13 3 L 5.5 13.5 L 11.5 13.5 L 10.5 21 L 18.5 10.5 L 12.5 10.5 Z"
        case "scopes":          return "M 12 3 C 17 3 21 7 21 12 C 21 17 17 21 12 21 C 7 21 3 17 3 12 C 3 7 7 3 12 3 Z M 6.5 13 L 9.5 9 L 12.5 15 L 15 11 L 17.5 13"
        case "mixer":           return "M 6 4 L 6 20 M 12 4 L 12 20 M 18 4 L 18 20 M 4 9 L 8 9 M 10 15 L 14 15 M 16 8 L 20 8"
        case "export":          return "M 12 3 L 12 15 M 7.5 7.5 L 12 3 L 16.5 7.5 M 4 14 L 4 19 L 20 19 L 20 14"
        case "play":            return "M 8 5.5 L 18.5 12 L 8 18.5 Z"
        case "pause":           return "M 8 5.5 L 10.5 5.5 L 10.5 18.5 L 8 18.5 Z M 13.5 5.5 L 16 5.5 L 16 18.5 L 13.5 18.5 Z"
        case "skip-start":      return "M 6 6 L 6 18 M 18 6 L 9.5 12 L 18 18 Z"
        case "skip-end":        return "M 18 6 L 18 18 M 6 6 L 14.5 12 L 6 18 Z"
        case "step-back":       return "M 7 6 L 7 18 M 17 7 L 10.5 12 L 17 17"
        case "step-forward":    return "M 17 6 L 17 18 M 7 7 L 13.5 12 L 7 17"
        case "music":            return "M 9 17.5 L 9 5.5 L 19 3.5 L 19 15.5 M 9 17.5 C 9 18.9 7.9 20 6.5 20 C 5.1 20 4 18.9 4 17.5 C 4 16.1 5.1 15 6.5 15 C 7.9 15 9 16.1 9 17.5 Z M 19 15.5 C 19 16.9 17.9 18 16.5 18 C 15.1 18 14 16.9 14 15.5 C 14 14.1 15.1 13 16.5 13 C 17.9 13 19 14.1 19 15.5 Z"
        case "microphone":       return "M 12 3.5 C 13.7 3.5 15 4.8 15 6.5 L 15 11.5 C 15 13.2 13.7 14.5 12 14.5 C 10.3 14.5 9 13.2 9 11.5 L 9 6.5 C 9 4.8 10.3 3.5 12 3.5 Z M 5.5 11.5 C 5.5 15.1 8.4 18 12 18 C 15.6 18 18.5 15.1 18.5 11.5 M 12 18 L 12 21 M 9 21 L 15 21"
        case "stop":             return "M 7 7 L 17 7 L 17 17 L 7 17 Z"
        case "volume":          return "M 5 9.5 L 8.5 9.5 L 13 5.5 L 13 18.5 L 8.5 14.5 L 5 14.5 Z M 16 9 C 17.3 10.3 17.3 13.7 16 15 M 18.5 6.8 C 21 9.5 21 14.5 18.5 17.2"
        case "volume-mute":     return "M 5 9.5 L 8.5 9.5 L 13 5.5 L 13 18.5 L 8.5 14.5 L 5 14.5 Z M 16.5 9.5 L 20.5 14.5 M 20.5 9.5 L 16.5 14.5"
        case "camera":          return "M 4 8 L 7.5 8 L 9 5.5 L 15 5.5 L 16.5 8 L 20 8 L 20 18.5 L 4 18.5 Z M 12 10 C 13.9 10 15.5 11.6 15.5 13.5 C 15.5 15.4 13.9 17 12 17 C 10.1 17 8.5 15.4 8.5 13.5 C 8.5 11.6 10.1 10 12 10 Z"
        case "blur-bg":         return "M 6 6 L 18 6 L 18 18 L 6 18 Z M 3 4 L 21 4 M 3 20 L 21 20 M 3 9 L 4.5 9 M 19.5 9 L 21 9 M 3 15 L 4.5 15 M 19.5 15 L 21 15"
        case "cursor-select":   return "M 6 4 L 6 18.5 L 10.2 14.5 L 13.2 20 L 15.4 18.9 L 12.4 13.4 L 17.5 13.4 Z"
        case "trim-ripple":     return "M 8 5 L 5 5 L 5 19 L 8 19 M 10 12 L 19 12 M 15 8.5 L 19 12 L 15 15.5"
        case "trim-roll":       return "M 12 4 L 12 20 M 4 12 L 9.5 12 M 7 9.5 L 4 12 L 7 14.5 M 14.5 12 L 20 12 M 17 9.5 L 20 12 L 17 14.5"
        case "trim-slip":       return "M 4 6 L 4 18 M 20 6 L 20 18 M 7.5 12 L 16.5 12 M 10 9.5 L 7.5 12 L 10 14.5 M 14 9.5 L 16.5 12 L 14 14.5"
        case "trim-slide":      return "M 7 6 L 17 6 L 17 18 L 7 18 Z M 3 9 L 3 15 M 21 9 L 21 15"
        case "scissors":        return "M 6.5 6.5 C 7.9 6.5 9 7.6 9 9 C 9 10.4 7.9 11.5 6.5 11.5 C 5.1 11.5 4 10.4 4 9 C 4 7.6 5.1 6.5 6.5 6.5 Z M 6.5 13.5 C 7.9 13.5 9 14.6 9 16 C 9 17.4 7.9 18.5 6.5 18.5 C 5.1 18.5 4 17.4 4 16 C 4 14.6 5.1 13.5 6.5 13.5 Z M 19.5 5.5 L 8.5 14.5 M 8.5 10.5 L 19.5 19.5"
        case "trash":           return "M 4.5 7 L 19.5 7 M 9.5 7 L 9.5 4.5 L 14.5 4.5 L 14.5 7 M 6.5 7 L 7.3 19.5 L 16.7 19.5 L 17.5 7 M 10.5 11 L 10.5 16 M 13.5 11 L 13.5 16"
        case "copy":            return "M 9 9 L 19 9 L 19 19 L 9 19 Z M 15 9 L 15 5 L 5 5 L 5 15 L 9 15"
        case "snowflake":       return "M 12 3 L 12 21 M 4.2 7.5 L 19.8 16.5 M 19.8 7.5 L 4.2 16.5 M 9.5 5 L 12 7 L 14.5 5 M 9.5 19 L 12 17 L 14.5 19"
        case "reverse":         return "M 7 8 L 3.5 11.5 L 7 15 M 3.5 11.5 L 16.5 11.5 M 17 9 L 20.5 12.5 L 17 16 M 20.5 12.5 L 11 12.5"
        case "group":           return "M 4 4 L 10.5 4 L 10.5 10.5 L 4 10.5 Z M 13.5 4 L 20 4 L 20 10.5 L 13.5 10.5 Z M 4 13.5 L 10.5 13.5 L 10.5 20 L 4 20 Z M 13.5 13.5 L 20 13.5 L 20 20 L 13.5 20 Z"
        case "ungroup":         return "M 4 4 L 10 4 L 10 10 L 4 10 Z M 14 14 L 20 14 L 20 20 L 14 20 Z M 14 5 L 19 10 M 19 5 L 14 10"
        case "nest":            return "M 12 4 L 20 8.5 L 12 13 L 4 8.5 Z M 4 12.5 L 12 17 L 20 12.5 M 4 16.2 L 12 20.5 L 20 16.2"
        case "adjustment":      return "M 12 4 C 16.4 4 20 7.6 20 12 C 20 16.4 16.4 20 12 20 C 7.6 20 4 16.4 4 12 C 4 7.6 7.6 4 12 4 Z M 12 4 L 12 20 M 12 7 L 18.5 7 M 12 10.5 L 19.8 10.5 M 12 14 L 19.5 14 M 12 17.2 L 17.8 17.2"
        case "stabilize":       return "M 4 8 L 4 5 L 7 5 M 17 5 L 20 5 L 20 8 M 20 16 L 20 19 L 17 19 M 7 19 L 4 19 L 4 16 M 8 9 L 16 9 L 16 15 L 8 15 Z M 12 7 L 12 9 M 12 15 L 12 17"
        case "scene-detect":    return "M 3 6 L 9.5 6 L 9.5 18 L 3 18 Z M 14.5 6 L 21 6 L 21 18 L 14.5 18 Z M 12 3.5 L 12 20.5"
        case "keyframe":        return "M 12 4.5 L 19.5 12 L 12 19.5 L 4.5 12 Z"
        case "curve":           return "M 4 18 C 9 18 9 6 14 6 C 17 6 18.5 9 20 9"
        case "link":            return "M 10 13.5 C 11.2 14.8 13.3 14.8 14.6 13.5 L 17.5 10.6 C 18.8 9.3 18.8 7.2 17.5 5.9 C 16.2 4.6 14.1 4.6 12.8 5.9 L 11.4 7.3 M 14 10.5 C 12.8 9.2 10.7 9.2 9.4 10.5 L 6.5 13.4 C 5.2 14.7 5.2 16.8 6.5 18.1 C 7.8 19.4 9.9 19.4 11.2 18.1 L 12.6 16.7"
        case "unlink":          return "M 10 13.5 L 6.5 17 C 5.2 18.3 5.2 19.5 6.5 20.5 M 14 10.5 L 17.5 7 C 18.8 5.7 18.8 4.5 17.5 3.5 M 5 5 L 19 19"
        case "magnet":          return "M 6 5 L 6 12 C 6 15.3 8.7 18 12 18 C 15.3 18 18 15.3 18 12 L 18 5 M 6 8.5 L 9.5 8.5 M 14.5 8.5 L 18 8.5 M 9.5 5 L 9.5 12 C 9.5 13.4 10.6 14.5 12 14.5 C 13.4 14.5 14.5 13.4 14.5 12 L 14.5 5"
        case "lock":            return "M 6 11 L 18 11 L 18 19.5 L 6 19.5 Z M 8.5 11 L 8.5 7.8 C 8.5 5.9 10.1 4.3 12 4.3 C 13.9 4.3 15.5 5.9 15.5 7.8 L 15.5 11"
        case "unlock":          return "M 6 11 L 18 11 L 18 19.5 L 6 19.5 Z M 8.5 11 L 8.5 7.8 C 8.5 5.9 10.1 4.3 12 4.3 C 13.6 4.3 14.9 5.3 15.3 6.8"
        case "sync":            return "M 19 8 C 17.6 5.5 14.9 4 12 4 C 8.1 4 4.8 6.8 4.1 10.5 M 4 6 L 4 10.5 L 8.5 10.5 M 5 16 C 6.4 18.5 9.1 20 12 20 C 15.9 20 19.2 17.2 19.9 13.5 M 20 18 L 20 13.5 L 15.5 13.5"
        case "eye":             return "M 2.5 12 C 4.8 7.5 8.2 5.5 12 5.5 C 15.8 5.5 19.2 7.5 21.5 12 C 19.2 16.5 15.8 18.5 12 18.5 C 8.2 18.5 4.8 16.5 2.5 12 Z M 12 9.5 C 13.4 9.5 14.5 10.6 14.5 12 C 14.5 13.4 13.4 14.5 12 14.5 C 10.6 14.5 9.5 13.4 9.5 12 C 9.5 10.6 10.6 9.5 12 9.5 Z"
        case "eye-off":         return "M 4 4 L 20 20 M 9.9 5.8 C 10.6 5.6 11.3 5.5 12 5.5 C 15.8 5.5 19.2 7.5 21.5 12 C 20.6 13.8 19.5 15.2 18.2 16.3 M 6.2 8 C 4.7 9.1 3.5 10.4 2.5 12 C 4.8 16.5 8.2 18.5 12 18.5 C 13.4 18.5 14.8 18.2 16 17.6"
        case "flip-h":          return "M 12 4 L 12 20 M 4 17 L 9.5 7 L 9.5 17 Z M 20 17 L 14.5 7 L 14.5 17 Z"
        case "flip-v":          return "M 4 12 L 20 12 M 7 4 L 17 9.5 L 7 9.5 Z M 7 20 L 17 14.5 L 7 14.5 Z"
        case "pipette":         return "M 14.5 5.5 L 18.5 9.5 M 16 4 C 17.1 2.9 18.9 2.9 20 4 C 21.1 5.1 21.1 6.9 20 8 L 10.5 17.5 L 5 19 L 6.5 13.5 Z"
        case "pen-tool":        return "M 12 19 L 19 12 L 21.5 14.5 L 14.5 21.5 Z M 18 13 L 16.5 5.5 L 3.5 3.5 L 5.5 16.5 L 13 18 M 3.5 3.5 L 10.5 10.5"
        case "rect-shape":      return "M 4.5 6 L 19.5 6 L 19.5 18 L 4.5 18 Z"
        case "circle-shape":    return "M 12 4.5 C 16.1 4.5 19.5 7.9 19.5 12 C 19.5 16.1 16.1 19.5 12 19.5 C 7.9 19.5 4.5 16.1 4.5 12 C 4.5 7.9 7.9 4.5 12 4.5 Z"
        case "polygon-shape":   return "M 12 4 L 20 9.5 L 17 19 L 7 19 L 4 9.5 Z"
        case "target":          return "M 12 5 C 15.9 5 19 8.1 19 12 C 19 15.9 15.9 19 12 19 C 8.1 19 5 15.9 5 12 C 5 8.1 8.1 5 12 5 Z M 12 2.5 L 12 6.5 M 12 17.5 L 12 21.5 M 2.5 12 L 6.5 12 M 17.5 12 L 21.5 12"
        case "color-wheels":    return "M 12 4.5 C 14.5 4.5 16.5 6.5 16.5 9 C 16.5 11.5 14.5 13.5 12 13.5 C 9.5 13.5 7.5 11.5 7.5 9 C 7.5 6.5 9.5 4.5 12 4.5 Z M 8.5 10.5 C 11 10.5 13 12.5 13 15 C 13 17.5 11 19.5 8.5 19.5 C 6 19.5 4 17.5 4 15 C 4 12.5 6 10.5 8.5 10.5 Z M 15.5 10.5 C 18 10.5 20 12.5 20 15 C 20 17.5 18 19.5 15.5 19.5 C 13 19.5 11 17.5 11 15 C 11 12.5 13 10.5 15.5 10.5 Z"
        case "speed":           return "M 4.5 17.5 C 3.5 15.9 3 14 3 12 C 3 7 7 3 12 3 C 17 3 21 7 21 12 C 21 14 20.5 15.9 19.5 17.5 M 12 13 L 16.5 8.5"
        case "sliders":         return "M 4 7 L 20 7 M 4 12 L 20 12 M 4 17 L 20 17 M 9 5 L 9 9 M 15 10 L 15 14 M 11 15 L 11 19"
        case "wand":            return "M 4.5 19.5 L 15.5 8.5 M 14.5 5.5 L 18.5 9.5 M 18 3.5 L 18 6.5 M 16.5 5 L 19.5 5 M 10 4 L 10 6 M 9 5 L 11 5"
        case "mask":            return "M 4 5 L 14.5 5 L 14.5 15.5 L 4 15.5 Z M 9.5 9.5 L 20 9.5 L 20 20 L 9.5 20 Z"
        case "more-horizontal": return "M 5 12 C 5 11.2 5.7 10.5 6.5 10.5 C 7.3 10.5 8 11.2 8 12 C 8 12.8 7.3 13.5 6.5 13.5 C 5.7 13.5 5 12.8 5 12 Z M 10.5 12 C 10.5 11.2 11.2 10.5 12 10.5 C 12.8 10.5 13.5 11.2 13.5 12 C 13.5 12.8 12.8 13.5 12 13.5 C 11.2 13.5 10.5 12.8 10.5 12 Z M 16 12 C 16 11.2 16.7 10.5 17.5 10.5 C 18.3 10.5 19 11.2 19 12 C 19 12.8 18.3 13.5 17.5 13.5 C 16.7 13.5 16 12.8 16 12 Z"
        case "reset":           return "M 4.5 11 C 5 6.8 8.6 3.8 12.8 4.1 C 17 4.4 20.2 8 20 12.2 C 19.8 16.4 16.2 19.8 12 19.8 C 9.2 19.8 6.7 18.3 5.3 16 M 4 6.8 L 4.3 11.2 L 8.7 10.8"
        case "warning":         return "M 12 4 L 21 19.5 L 3 19.5 Z M 12 9.5 L 12 14 M 12 16.8 L 12.02 16.8"
        case "transition":      return "M 4 6 L 12 12 L 4 18 Z M 20 6 L 12 12 L 20 18 Z"
        case "zoom-fit":        return "M 4 9 L 4 5 L 8 5 M 16 5 L 20 5 L 20 9 M 20 15 L 20 19 L 16 19 M 8 19 L 4 19 L 4 15 M 8 12 L 16 12"
        case "heart":           return "M 12 20 C 5 15.5 3 12 3 8.8 C 3 6.2 5 4.5 7.4 4.5 C 9.4 4.5 11 5.6 12 7.4 C 13 5.6 14.6 4.5 16.6 4.5 C 19 4.5 21 6.2 21 8.8 C 21 12 19 15.5 12 20 Z"
        case "mark-in":          return "M 15 4 L 9 4 L 9 20 L 15 20"
        case "mark-out":         return "M 9 4 L 15 4 L 15 20 L 9 20"
        case "insert":           return "M 3 14 L 8 14 L 8 20 L 3 20 Z M 16 14 L 21 14 L 21 20 L 16 20 Z M 12 3 L 12 20 M 9.5 17.5 L 12 20 L 14.5 17.5"
        case "overwrite":        return "M 3 15 L 21 15 L 21 20 L 3 20 Z M 12 3 L 12 11.5 M 9 8.5 L 12 11.5 L 15 8.5"
        case "side-by-side":     return "M 3 5 L 21 5 L 21 19 L 3 19 Z M 12 5 L 12 19"
        case "marker":          return "M 6 21 L 6 4 M 6 4.5 L 18.5 4.5 L 15.5 8.75 L 18.5 13 L 6 13"
        case "multicam":        return "M 3 5 L 21 5 L 21 19 L 3 19 Z M 12 5 L 12 19 M 3 12 L 21 12"
        case "keyboard":        return "M 3 7 L 21 7 L 21 17.5 L 3 17.5 Z M 6.5 10.5 L 6.52 10.5 M 10 10.5 L 10.02 10.5 M 14 10.5 L 14.02 10.5 M 17.5 10.5 L 17.52 10.5 M 8 14 L 16 14"
        case "replace":         return "M 4 9 L 17 9 M 13.5 5.5 L 17 9 L 13.5 12.5 M 20 15 L 7 15 M 10.5 11.5 L 7 15 L 10.5 18.5"
        case "pop-out":         return "M 14 4 L 20 4 L 20 10 M 10 14 L 20 4 M 18 13 L 18 19 L 5 19 L 5 6 L 11 6"
        case "dock-in":         return "M 20 4 L 11 13 M 11 7 L 11 13 L 17 13 M 19 16 L 19 19 L 5 19 L 5 5 L 8 5"
        case "fullscreen":      return "M 4 9 L 4 4 L 9 4 M 15 4 L 20 4 L 20 9 M 20 15 L 20 20 L 15 20 M 9 20 L 4 20 L 4 15"
        case "fullscreen-exit": return "M 9 4 L 9 9 L 4 9 M 15 4 L 15 9 L 20 9 M 20 15 L 15 15 L 15 20 M 4 15 L 9 15 L 9 20"
        default:                return "M 12 5 L 12 19 M 5 12 L 19 12"
        }
    }

    Shape {
        anchors.centerIn: parent
        width: 24
        height: 24
        scale: root.size / 24.0
        preferredRendererType: Shape.CurveRenderer

        ShapePath {
            strokeColor: root.iconColor
            strokeWidth: root.strokeWidth
            fillColor: root.filled ? root.iconColor : "transparent"
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin

            PathSvg {
                path: root.svgPathFor(root.name)
            }
        }
    }
}
