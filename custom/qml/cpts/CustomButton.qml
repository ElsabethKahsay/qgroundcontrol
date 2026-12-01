// Component: CustomButton
// Purpose: The app's one button. Every button in the custom screens uses it,
//   so they all look and size alike:
//     normal  — dark grey with a thin border, light text (most buttons)
//     primary — filled accent blue (the main action of a dialog or panel;
//               a button with `highlighted: true` is primary)
//     danger  — filled red (destructive or safety actions)
//   Hover brightens the border (normal) or the fill (primary, danger); a
//   checked button is drawn as primary; a disabled one keeps a readable
//   grey label on a dimmed fill (fading the whole button made it vanish). The label
//   is one size everywhere (Config.fontSizeButton) and ends in "…" if it is
//   ever too long for the button, so it never spills out.
import QtQuick
import QtQuick.Controls
import com.uav.preflight 1.0

Button {
    id: control

    /// "normal" | "primary" | "danger"
    property string variant: highlighted || checked ? "primary" : "normal"
    /// Kept for callers that set their own fill or text colour.
    property color baseColor: variant === "primary" ? Colors.accent
                            : variant === "danger"  ? Colors.errorFill
                                                    : Colors.surfaceLight
    property color textColor: variant === "normal" ? Colors.textPrimary : Colors.textInverse
    property bool rounded: false

    font.pixelSize: Config.fontSizeButton
    font.weight: Font.DemiBold
    leftPadding: Config.spacingLarge
    rightPadding: Config.spacingLarge
    topPadding: Config.spacingSmall
    bottomPadding: Config.spacingSmall
    implicitWidth: Math.max(64, implicitContentWidth + leftPadding + rightPadding)
    implicitHeight: Math.max(Config.controlHeight, implicitContentHeight + topPadding + bottomPadding)
    hoverEnabled: true

    contentItem: Text {
        text: control.text
        font: control.font
        color: control.enabled ? control.textColor : Colors.textSecondary
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }

    background: Rectangle {
        implicitWidth: 64
        implicitHeight: Config.controlHeight
        radius: control.rounded ? height / 2 : Config.radiusMedium
        color: {
            if (!control.enabled)
                return control.variant === "normal" ? Colors.surface
                     : Qt.rgba(control.baseColor.r, control.baseColor.g, control.baseColor.b, 0.3)
            if (control.down) return Qt.darker(control.baseColor, 1.25)
            if (control.hovered && control.variant !== "normal") return Qt.lighter(control.baseColor, 1.15)
            if (control.hovered) return Qt.lighter(control.baseColor, 1.2)
            return control.baseColor
        }
        border.width: control.variant === "normal" ? 1 : 0
        border.color: !control.enabled ? Colors.divider
                    : control.hovered || control.visualFocus ? Colors.accentCyan : Colors.border
    }
}
