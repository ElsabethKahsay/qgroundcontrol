// Toolbar indicator showing preflight connection/status dot and label. On click, opens the
// ArmGateDialog if the gate is blocked, or navigates to the Analyze page. Dialog is opened via
// Loader only on explicit user click (no auto-popups).
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QGroundControl.ScreenTools
import QGroundControl.Controls
import QGroundControl
import com.uav.preflight 1.0
import cpts 1.0 as ADL

Item {
    id: root

    property bool showIndicator: true

    anchors.top: parent.top
    anchors.bottom: parent.bottom
    width: indicatorRow.width + ScreenTools.defaultFontPixelWidth * 2

    property var _pfm: PreflightManager
    property var _gate: ArmingGate

    function _stateColor() {
        var v = QGroundControl.multiVehicleManager.activeVehicle
        if (v && v.armed) return Colors.success
        if (!_pfm) return Colors.textDisabled
        switch (_pfm.state) {
        case 0: return Colors.textDisabled
        case 1: return Colors.accent
        case 2: return Colors.dialogAccent
        case 3: return Colors.dialogFocus
        case 4: return Colors.success
        case 5: return Colors.teal
        case 6: return Colors.error
        default: return Colors.textDisabled
        }
    }

    function _stateLabel() {
        var v = QGroundControl.multiVehicleManager.activeVehicle
        var label = ""
        if (!v) {
            label = "No Vehicle"
        } else if (v.armed && v.flying) {
            label = "Flying"
        } else if (v.armed) {
            label = "Armed"
        } else {
            var s = FlightSession.state
            label = s >= FlightSession.ReadyToArm ? "Ready" : "Not Ready"
        }
        return label
    }

    function _gateBlocked() {
        var v = QGroundControl.multiVehicleManager.activeVehicle
        if (v && v.armed) return false
        return _gate && !_gate.armingAllowed && _gate.denialReason && _gate.denialReason.length > 0
    }

    Connections {
        target: _gate
        onArmingAllowedChanged: {
            // Popup only opens on explicit user click, not automatically
        }
        onDenialReasonChanged: {
            // Popup only opens on explicit user click, not automatically
        }
    }

    Row {
        id: indicatorRow
        anchors.centerIn: parent
        spacing: ScreenTools.defaultFontPixelWidth / 2
        // Above the click area below, so the fly chip gets its own clicks.
        z: 1

        // Who flies: RC (the transmitter arms) or GCS (the app may arm).
        // Changed only while disarmed; stored per airframe.
        Rectangle {
            id: flyChip
            readonly property bool gcs: _gate ? _gate.gcsMode : false
            readonly property bool armed: {
                var v = QGroundControl.multiVehicleManager.activeVehicle
                return !!(v && v.armed)
            }
            anchors.verticalCenter: parent.verticalCenter
            width: flyChipText.implicitWidth + ScreenTools.defaultFontPixelWidth * 1.5
            height: flyChipText.implicitHeight + ScreenTools.defaultFontPixelHeight * 0.4
            radius: height / 2
            color: gcs ? Colors.warningDim : Colors.surfaceLight
            border.color: gcs ? Colors.warning : Colors.border
            border.width: 1

            Text {
                id: flyChipText
                anchors.centerIn: parent
                text: flyChip.gcs ? qsTr("FLY: GCS") : qsTr("FLY: RC")
                font.pointSize: ScreenTools.smallFontPointSize
                font.bold: true
                color: flyChip.gcs ? Colors.warning : Colors.textPrimary
            }

            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onClicked: flyChoice.open()
            }

            Popup {
                id: flyChoice
                y: flyChip.height + 4
                padding: ScreenTools.defaultFontPixelWidth
                property string refusal: ""
                // What the GCS flies in when the GPS is not good enough for Loiter
                readonly property var rc: typeof RcFailsafe !== "undefined" ? RcFailsafe : null
                readonly property bool stabilize: !!rc && rc.savedStabilize
                onAboutToShow: refusal = ""

                function chooseNoGps(stab) {
                    refusal = rc && rc.saveStabilize(stab) ? ""
                            : flyChip.armed ? qsTr("Disarm first.") : qsTr("Connect the aircraft first.")
                }
                Component.onCompleted: Config.applyDarkPalette(flyChoice)
                background: Rectangle {
                    color: Colors.surface
                    border.color: Colors.border
                    radius: 6
                }

                function choose(gcs) {
                    if (gcs === flyChip.gcs) {
                        close()
                    } else if (_gate && _gate.setGcsMode(gcs)) {
                        close()
                    } else {
                        refusal = flyChip.armed ? qsTr("Disarm first.") : qsTr("Not available until the checks have loaded.")
                    }
                }

                Column {
                    spacing: ScreenTools.defaultFontPixelHeight * 0.4
                    width: ScreenTools.defaultFontPixelWidth * 36

                    Text {
                        text: qsTr("Who flies this aircraft?")
                        font.bold: true
                        color: Colors.textPrimary
                    }
                    QGCButton {
                        width: parent.width
                        text: qsTr("RC transmitter") + (flyChip.gcs ? "" : "  \u2713")
                        enabled: !flyChip.armed
                        onClicked: flyChoice.choose(false)
                    }
                    Text {
                        width: parent.width
                        wrapMode: Text.WordWrap
                        text: qsTr("The pilot arms and flies with the RC. The app has no Arm button. The GCS controls take over only if the RC signal is lost.")
                        font.pointSize: ScreenTools.smallFontPointSize
                        color: Colors.textSecondary
                    }
                    QGCButton {
                        width: parent.width
                        text: qsTr("GCS") + (flyChip.gcs ? "  \u2713" : "")
                        enabled: !flyChip.armed
                        onClicked: flyChoice.choose(true)
                    }
                    Text {
                        width: parent.width
                        wrapMode: Text.WordWrap
                        text: qsTr("The app shows the Arm button. The GCS failsafe check then expects FS_GCS_ENABLE on, so losing the link starts the failsafe.")
                        font.pointSize: ScreenTools.smallFontPointSize
                        color: Colors.textSecondary
                    }
                    Text {
                        text: qsTr("Flying from the GCS without GPS")
                        font.bold: true
                        color: Colors.textPrimary
                    }
                    Row {
                        width: parent.width
                        spacing: ScreenTools.defaultFontPixelWidth
                        QGCButton {
                            objectName: "flyAltHoldButton"
                            width: (parent.width - parent.spacing) / 2
                            text: qsTr("AltHold") + (flyChoice.stabilize ? "" : "  \u2713")
                            enabled: !flyChip.armed
                            onClicked: flyChoice.chooseNoGps(false)
                        }
                        QGCButton {
                            objectName: "flyStabilizeButton"
                            width: (parent.width - parent.spacing) / 2
                            text: qsTr("Stabilize") + (flyChoice.stabilize ? "  \u2713" : "")
                            enabled: !flyChip.armed
                            onClicked: flyChoice.chooseNoGps(true)
                        }
                    }
                    Text {
                        width: parent.width
                        wrapMode: Text.WordWrap
                        text: flyChoice.rc ? flyChoice.rc.limitedHint(flyChoice.stabilize) : ""
                        font.pointSize: ScreenTools.smallFontPointSize
                        color: flyChoice.stabilize ? Colors.warning : Colors.textSecondary
                    }
                    Text {
                        width: parent.width
                        wrapMode: Text.WordWrap
                        visible: flyChip.armed || flyChoice.refusal.length > 0
                        text: flyChoice.refusal.length > 0 ? flyChoice.refusal : qsTr("Disarm to change.")
                        font.pointSize: ScreenTools.smallFontPointSize
                        color: Colors.warning
                    }
                }
            }
        }

        Rectangle {
            id: statusDot
            width: 12
            height: 12
            radius: width / 2
            anchors.verticalCenter: parent.verticalCenter
            color: _gateBlocked() ? Colors.error : _stateColor()
        }

        Column {
            anchors.verticalCenter: parent.verticalCenter
            spacing: 0

            Text {
                text: FlightSession.mode === FlightSession.None ? qsTr("Preflight")
                      : FlightSession.sessionSummary
                font.pointSize: ScreenTools.smallFontPointSize
                color: Colors.textPrimary
                elide: Text.ElideRight
                width: 160
            }
            Text {
                text: _stateLabel()
                font.pointSize: ScreenTools.smallFontPointSize
                color: _gateBlocked() ? Colors.error : Colors.textPrimary
            }
        }
    }

    MouseArea {
        anchors.fill: parent
        cursorShape: Qt.PointingHandCursor
        onClicked: {
            // Offer Acknowledge & Arm only when an
            // acknowledgment can actually allow the arm. Hard blocks (no or
            // stale telemetry, Training, stale data) go to the checklist instead.
            var v = QGroundControl.multiVehicleManager.activeVehicle
            var d = (_gate && !(v && v.armed)) ? _gate.previewArm() : null
            if (d && d.verdict === "needsAck") {
                armGateDialogLoader.active = true
            } else {
                mainWindow.showAnalyzeTool()
            }
        }
    }

    ADL.ArmGateDialogLoader {
        id: armGateDialogLoader
        criticalFailCount: _pfm ? _pfm.failedChecks : 0
        manualFailCount: _pfm ? _pfm.pendingChecks : 0
onAccepted: {
                // Route through the single gate-checked arm path; the dialog only
                // completes after the operator acknowledged the override (gate open).
                if (typeof TelemetryProvider !== 'undefined' && TelemetryProvider) {
                    TelemetryProvider.arm()
                } else {
                    // No TelemetryProvider available: cannot arm through gate.
                    // Do NOT fall back to mainWindow.armVehicleRequest() as that
                    // bypasses the ArmingGate entirely. The gate is the single
                    // source of truth; if the provider is unavailable, arm is denied.
                    qCWarning("preflighttoolbar") << "Arm requested but TelemetryProvider unavailable — arm denied by gate"
                }
            }
    }
}
