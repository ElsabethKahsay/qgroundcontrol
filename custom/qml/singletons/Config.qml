pragma Singleton
import QtQuick
import QtQuick.Window

QtObject {
    // Set true to make the Analyze tool open on its Preflight Checklist page.
    // AnalyzeView consumes (clears) it, both when it loads and when already open.
    property bool analyzePreflightRequested: false

    // Compact GCS — smaller fonts, tighter grid, unique styling
    readonly property int fontSizeH1: 22
    readonly property int fontSizeH2: 20
    readonly property int fontSizeH3: 18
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

    // Airspace map defaults — fallback center used before the vehicle
    // position is available.
    readonly property double defaultMapLatitude: 9.03
    readonly property double defaultMapLongitude: 38.74
}
