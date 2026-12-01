// Component: FlyQuickActions
// Purpose: Compact quick-action button column for the custom Fly view.
//   Buttons are visually consistent pill-shaped controls that mirror the
//   look of the standard QGC ToolStrip (which remains visible on the left).
//   This column sits above/alongside it and adds:
//   FORK PATCH: Takeoff, Land and Pause were removed from the stock
//   FlyViewToolStrip (dead on every firmware in this fork); Return and Force Arm
//   were removed from THIS bar so each has exactly one control.
// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 UAV Preflight Contributors

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import com.uav.preflight 1.0

import QGroundControl
import QGroundControl.ScreenTools

Item {
    id: root

    /// Currently open action ("", "flightTime", "fcStatus").
    property string checkedAction: ""
    /// True while a vehicle is connected; disables non-force-arm buttons.
    property bool hasVehicle: false

    signal actionTriggered(string action)

    // Sentinel proving THIS custom file is the one actually loaded at runtime
    // (the custom layer shares QML module caches/aliases with stock; the smoke
    // test asserts this value to prove the disk file being tested is real).
    property string productMark: "FlyQuickActions-custom-rtl2"
    objectName: "FlyQuickActions-custom-rtl2"

    implicitWidth: btnCol.implicitWidth
    implicitHeight: btnCol.implicitHeight
    // Each button says when it is usable (most need a copter; Events does not).


    // ── Shared pill button component ────────────────────────────────────
    component QuickButton: Rectangle {
        id: btn
        property string action: ""
        property string glyph:  ""
        property string label:  ""
        property string tooltip: ""
        property bool   isChecked:   root.checkedAction === action
        property bool   isActiveBtn: enabled
        // Danger style (red tint) for force arm
        property bool   isDanger: false

        width:  ScreenTools.defaultFontPixelWidth * 15
        height: ScreenTools.defaultFontPixelHeight * 2.0
        radius: height / 2
        opacity: isActiveBtn ? 1.0 : 0.40

        color: {
            if (!isActiveBtn)      return Colors.surface
            if (isDanger) {
                if (_btnMA.containsMouse) return Qt.lighter(Colors.errorFill, 1.15)
                return Qt.rgba(Colors.errorFill.r, Colors.errorFill.g, Colors.errorFill.b, 0.85)
            }
            if (isChecked)         return Colors.teal
            if (_btnMA.containsMouse) return Colors.surfaceLight
            return Colors.surface
        }
        border.color: {
            if (!isActiveBtn) return Colors.border
            if (isDanger)     return Colors.error
            if (isChecked)    return Colors.accentCyan
            if (_btnMA.containsMouse) return Colors.accentCyan
            return Qt.rgba(Colors.accentCyan.r, Colors.accentCyan.g, Colors.accentCyan.b, 0.38)
        }
        border.width: 1

        Behavior on color       { ColorAnimation { duration: 110 } }
        Behavior on border.color{ ColorAnimation { duration: 110 } }

        RowLayout {
            anchors.centerIn: parent
            spacing: ScreenTools.defaultFontPixelWidth * 0.55
            width: parent.width - ScreenTools.defaultFontPixelWidth * 1.4

            Text {
                text: btn.glyph
                font.pixelSize: Config.fontSizeBody
                color: (btn.isDanger || btn.isChecked) ? Colors.dialogText
                       : (btn.isActiveBtn ? Colors.textPrimary : Colors.textDisabled)
                Layout.alignment: Qt.AlignVCenter
            }

            Text {
                text: btn.label
                font.pixelSize: Config.fontSizeSmall
                font.weight:    Font.DemiBold
                color: (btn.isDanger || btn.isChecked) ? Colors.dialogText
                       : (btn.isActiveBtn ? Colors.textPrimary : Colors.textDisabled)
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignVCenter
                elide: Text.ElideRight
            }

            // Status badge — only shown on the Checklist button
            Rectangle {
                visible: btn.action === "checklist"
                         && root.hasVehicle
                         && typeof PreflightManager !== 'undefined'
                         && typeof PreflightChecklistModel !== 'undefined'
                width:  badgeTxt.implicitWidth + ScreenTools.defaultFontPixelWidth * 0.8
                height: ScreenTools.defaultFontPixelHeight * 1.1
                radius: height / 2
                Layout.alignment: Qt.AlignVCenter
                color: {
                    if (typeof PreflightChecklistModel === 'undefined') return "transparent"
                    var f = PreflightChecklistModel.blockingFailedCount
                    if (f > 0)  return Colors.dialogFocus
                    var p = typeof PreflightManager !== 'undefined' ? PreflightManager.pendingChecks : 0
                    if (p > 0)  return Colors.warning
                    return Colors.success
                }
                Text {
                    id: badgeTxt
                    anchors.centerIn: parent
                    font.pointSize: ScreenTools.smallFontPointSize
                    font.weight:    Font.Bold
                    color:          Colors.dialogText
                    text: {
                        if (typeof PreflightChecklistModel === 'undefined') return ""
                        var f = PreflightChecklistModel.blockingFailedCount
                        if (f > 0) return f.toString()
                        var p = typeof PreflightManager !== 'undefined' ? PreflightManager.pendingChecks : 0
                        if (p > 0) return p.toString()
                        return "OK"
                    }
                }
            }
        }

        MouseArea {
            id: _btnMA
            anchors.fill: parent
            hoverEnabled: true
            cursorShape:  Qt.PointingHandCursor
            enabled:      btn.isActiveBtn

            ToolTip.visible: containsMouse
            ToolTip.text:    btn.tooltip
            ToolTip.delay:   400

            onClicked: root.actionTriggered(btn.action)
        }
    }

    // ── Button column ────────────────────────────────────────────────────
    Column {
        id: btnCol
        spacing: Config.spacingSmall

        // Return to launch: on whenever a copter is connected and not already
        // returning (the stock Return button stays grey unless guided-mode
        // conditions hold). Asks first; the copter's own answer is shown.
        QuickButton {
            objectName: "rtlAction"
            action:   "rtl"
            glyph:    "\u2302"
            label:    qsTr("Return")
            tooltip:  qsTr("Return to launch (RTL)")
            enabled:  root.hasVehicle && !root._inRtl
        }

        // 1. Preflight Checklist: usable with no copter (its items wait for one)
        QuickButton {
            objectName: "checklistAction"
            action:   "checklist"
            glyph:    "\u2713"
            label:    qsTr("Checklist")
            tooltip:  qsTr("Open Preflight Checklist")
            enabled:  true
        }

        // 2. Flight Time detail popover
        QuickButton {
            action:   "flightTime"
            glyph:    "\u23F1"
            label:    qsTr("Flight time")
            tooltip:  qsTr("Battery & remaining flight time")
            enabled:  root.hasVehicle
        }

        // FORK PATCH: battery setup moved to the "Battery pack"
        // item in the preflight Power section (BatteryPackDialog).

        // 4. FC Status panel
        QuickButton {
            action:   "fcStatus"
            glyph:    "\u2699\uFE0F"
            label:    qsTr("FC status")
            tooltip:  qsTr("Flight controller status summary")
            enabled:  root.hasVehicle
        }

        // 5. Mission estimate: the same dialog as the preflight "Mission
        // estimate" item (result, landing charge, each waypoint, reasons).
        QuickButton {
            objectName: "missionEstimateAction"
            action:   "missionEstimate"
            glyph:    "\uD83D\uDDFA\uFE0F"
            label:    qsTr("Mission")
            tooltip:  qsTr("Mission estimate: does the mission fit the battery?")
            enabled:  root.hasVehicle
        }

        // 6. Events: the copter's messages and the GCS's own alerts (terrain,
        // crash, stopped), kept across a lost link. Open without a copter too,
        // so the history can be read after the link is gone.
        QuickButton {
            objectName: "eventsAction"
            action:   "events"
            glyph:    "\u2630"
            label:    qsTr("Events")
            tooltip:  qsTr("Messages and alerts from this session")
            enabled:  true
        }

        // FORK PATCH: the Disarm button is removed (with its confirm dialog):
        // disarming is done from the RC or the stock toolbar.

        // FORK PATCH: the MANUAL/AUTO mode toggle is removed. Phase 1 is
        // RC-primary; mode changes come from the transmitter or the stock
        // flight-mode selector.
    }

    Component.onDestruction: commandResultToastTimer.stop()

    // ── Command-result toast (real feedback, not "command sent") ────────
    property string _commandResultLabel: ""
    property bool   _commandResultConfirmed: false
    property int    _commandToastSecsLeft: 0


    Timer {
        id: commandResultToastTimer
        interval: 1000
        repeat:   true
        onTriggered: {
            root._commandToastSecsLeft -= 1
            if (root._commandToastSecsLeft <= 0) {
                commandResultToastTimer.stop()
                root._commandToastSecsLeft = 0
            }
        }
    }

    Rectangle {
        id:      commandResultToast
        visible: root._commandToastSecsLeft > 0
        width:   commandResultToastRow.implicitWidth + ScreenTools.defaultFontPixelWidth * 3
        height:  ScreenTools.defaultFontPixelHeight * 2.2
        radius:  height / 2
        color:   root._commandResultConfirmed ? Qt.rgba(Colors.successFill.r, Colors.successFill.g, Colors.successFill.b, 0.93)
                                          : Qt.rgba(Colors.warningFill.r, Colors.warningFill.g, Colors.warningFill.b, 0.92)
        border.color: root._commandResultConfirmed ? Qt.rgba(Colors.success.r, Colors.success.g, Colors.success.b, 0.55)
                                               : Qt.rgba(Colors.warning.r, Colors.warning.g, Colors.warning.b, 0.55)
        border.width: 1
        x: 0
        y: btnCol.y + btnCol.height + ScreenTools.defaultFontPixelHeight * 0.5
        z: QGroundControl.zOrderWidgets + 5

        Behavior on opacity { NumberAnimation { duration: 200 } }
        opacity: root._commandToastSecsLeft > 0 ? 1.0 : 0.0

        Row {
            id:               commandResultToastRow
            anchors.centerIn: parent
            spacing:          ScreenTools.defaultFontPixelWidth * 0.6

            Text {
                text:           root._commandResultConfirmed ? "\u2713" : "\u26A0"
                font.pixelSize: Config.fontSizeBody
                color:          Colors.textPrimary
                anchors.verticalCenter: parent.verticalCenter
            }
            Text {
                text:           root._commandResultLabel
                font.pixelSize: Config.fontSizeSmall
                font.weight:    Font.DemiBold
                color:          Colors.textPrimary
                anchors.verticalCenter: parent.verticalCenter
            }
        }
    }

    // FORK PATCH: the Force-Arm confirm dialog was removed from this bar along with
    // its button. Force arm is reachable only from ArmGatePanel, which collects the
    // acknowledgement before calling TelemetryProvider.forceArm().

    // ── Return to launch ───────────────────────────────────────────────
    // Sent through TelemetryProvider.returnToLaunch() (ArduPilot's RTL mode
    // command); its rtlCommandCompleted says whether the copter really went
    // into RTL, shown in the result toast.
    readonly property var _bridge: typeof TelemetryProvider !== "undefined" ? TelemetryProvider : null
    readonly property bool _inRtl: !!_bridge && _bridge.flightMode.toUpperCase().indexOf("RTL") !== -1

    Dialog {
        id:              rtlDialog
        objectName:      "rtlConfirmDialog"
        title:           qsTr("Return to launch?")
        header: Label {
            text: rtlDialog.title
            visible: text.length > 0
            font.bold: true
            font.pixelSize: Config.fontSizeDialogTitle
            color: Colors.textPrimary
            elide: Label.ElideRight
            padding: Config.spacingMedium
            bottomPadding: 0
            background: Rectangle { color: "transparent" }
        }
        standardButtons: Dialog.Ok | Dialog.Cancel
        modal:           true
        closePolicy:     Popup.CloseOnEscape
        anchors.centerIn: Overlay.overlay
        width:           ScreenTools.defaultFontPixelWidth * 40

        Text {
            width:    parent.width
            wrapMode: Text.WordWrap
            text:     qsTr("The copter flies home and lands (ArduPilot RTL). You can take over at any time with the remote.")
            font.pixelSize: Config.fontSizeSmall
            color:    Colors.textPrimary
        }
        onAccepted: {
            if (root._bridge && !root._bridge.returnToLaunch())
                root._showCommandResult(false, qsTr("RTL not sent: no copter connected"))
        }
    }

    function _showCommandResult(ok, label) {
        _commandResultConfirmed = ok
        _commandResultLabel = label
        _commandToastSecsLeft = 6
        commandResultToastTimer.restart()
    }

    Connections {
        target: root._bridge
        ignoreUnknownSignals: true
        function onRtlCommandCompleted(success) {
            root._showCommandResult(success, success ? qsTr("Returning to launch")
                                                     : qsTr("RTL not confirmed by the copter"))
        }
    }

    Connections {
        target: root
        function onActionTriggered(action) {
            if (action === "rtl")
                rtlDialog.open()
        }
    }
}