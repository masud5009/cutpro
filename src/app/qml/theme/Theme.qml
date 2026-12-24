pragma Singleton
import QtQuick

QtObject {
    id: theme

    // =========================================================
    // 1. Refined Dark Studio Surfaces (CapCut Pro / DaVinci Resolve)
    // =========================================================
    readonly property color bgCanvas:      "#0B0D11" // Deep low-glare backdrop & stage
    readonly property color bgPanel:       "#12151C" // Primary panel surface
    readonly property color bgPanelHeader: "#151922" // Subtle panel header strip
    readonly property color bgRecessed:    "#0E1117" // Inputs, slider grooves & sub-tracks
    readonly property color bgElevated:    "#1A1E28" // Cards, buttons & combo surfaces
    readonly property color bgHover:       "#222734" // Interactive hover surface
    readonly property color bgActive:      "#293040" // Pressed / active neutral surface
    readonly property color bgPopup:       "#161A24" // Context menu & modal surface

    // =========================================================
    // 2. Hairline Borders & Dividers (1px crisp contrast)
    // =========================================================
    readonly property color borderSubtle:  "#252A36"
    readonly property color borderStrong:  "#32394B"
    readonly property color borderFocus:   "#3B82F6"
    readonly property color divider:       "#1E232E"

    // =========================================================
    // 3. Typography & Text Hierarchy
    // =========================================================
    readonly property color textPrimary:   "#ECEFF4"
    readonly property color textSecondary: "#94A0B8"
    readonly property color textMuted:     "#5F6A80"
    readonly property color textOnAccent:  "#FFFFFF"

    readonly property string fontUi:       "Segoe UI"
    readonly property string fontMono:     "Consolas"

    readonly property int sizeMicro:       10
    readonly property int sizeSection:     11
    readonly property int sizeBody:        12
    readonly property int sizeTitle:       13
    readonly property int sizeHeading:     15

    // =========================================================
    // 4. Cohesive Primary Accent & Restrained Semantic Tokens
    // =========================================================
    readonly property color accent:        "#3B82F6"
    readonly property color accentHover:   "#4E8FF7"
    readonly property color accentPressed: "#2563EB"
    readonly property color accentSubtle:  "#172642"
    readonly property color accentBorder:  "#2B4F8C"

    readonly property color teal:          "#14B8A6"
    readonly property color tealSubtle:    "#102B2B"

    readonly property color success:       "#22C55E"
    readonly property color successSubtle: "#122B1E"

    readonly property color warning:       "#F59E0B"
    readonly property color warningSubtle: "#2D2110"

    readonly property color danger:        "#EF4444"
    readonly property color dangerSubtle:  "#30161B"

    readonly property color playhead:      "#F43F5E"
    readonly property color snapGuide:     "#38BDF8"

    // =========================================================
    // 5. Desaturated Professional Timeline Clip Category Hues
    // =========================================================
    readonly property color clipVideo:              "#264B75"
    readonly property color clipVideoSelected:      "#305D91"
    readonly property color clipVideoBorder:        "#4574AA"

    readonly property color clipAudio:              "#1D564E"
    readonly property color clipAudioSelected:      "#256D63"
    readonly property color clipAudioBorder:        "#378B7E"

    readonly property color clipText:               "#5A3673"
    readonly property color clipTextSelected:       "#6F438E"
    readonly property color clipTextBorder:         "#8D5BB0"

    readonly property color clipAdjustment:         "#6E5020"
    readonly property color clipAdjustmentSelected: "#876328"
    readonly property color clipAdjustmentBorder:   "#B0843B"

    readonly property color clipNested:             "#3A3F7A"
    readonly property color clipNestedSelected:     "#494F96"
    readonly property color clipNestedBorder:       "#6970C2"

    readonly property color clipSticker:            "#63364F"
    readonly property color clipStickerSelected:    "#7A4362"
    readonly property color clipStickerBorder:      "#9E5C82"

    readonly property color clipSelectedRing:       "#DCE7F7"

    // =========================================================
    // 6. Strict 4px / 8px Spacing Grid & Corner Radii
    // =========================================================
    readonly property int sp2:  2
    readonly property int sp4:  4
    readonly property int sp6:  6
    readonly property int sp8:  8
    readonly property int sp12: 12
    readonly property int sp16: 16
    readonly property int sp20: 20

    readonly property int radiusBadge:   4
    readonly property int radiusControl: 6
    readonly property int radiusCard:    8
    readonly property int radiusModal:   10
}
