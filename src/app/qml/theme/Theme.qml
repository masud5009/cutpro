pragma Singleton
import QtQuick

QtObject {
    id: theme

    // =========================================================
    // 1. Neutral Charcoal Studio Surfaces (CapCut Desktop Style)
    // =========================================================
    readonly property color bgCanvas:      "#121212" // Dark gutter separating distinct panels
    readonly property color bgPanel:       "#222222" // Primary panel surface (Media, Player, Inspector, Timeline)
    readonly property color bgPanelHeader: "#262626" // Distinct panel header strip
    readonly property color bgRecessed:    "#191919" // Inputs, timeline lanes, slider grooves & stage
    readonly property color bgElevated:    "#2E2E2E" // Cards, buttons & combo surfaces
    readonly property color bgHover:       "#383838" // Interactive hover surface
    readonly property color bgActive:      "#424242" // Pressed / active neutral surface
    readonly property color bgPopup:       "#282828" // Context menu & modal surface

    // =========================================================
    // 2. Hairline Borders & Dividers (crisp neutral separation)
    // =========================================================
    readonly property color borderSubtle:  "#383838"
    readonly property color borderStrong:  "#4E4E4E"
    readonly property color borderFocus:   "#00C1CD"
    readonly property color divider:       "#313131"

    // =========================================================
    // 3. Typography & High-Contrast Text Hierarchy
    // =========================================================
    readonly property color textPrimary:   "#F2F2F2"
    readonly property color textSecondary: "#BEBEBE"
    readonly property color textMuted:     "#8E8E8E"
    readonly property color textOnAccent:  "#FFFFFF"

    readonly property string fontUi:       "Segoe UI"
    readonly property string fontMono:     "Consolas"

    readonly property int sizeMicro:       10
    readonly property int sizeSection:     11
    readonly property int sizeBody:        12
    readonly property int sizeTitle:       13
    readonly property int sizeHeading:     15

    // =========================================================
    // 4. CapCut-Style Teal-Cyan Accent & Semantic Tokens
    // =========================================================
    readonly property color accent:        "#00AEB8"
    readonly property color accentHover:   "#14C4CE"
    readonly property color accentPressed: "#00939C"
    readonly property color accentSubtle:  "#123338"
    readonly property color accentBorder:  "#1D6870"

    readonly property color teal:          "#14B8A6"
    readonly property color tealSubtle:    "#102D2D"

    readonly property color success:       "#22C55E"
    readonly property color successSubtle: "#142E1F"

    readonly property color warning:       "#F59E0B"
    readonly property color warningSubtle: "#332510"

    readonly property color danger:        "#EF4444"
    readonly property color dangerSubtle:  "#381A1D"

    readonly property color playhead:      "#F2F2F2"
    readonly property color snapGuide:     "#00D1DE"

    // =========================================================
    // 5. Balanced Timeline Clip Category Hues
    // =========================================================
    readonly property color clipVideo:              "#124A52"
    readonly property color clipVideoSelected:      "#165B65"
    readonly property color clipVideoBorder:        "#257D89"

    readonly property color clipAudio:              "#1A594B"
    readonly property color clipAudioSelected:      "#216E5D"
    readonly property color clipAudioBorder:        "#348F7B"

    readonly property color clipText:               "#5A3B73"
    readonly property color clipTextSelected:       "#6E4A8C"
    readonly property color clipTextBorder:         "#8C62B0"

    readonly property color clipAdjustment:         "#6E5222"
    readonly property color clipAdjustmentSelected: "#86642A"
    readonly property color clipAdjustmentBorder:   "#B0873E"

    readonly property color clipNested:             "#3A4478"
    readonly property color clipNestedSelected:     "#475391"
    readonly property color clipNestedBorder:       "#6977BD"

    readonly property color clipSticker:            "#663852"
    readonly property color clipStickerSelected:    "#7D4565"
    readonly property color clipStickerBorder:      "#A35E85"

    readonly property color clipSelectedRing:       "#FFFFFF"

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
