import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import com.uav.preflight 1.0

Rectangle {
    id: root
    Component.onCompleted: Config.applyDarkPalette(root)
    color: Colors.footerBg
    border.color: Colors.border
    border.width: 1

    readonly property bool gateOpen: {
        if (FlightSession.isTraining) return false
        if (ArmingGate.overrideActive) return true
        return PreflightManager.allMandatoryPassed
    }

    readonly property int blockerCount: FlightSession.isTraining ? 0 : PreflightChecklistModel.blockingFailedCount
    readonly property int waitingCount: typeof PreflightManager !== "undefined" && PreflightManager ? PreflightManager.pendingChecks : 0

    // Closed with nothing failed means required checks are still running.
    function closedText() {
        if (blockerCount > 0)
            return blockerCount === 1 ? qsTr("Closed \u2014 1 check failed") : qsTr("Closed \u2014 %1 checks failed").arg(blockerCount)
        if (waitingCount > 0)
            return waitingCount === 1 ? qsTr("Closed \u2014 waiting for 1 check") : qsTr("Closed \u2014 waiting for %1 checks").arg(waitingCount)
        return qsTr("Closed \u2014 waiting for checks")
    }

    // Result of the last force-arm attempt; non-empty = the funnel REFUSED
    // (airborne / takeoff / no vehicle) and nothing was sent.
    property string forceArmRefusal: ""

    // Single force-arm path. ArmingGate.forceArm() only opened the bounded
    // override window and sent NO command, so this button armed nothing. The
    // funnel opens the override AND sends the one arm command; its returned
    // refusal is surfaced to the operator.
    function requestForceArm(pilot, reason) {
        if (typeof TelemetryProvider === 'undefined' || !TelemetryProvider) {
            forceArmRefusal = qsTr("Telemetry bridge unavailable")
            return
        }
        var refusal = TelemetryProvider.forceArm(pilot, reason)
        forceArmRefusal = refusal ? refusal : ""
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Config.spacingMedium
        anchors.rightMargin: Config.spacingMedium
        spacing: Config.spacingMedium

        // Gate icon + status
        Rectangle {
            Layout.preferredWidth: 28
            Layout.preferredHeight: 28
            radius: height / 2
            color: gateOpen ? Colors.successDim : Colors.errorDim
            border.color: gateOpen ? Colors.success : Colors.error
            border.width: 2

            Text {
                anchors.centerIn: parent
                text: gateOpen ? "\u2713" : "\u2717"
                font.pixelSize: Config.fontSizeDialog
                font.bold: true
                color: gateOpen ? Colors.success : Colors.error
            }
        }

        ColumnLayout {
            spacing: 0
            Text {
                text: FlightSession.isTraining ? qsTr("Training Session")
                      : qsTr("Arming Gate")
                font.pixelSize: Config.fontSizeSmall
                font.bold: true
                color: Colors.textPrimary
            }
            Text {
                text: FlightSession.isTraining ? "Arming disabled"
                      : gateOpen ? "Open \u2014 arm allowed"
                      : root.closedText()
                font.pixelSize: Config.fontSizeSmall
                color: FlightSession.isTraining ? Colors.warning : gateOpen ? Colors.success
                       : blockerCount > 0 ? Colors.error : Colors.warning
            }
        }

        Item { Layout.fillWidth: true }

        // Training badge
        Rectangle {
            Layout.preferredWidth: 96
            Layout.preferredHeight: 32
            radius: height / 2
            color: Colors.warningDim
            visible: FlightSession.isTraining
            border.color: Colors.warning
            border.width: 1

            Text {
                anchors.centerIn: parent
                text: qsTr("TRAINING")
                font.pixelSize: Config.fontSizeSmall
                font.bold: true
                color: Colors.warning
            }
        }

        // FORK PATCH: the one-tap "Override" button is removed. It opened a
        // 30 s window in which every arm from every path passed. Overrides go
        // through the acknowledge dialog only.

        // Force Arm button — bench use only: shown in a Testing session
        // while the gate is denying, and always behind forceArmConfirm.
        CustomButton {
            Layout.preferredHeight: 32
            Layout.preferredWidth: 104
            visible: FlightSession.isTesting && !gateOpen
            variant: "danger"
            text: qsTr("Force Arm")
            onClicked: forceArmConfirm.open()
        }

        // Force-arm refusal from the funnel (e.g. vehicle airborne).
        Text {
            Layout.fillWidth: true
            Layout.preferredWidth: 0
            text: root.forceArmRefusal
            font.pixelSize: Config.fontSizeSmall
            color: Colors.error
            wrapMode: Text.WordWrap
            visible: root.forceArmRefusal.length > 0
        }
    }

    // Force-arm confirmation: pilot name and reason are required before the
    // command is sent. 2989 also bypasses ArduPilot's own pre-arm checks.
    Dialog {
        id: forceArmConfirm
        parent: Overlay.overlay
        anchors.centerIn: parent
        modal: true
        title: qsTr("Force Arm (bench only)")
        header: Label {
            text: forceArmConfirm.title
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

        onAboutToShow: {
            pilotField.text = ""
            reasonField.text = ""
            propsOffBox.checked = false
        }

        Component.onCompleted: { Config.applyDarkPalette(forceArmConfirm); _updateOk() }
        function _updateOk() {
            var ok = standardButton(Dialog.Ok)
            if (ok)
                ok.enabled = pilotField.text.trim().length > 0
                          && reasonField.text.trim().length > 0
                          && propsOffBox.checked
        }

        ColumnLayout {
            spacing: Config.spacingSmall

            Text {
                Layout.preferredWidth: 360
                text: qsTr("Force arm skips the preflight gate and ArduPilot's pre-arm checks. Use it only on the bench with propellers removed.")
                font.pixelSize: Config.fontSizeSmall
                color: Colors.warning
                wrapMode: Text.WordWrap
            }
            TextField {
                id: pilotField
                Layout.fillWidth: true
                placeholderText: qsTr("Pilot name")
                onTextChanged: forceArmConfirm._updateOk()
            }
            TextField {
                id: reasonField
                Layout.fillWidth: true
                placeholderText: qsTr("Reason")
                onTextChanged: forceArmConfirm._updateOk()
            }
            CheckBox {
                id: propsOffBox
                text: qsTr("Propellers are removed")
                onCheckedChanged: forceArmConfirm._updateOk()
            }
        }

        onAccepted: {
            root.requestForceArm(pilotField.text.trim(), reasonField.text.trim())
        }
    }
}
