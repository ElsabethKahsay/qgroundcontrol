// Component: WizardStep4Review
// Purpose: Final review step (Step 4 of wizard). Summarises all checks, weather,
//   hardware results, and operator identity. Provides:
//     - "Arm Vehicle" when all blocking checks pass
//     - "Force Arm" when blockers exist — requires typed reason + responsibility checkbox
//       before calling TelemetryProvider.forceArm(); all force-arm events are logged to DB.
// Signals:
//   backClicked()  — navigate back to hardware verification
// Properties passed in:
//   cameraOk  (bool) — result from Step 3
//   gimbalOk  (bool) — result from Step 3

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import com.uav.preflight 1.0
import cpts 1.0 as CE

Item {
    id: root

    signal backClicked()

    // Every Arm button asks the gate. allow → requestArm()
    // already sent the arm; needsAck → the acknowledge dialog, which arms on
    // accept; deny → the gate shows the reason (no silent no-op).
    function requestArm() {
        if (typeof ArmingGate === "undefined" || !ArmingGate) return
        var d = ArmingGate.requestArm()
        if (d.verdict === "needsAck")
            armGateDialogLoader.active = true
    }

    CE.ArmGateDialogLoader {
        id: armGateDialogLoader
        criticalFailCount: typeof PreflightManager !== "undefined" ? PreflightManager.failedChecks : 0
        manualFailCount: typeof PreflightManager !== "undefined" ? PreflightManager.pendingChecks : 0
        onAccepted: {
            if (typeof TelemetryProvider !== "undefined" && TelemetryProvider)
                TelemetryProvider.arm()
        }
    }

    // ── Inputs from previous steps ───────────────────────────────────────────
    property bool cameraOk: false
    property bool gimbalOk: false

    // ── Derived state ────────────────────────────────────────────────────────
    readonly property int _criticalCount: typeof _engine !== "undefined" ? _engine.criticalChecks : 0
    readonly property int _pendingCount:  typeof _engine !== "undefined" ? _engine.pendingChecks  : 0
    readonly property int _passedCount:   typeof PreflightManager !== "undefined" ? PreflightManager.passedChecks : 0
    readonly property int _totalCount:    typeof PreflightManager !== "undefined" ? PreflightManager.totalChecks  : 0
    // Ready only when the arming gate's own rule holds: every required check
    // passed. Nothing failed but checks still running is "waiting", not ready.
    readonly property bool _allSystemsGo: typeof PreflightManager !== "undefined" && PreflightManager
                                          ? PreflightManager.allMandatoryPassed
                                          : _criticalCount === 0 && _pendingCount === 0
    readonly property int _waitingCount: typeof PreflightManager !== "undefined" && PreflightManager ? PreflightManager.pendingChecks : _pendingCount

    // Weather status
    readonly property real _windSpeed: typeof WeatherProvider !== "undefined" && WeatherProvider ? WeatherProvider.windSpeed : NaN
    readonly property bool _weatherMarginal: _windSpeed > 8.0  // m/s threshold
    readonly property bool _weatherCritical: _windSpeed > 12.0

    // CE engine reference (same as PreFlightChecklist.qml uses)
    CE.ChecklistEngine {
        id: _engine
        viewMode: "standalone"
    }

    // ── Proceed with caution / abort dialog (weather) ─────────────────────────
    Dialog {
        id: weatherWarningDialog
        title: qsTr("Weather Conditions Marginal")
        header: Label {
            text: weatherWarningDialog.title
            visible: text.length > 0
            font.bold: true
            font.pixelSize: Config.fontSizeDialogTitle
            color: Colors.textPrimary
            elide: Label.ElideRight
            padding: Config.spacingMedium
            bottomPadding: 0
            background: Rectangle { color: "transparent" }
        }
        modal: true
        anchors.centerIn: parent
        width: Math.min(420, parent.width * 0.85)
        closePolicy: Popup.CloseOnEscape

        background: Rectangle {
            color: Colors.surface
            border.color: Colors.checkWarn
            border.width: 2
            radius: Config.radiusMedium
        }

        padding: Config.spacingMedium

        ColumnLayout {
            width: parent.width
            spacing: Config.spacingMedium

            Text {
                text: "⚠  " + qsTr("Wind speed (%1 m/s) exceeds recommended threshold (8 m/s)").arg(root._windSpeed.toFixed(1))
                font.pixelSize: Config.fontSizeBody
                color: Colors.checkWarn
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Config.spacingMedium

                CustomButton {
                    Layout.fillWidth: true; height: 36
                    variant: "danger"
                    text: qsTr("Abort & Reschedule")
                    onClicked: weatherWarningDialog.close()
                }

                CustomButton {
                    Layout.fillWidth: true; height: 36
                    baseColor: Colors.warningFill
                    textColor: Colors.textInverse
                    text: qsTr("Proceed with Caution")
                    onClicked: {
                        weatherWarningDialog.close()
                        root.requestArm()
                    }
                }
            }
        }
    }

    // ── Main layout ─────────────────────────────────────────────────────────
    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Config.spacingMedium
        spacing: Config.spacingMedium

        // Header
        RowLayout {
            Layout.fillWidth: true

            Rectangle {
                width: 32; height: 32; radius: Config.radiusSmall
                color: Colors.surfaceLight; border.color: Colors.border; border.width: 1
                Text { anchors.centerIn: parent; text: "←"; font.pixelSize: Config.fontSizeH3; color: Colors.textSecondary }
                MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: root.backClicked() }
            }

            Text {
                text: qsTr("📋  Final Review")
                font.pixelSize: Config.fontSizeH2
                font.bold: true
                color: Colors.textPrimary
                Layout.fillWidth: true
                Layout.leftMargin: Config.spacingSmall
            }
        }

        // ── Status banner ─────────────────────────────────────────────────────
        Rectangle {
            Layout.fillWidth: true
            height: 56
            radius: Config.radiusMedium
            color: _allSystemsGo ? Colors.successDim : _criticalCount > 0 ? Colors.errorDim : Colors.checkWarnDim
            border.color: _allSystemsGo ? Colors.success : _criticalCount > 0 ? Colors.error : Colors.checkWarn
            border.width: 2

            RowLayout {
                anchors.fill: parent; anchors.margins: Config.spacingMedium
                spacing: Config.spacingSmall
                visible: true

                Text {
                    font.pixelSize: Config.fontSizeH1
                    text: _allSystemsGo ? "✅" : _criticalCount > 0 ? "🚫" : "⏳"
                }
                Text {
                    text: _allSystemsGo
                          ? qsTr("Preflight Complete — Ready to Arm")
                          : _criticalCount === 1 ? qsTr("1 critical issue must be resolved before arming")
                          : _criticalCount > 1 ? qsTr("%1 critical issues must be resolved before arming").arg(_criticalCount)
                          : _waitingCount === 1 ? qsTr("Waiting for 1 check before arming")
                          : qsTr("Waiting for %1 checks before arming").arg(Math.max(1, _waitingCount))
                    font.pixelSize: Config.fontSizeH3
                    font.bold: true
                    color: _allSystemsGo ? Colors.success : _criticalCount > 0 ? Colors.error : Colors.checkWarn
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                }
            }
        }

        // ── Summary grid ──────────────────────────────────────────────────────
        // As tall as the fullest card (all four the same height), not the
        // whole page: the cards held a few lines in a lot of empty space.
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: false      // a layout fills by default
            Layout.alignment: Qt.AlignTop
            spacing: Config.spacingMedium

            // System Checks summary
            SummaryCard {
                title: qsTr("System Checks")
                icon: "🔧"
                Layout.fillWidth: true
                Layout.fillHeight: true

                SummaryRow { label: "Passed"; value: root._passedCount + "/" + root._totalCount; valueColor: root._allSystemsGo ? Colors.success : Colors.textPrimary }
                SummaryRow { label: "Warnings"; value: (typeof _engine !== "undefined" ? _engine.warnChecks : 0) + ""; valueColor: Colors.checkWarn }
                SummaryRow { label: "Critical"; value: root._criticalCount + ""; valueColor: root._criticalCount > 0 ? Colors.error : Colors.success }

                // Critical items list
                Rectangle {
                    visible: root._criticalCount > 0
                    Layout.fillWidth: true
                    height: criticalList.implicitHeight + 8
                    color: Colors.errorDim
                    radius: Config.radiusSmall
                    border.color: Colors.error; border.width: 1

                    Column {
                        id: criticalList
                        anchors.fill: parent; anchors.margins: Config.spacingSmall
                        spacing: 2

                        Repeater {
                            model: typeof PreflightManager !== "undefined" ? PreflightManager.blockingChecks : []
                            delegate: RowLayout {
                                required property var modelData
                                width: parent.width
                                spacing: Config.spacingSmall
                                Text { text: "✗"; font.pixelSize: Config.fontSizeSmall; color: Colors.error; font.bold: true }
                                Text { text: modelData ? modelData.label : ""; font.pixelSize: Config.fontSizeSmall; color: Colors.textPrimary; Layout.fillWidth: true; elide: Text.ElideRight }
                                CustomButton {
                                    variant: "danger"
                                    text: qsTr("Go Fix")
                                    onClicked: {
                                        // Signal back to wizard shell to jump to system step
                                        // Emitting backClicked twice gets there (Hardware → System)
                                        root.backClicked()
                                        root.backClicked()
                                    }
                                }
                            }
                        }
                    }
                }

                Item { Layout.fillHeight: true }
            }

            // Weather summary
            SummaryCard {
                title: qsTr("Weather")
                icon: "🌤"
                Layout.fillWidth: true
                Layout.fillHeight: true

                SummaryRow {
                    label: "Conditions"
                    // No description until weather has been fetched (it read
                    // "Clear sky" with nothing loaded).
                    readonly property bool _loaded: typeof WeatherProvider !== "undefined" && WeatherProvider
                                                    && WeatherProvider.lastUpdated.length > 0
                    value: _loaded ? WeatherProvider.weatherDescription : qsTr("Not loaded")
                    valueColor: _loaded ? Colors.textPrimary : Colors.textSecondary
                }
                SummaryRow {
                    label: "Wind"
                    value: isFinite(root._windSpeed) ? root._windSpeed.toFixed(1) + " m/s" : qsTr("Not loaded")
                    valueColor: !isFinite(root._windSpeed) ? Colors.textSecondary
                                : root._weatherCritical ? Colors.error : root._weatherMarginal ? Colors.checkWarn : Colors.success
                }
                SummaryRow {
                    label: "Temperature"
                    value: typeof WeatherProvider !== "undefined" && !isNaN(WeatherProvider.temperature) ? WeatherProvider.temperature.toFixed(1) + " °C" : "—"
                    valueColor: Colors.textPrimary
                }
                SummaryRow {
                    label: "Visibility"
                    value: typeof WeatherProvider !== "undefined" && !isNaN(WeatherProvider.visibilityKm) ? WeatherProvider.visibilityKm.toFixed(1) + " km" : "—"
                    valueColor: Colors.textPrimary
                }

                Rectangle {
                    visible: root._weatherMarginal
                    Layout.fillWidth: true
                    height: 28; radius: Config.radiusSmall
                    color: Colors.checkWarnDim
                    border.color: Colors.checkWarn; border.width: 1
                    Text {
                        anchors.centerIn: parent
                        text: root._weatherCritical
                              ? qsTr("⚠ Wind exceeds safe threshold")
                              : qsTr("⚠ Wind conditions marginal")
                        font.pixelSize: Config.fontSizeSmall
                        font.bold: true
                        color: Colors.checkWarn
                    }
                }

                Item { Layout.fillHeight: true }
            }

            // Hardware summary
            SummaryCard {
                title: qsTr("Hardware")
                icon: "📷"
                Layout.fillWidth: true
                Layout.fillHeight: true

                // Not checked is not a failure (no camera fitted yet): grey, not a red ✗.
                SummaryRow { label: "Camera"; value: root.cameraOk ? "✓ OK" : qsTr("Not checked"); valueColor: root.cameraOk ? Colors.success : Colors.textSecondary }
                SummaryRow { label: "Gimbal"; value: root.gimbalOk ? "✓ OK" : qsTr("Not checked"); valueColor: root.gimbalOk ? Colors.success : Colors.textSecondary }

                Item { Layout.fillHeight: true }
            }

            // Operator summary
            SummaryCard {
                title: qsTr("Operator")
                icon: "👤"
                Layout.fillWidth: true
                Layout.fillHeight: true

                SummaryRow {
                    label: "Operator"
                    value: OperatorManager.hasCurrentOperator ? OperatorManager.currentOperatorName : "—"
                    valueColor: Colors.textPrimary
                }
                SummaryRow {
                    label: "Role"
                    value: OperatorManager.hasCurrentOperator ? OperatorManager.currentOperatorRole : "—"
                    valueColor: Colors.textSecondary
                }

                Item { Layout.fillHeight: true }
            }
        }

        Item { Layout.fillHeight: true }   // the spare space, so the Arm button stays at the bottom

        // ── Arm action footer ─────────────────────────────────────────────────
        RowLayout {
            Layout.fillWidth: true
            spacing: Config.spacingMedium

            Item { Layout.fillWidth: true }

            // FORK PATCH: the wizard's Force Arm button is removed. This was a
            // second operator-visible entry point into the same force-arm funnel
            // that ArmGatePanel already owns, sitting next to the wizard's own
            // "Arm Vehicle" button -- two different buttons, two different
            // confirmations, one destructive action. Force arm now lives only in
            // ArmGatePanel, so the acknowledgement and responsibility text is
            // collected in exactly one place.

            // Arm Vehicle button (primary, shown only when no blockers)
            CustomButton {
                visible: _allSystemsGo
                Layout.preferredWidth: 200; height: 44
                variant: "primary"
                text: qsTr("✓  Arm Vehicle")
                onClicked: {
                    if (root._weatherMarginal) {
                        weatherWarningDialog.open()
                    } else {
                        root.requestArm()
                    }
                }
            }
        }
    }

    // ── Inline reusable components ───────────────────────────────────────────
    component SummaryCard: Rectangle {
        id: _card
        color: Colors.surface
        radius: Config.radiusMedium
        border.color: Colors.border; border.width: 1

        property string title: ""
        property string icon: ""
        default property alias content: _col.data
        implicitHeight: _col.implicitHeight + 2 * Config.spacingSmall

        ColumnLayout {
            id: _col
            anchors.fill: parent
            anchors.margins: Config.spacingSmall
            spacing: Config.spacingSmall

            RowLayout {
                spacing: Config.spacingSmall
                Text { text: _card.icon; font.pixelSize: Config.fontSizeBody }
                Text { text: _card.title; font.pixelSize: Config.fontSizeBody; font.bold: true; color: Colors.textSecondary }
            }
            Rectangle { Layout.fillWidth: true; height: 1; color: Colors.divider }
        }
    }

    component SummaryRow: RowLayout {
        property string label: ""
        property string value: ""
        property color  valueColor: Colors.textPrimary

        Layout.fillWidth: true
        spacing: Config.spacingSmall

        Text { text: label; font.pixelSize: Config.fontSizeSmall; color: Colors.textSecondary; Layout.preferredWidth: 80 }
        Text { text: value; font.pixelSize: Config.fontSizeSmall; font.bold: true; color: valueColor; Layout.fillWidth: true; elide: Text.ElideRight }
    }
}
