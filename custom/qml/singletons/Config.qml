pragma Singleton
import QtQuick
import QtQuick.Window
import com.uav.preflight 1.0

QtObject {
    // The dark look for Qt's stock inputs (text fields, combo boxes, spin
    // boxes): dark boxes with light text, where Qt's default palette drew
    // white ones. CustomButton draws its own colours. Set on a screen it
    // reaches every control in it; a Dialog or Popup does not take its
    // parent's palette, so each one needs its own call.
    function applyDarkPalette(item) {
        if (!item || item.palette === undefined)
            return
        var p = item.palette
        p.window = Colors.surface
        p.windowText = Colors.textPrimary
        p.base = Colors.bgPrimary
        p.alternateBase = Colors.surfaceLight
        p.text = Colors.textPrimary
        p.placeholderText = Colors.textSecondary
        p.button = Colors.bgPrimary        // combo boxes and spin arrows: same as the fields
        p.buttonText = Colors.textPrimary
        p.dark = Colors.teal
        p.brightText = Colors.textInverse
        p.mid = Colors.textSecondary
        p.midlight = Colors.divider
        p.light = Colors.divider
        p.shadow = Colors.background
        p.highlight = Colors.teal
        p.highlightedText = Colors.textInverse
        p.toolTipBase = Colors.bgPrimary
        p.toolTipText = Colors.textPrimary
    }

    // Hides the tool-strip actions whose icon ends with `iconSuffix`, in any
    // item under `rootItem` whose model is a list of actions; returns how many.
    // The Fly view hides the stock Return action (QGC's rtl.svg) this way:
    // its own Return button replaces it, and QGC's files stay as they are.
    function hideStripActions(rootItem, iconSuffix) {
        return _hideStripActions(rootItem, iconSuffix, 0)
    }
    function _hideStripActions(item, iconSuffix, depth) {
        if (!item || depth > 80) return 0
        var hidden = 0
        var m = item.model
        if (m && typeof m === "object" && m.length !== undefined) {
            for (var i = 0; i < m.length; ++i) {
                var a = m[i]
                if (a && a.iconSource !== undefined && a.visible !== undefined
                        && String(a.iconSource).endsWith(iconSuffix) && a.visible) {
                    a.visible = false
                    hidden += 1
                }
            }
        }
        var kids = item.children || []
        for (var k = 0; k < kids.length; ++k)
            hidden += _hideStripActions(kids[k], iconSuffix, depth + 1)
        return hidden
    }

    // Presses the button showing `text` inside `rootItem` (searched through
    // its children), as a tap would; false when there is none. The Fly-view
    // Checklist button uses it to tap Analyze Tools' "Preflight Checklist"
    // entry, so the Analyze view's own rules apply (it asks for a session
    // mode first when none is chosen).
    function pressButtonWithText(rootItem, text) {
        var b = _findButton(rootItem, text, 0)
        if (!b) return false
        b.clicked()
        return true
    }
    function _findButton(item, text, depth) {
        if (!item || depth > 80) return null
        if (item.text === text && item.checkable !== undefined && typeof item.clicked === "function")
            return item
        var kids = item.children || []
        for (var i = 0; i < kids.length; ++i) {
            var found = _findButton(kids[i], text, depth + 1)
            if (found) return found
        }
        return null
    }

    // Compact GCS — smaller fonts, tighter grid, unique styling
    readonly property int fontSizeH1: 22
    readonly property int fontSizeH2: 20
    readonly property int fontSizeH3: 18
    readonly property int fontSizeDialogTitle: fontSizeH3   // every dialog's title
    readonly property int fontSizeBody: 16
    readonly property int fontSizeSmall: 14    // the smallest text anywhere: labels, notes, badges
    readonly property int fontSizeDialog: Math.round(fontSizeSmall * 1.1)   // preflight dialogs, 10 % larger
    readonly property int fontSizeButton: fontSizeDialog                     // every button label (CustomButton)
    readonly property int spacingSmall: 6
    readonly property int spacingMedium: 10
    readonly property int spacingLarge: 14
    readonly property int spacingXLarge: 20
    readonly property int radiusSmall: 4
    readonly property int radiusMedium: 6
    readonly property int radiusLarge: 10

    // Animation durations (ms)
    readonly property int animFast: 150
    readonly property int animNormal: 200

    // Responsive breakpoints
    readonly property int breakpointSingle: 1000

    // Font scaling factor (guarded — Screen not always available outside Window context)
    readonly property real fontScale: typeof Screen !== 'undefined' && Screen !== null && Screen.pixelDensity > 0 ? Math.min(1.3, Math.max(0.8, Screen.pixelDensity / 4.0)) : 1.0

    // Connection quality thresholds
    readonly property int connQualityGood: 80
    readonly property int connQualityDegraded: 1

    // Layout ratios
    readonly property real kChecklistPanelRatio: 0.70

    // Footer
    readonly property int kFooterHeight: 48
    // Buttons and the boxes beside them (filters, search) share one height.
    readonly property int controlHeight: 34

    // Airspace map defaults — fallback center used before the vehicle
    // position is available.
    readonly property double defaultMapLatitude: 9.03
    readonly property double defaultMapLongitude: 38.74
}
