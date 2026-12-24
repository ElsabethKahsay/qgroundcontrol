// The GCS is flying and the remote wants control back: its signal returned or
// its mode switch was flipped. The GCS keeps the sticks until the pilot checks
// the remote's throttle (the remote gets only the throttle for a moment while
// the GCS reads it), ticks the waiver and hands over. For 3 s after that the
// GCS watches and takes control back if the throttle is far from the middle
// or the drone drops.

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import com.uav.preflight 1.0

Dialog {
    id: root
    objectName: "rcHandoverDialog"

    property var controller: (typeof RcFailsafe !== "undefined") ? RcFailsafe : null
    /// Who signs the waiver: the session's operator, or a name typed here.
    readonly property string operatorName: (typeof OperatorManager !== "undefined" && OperatorManager
                                            && OperatorManager.currentOperatorName) ? OperatorManager.currentOperatorName : ""
    readonly property string pilotName: operatorName.length > 0 ? operatorName : nameField.text.trim()

    readonly property bool _wanted: !!controller && controller.state === "gcsFlying" && controller.handover !== ""
    readonly property bool _modeSwitch: !!controller && controller.handover === "modeSwitch"
    readonly property string _check: controller ? controller.stickCheck : ""
    readonly property int _checkPct: controller && controller.stickCheckThrottle >= 0
                                     ? Math.round(controller.stickCheckThrottle * 100) : -1

    modal: true
    closePolicy: Popup.NoAutoClose
    x: Math.round(((Overlay.overlay ? Overlay.overlay.width : (parent ? parent.width : 600)) - width) / 2)
    y: Math.round(((Overlay.overlay ? Overlay.overlay.height : (parent ? parent.height : 400)) - height) / 3)
    width: Math.min(580, (Overlay.overlay ? Overlay.overlay.width : 600) * 0.95)
    padding: Config.spacingLarge

    function _sync() {
        if (_wanted && !opened) {
            waiver.checked = false
            open()
        } else if (!_wanted && opened) {
            close()
        }
    }
    Component.onCompleted: { Config.applyDarkPalette(root); _sync() }
    on_WantedChanged: _sync()

    background: Rectangle {
        color: Colors.surface
        border.color: Colors.warning
        border.width: 2
        radius: Config.radiusMedium
    }

    header: Rectangle {
        color: Colors.checkWarnDim
        radius: Config.radiusMedium
        implicitHeight: 52
        Text {
            anchors.centerIn: parent
            width: parent.width - 2 * Config.spacingLarge
            horizontalAlignment: Text.AlignHCenter
            elide: Text.ElideRight
            text: root._modeSwitch
                  ? qsTr("The remote's mode switch chose %1").arg(root.controller ? root.controller.handoverMode : "")
                  : root.controller && root.controller.wholeFlight ? qsTr("Give control to the remote")
                  : qsTr("The remote is asking for control")
            font.pixelSize: Config.fontSizeDialogTitle
            font.bold: true
            color: Colors.textPrimary
        }
    }

    ColumnLayout {
        width: root.availableWidth
        spacing: Config.spacingMedium

        Text {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            font.pixelSize: Config.fontSizeBody
            color: Colors.textPrimary
            text: root._modeSwitch
                  ? qsTr("The drone is flying %1, set by the remote. The GCS still has the sticks. Hand control to the remote?")
                        .arg(root.controller ? root.controller.handoverMode : "")
                  : root.controller && root.controller.wholeFlight
                    ? qsTr("The GCS keeps control until you hand over. Hand control to the remote?")
                  : qsTr("A switch on the remote moved: its signal is back. The GCS keeps control until you hand over. Hand control to the remote?")
        }
        Text {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            font.pixelSize: Config.fontSizeSmall
            color: Colors.textSecondary
            text: qsTr("Ask the remote's pilot to centre the sticks with the throttle in the middle, then check it. After the hand-over the GCS watches for 3 s and takes control back if the throttle is low or high, or the drone drops.")
        }

        // The stick check: the hand-over needs a passing one
        RowLayout {
            Layout.fillWidth: true
            spacing: Config.spacingMedium
            CustomButton {
                objectName: "rcStickCheckButton"
                enabled: root._check !== "checking"
                text: root._check === "" ? qsTr("Check the remote's throttle") : qsTr("Check again")
                onClicked: if (root.controller) root.controller.checkSticks()
            }
            Text {
                objectName: "rcStickCheckText"
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                font.pixelSize: Config.fontSizeSmall
                font.bold: root._check !== ""
                color: root._check === "ok" ? Colors.success
                     : root._check === "" || root._check === "checking" ? Colors.textSecondary
                     : Colors.warning
                text: {
                    switch (root._check) {
                    case "checking":
                        return qsTr("Checking: the remote has the throttle for a moment…")
                    case "ok":
                        return qsTr("Remote throttle at %1 %: centred.").arg(root._checkPct)
                    case "bad":
                        return root._checkPct >= 0
                               ? qsTr("Remote throttle at %1 %: ask its pilot to centre it, then check again.").arg(root._checkPct)
                               : qsTr("The drone dropped during the check: the GCS took the throttle back.")
                    case "noReading":
                        return qsTr("No reading from the remote: check its signal, then check again.")
                    default:
                        return qsTr("The GCS gives the remote only the throttle for about a second and reads it.")
                    }
                }
            }
        }

        TextField {
            id: nameField
            objectName: "rcWaiverName"
            visible: root.operatorName.length === 0
            Layout.fillWidth: true
            Layout.preferredHeight: Config.controlHeight
            placeholderText: qsTr("Your name (for the waiver)")
        }

        CheckBox {
            id: waiver
            objectName: "rcWaiverCheck"
            Layout.fillWidth: true
            text: qsTr("The remote's pilot is ready, the sticks are centred with the throttle in the middle, and I hand them control.")
            contentItem: Text {
                leftPadding: waiver.indicator.width + waiver.spacing
                text: waiver.text
                wrapMode: Text.Wrap
                font.pixelSize: Config.fontSizeSmall
                color: Colors.textPrimary
                verticalAlignment: Text.AlignVCenter
            }
        }
        Text {
            visible: waiver.checked && root.pilotName.length === 0
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            font.pixelSize: Config.fontSizeSmall
            color: Colors.warning
            text: qsTr("Enter your name to sign the waiver.")
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: Config.spacingMedium
            CustomButton {
                objectName: "rcKeepControlButton"
                Layout.fillWidth: true
                text: root._modeSwitch ? qsTr("Keep GCS control (back to %1)").arg(root.controller && root.controller.limited ? root.controller.limitedName : qsTr("Loiter"))
                                       : qsTr("Keep GCS control")
                onClicked: if (root.controller) root.controller.keepControl()
            }
            CustomButton {
                objectName: "rcHandOverButton"
                Layout.fillWidth: true
                variant: "primary"
                enabled: waiver.checked && root.pilotName.length > 0 && root._check === "ok"
                text: qsTr("Hand over to the remote")
                onClicked: if (root.controller) root.controller.handOver(root.pilotName)
            }
        }
    }
}
