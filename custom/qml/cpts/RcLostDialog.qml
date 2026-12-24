// Asks the pilot what to do when the RC remote's signal is lost, or when the
// GCS link drops while flying from the GCS: let the copter's own failsafe
// carry on, go back to the mission if one was interrupted, or fly from the
// GCS (which needs a second confirmation). With no answer the failsafe
// simply carries on; the GCS never takes over by itself.

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import com.uav.preflight 1.0

Dialog {
    id: root
    objectName: "rcLostDialog"

    /// The RcFailsafeController (context property "RcFailsafe").
    property var controller: (typeof RcFailsafe !== "undefined") ? RcFailsafe : null
    /// Page 2: confirming "Fly from the GCS".
    property bool confirming: false
    /// Limited mode chosen on the confirm page; defaults to "GPS not good".
    property bool limitedChoice: false
    /// Limited mode is Stabilize, not AltHold; starts from this aircraft's setting.
    property bool stabilizeChoice: false

    readonly property bool _wanted: !!controller && controller.state === "rcLost" && controller.askOpen
    readonly property bool _linkCase: !!controller && controller.lostReason === "gcsLink"

    modal: true
    closePolicy: Popup.NoAutoClose
    x: Math.round(((Overlay.overlay ? Overlay.overlay.width : (parent ? parent.width : 600)) - width) / 2)
    y: Math.round(((Overlay.overlay ? Overlay.overlay.height : (parent ? parent.height : 400)) - height) / 3)
    width: Math.min(560, (Overlay.overlay ? Overlay.overlay.width : 600) * 0.95)
    padding: Config.spacingLarge

    function _sync() {
        if (_wanted && !opened) {
            confirming = false
            limitedChoice = !!controller && !controller.gpsGood
            stabilizeChoice = !!controller && controller.limitedStabilize
            open()
        } else if (!_wanted && opened) {
            close()
        }
    }
    Component.onCompleted: { Config.applyDarkPalette(root); _sync() }
    on_WantedChanged: _sync()

    background: Rectangle {
        color: Colors.surface
        border.color: Colors.error
        border.width: 2
        radius: Config.radiusMedium
    }

    header: Rectangle {
        color: Colors.errorDim
        radius: Config.radiusMedium
        implicitHeight: 52
        Text {
            anchors.centerIn: parent
            text: root.confirming ? qsTr("Fly from the GCS?")
                                  : (root._linkCase ? qsTr("Link to the drone was lost") : qsTr("RC signal lost"))
            font.pixelSize: Config.fontSizeDialogTitle
            font.bold: true
            color: Colors.textPrimary
        }
    }

    ColumnLayout {
        width: root.availableWidth
        spacing: Config.spacingMedium

        // ---- page 1: the choice
        Text {
            visible: !root.confirming
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            font.pixelSize: Config.fontSizeBody
            color: Colors.textPrimary
            text: root._linkCase
                  ? qsTr("The GCS controls stopped reaching the drone, and the RC signal is still lost. The drone's RC failsafe: %1.")
                        .arg(root.controller ? root.controller.failsafeAction : "")
                  : qsTr("The remote's signal is lost. The drone's RC failsafe: %1.")
                        .arg(root.controller ? root.controller.failsafeAction : "")
        }
        Text {
            visible: !root.confirming
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            font.pixelSize: Config.fontSizeSmall
            color: Colors.textSecondary
            text: qsTr("Now: %1 · GPS %2").arg(root.controller && root.controller.mode ? root.controller.mode : "—")
                  .arg(root.controller && root.controller.gpsGood ? qsTr("good")
                       : qsTr("NOT reliable (%1): limited mode is advised").arg(root.controller && root.controller.gpsReason ? root.controller.gpsReason : qsTr("no fix")))
        }
        // Lost during a mission: back to the plan, without the remote.
        CustomButton {
            objectName: "rcContinueMissionButton"
            visible: !root.confirming && !!root.controller && root.controller.missionOffered
            enabled: !!root.controller && root.controller.gpsGood
            Layout.fillWidth: true
            text: qsTr("Continue the mission")
            onClicked: if (root.controller) root.controller.continueMission()
        }
        Text {
            objectName: "rcContinueMissionNote"
            visible: !root.confirming && !!root.controller && root.controller.missionOffered
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            font.pixelSize: Config.fontSizeSmall
            color: root.controller && root.controller.gpsGood ? Colors.textSecondary : Colors.warning
            text: root.controller && root.controller.gpsGood
                  ? qsTr("The drone goes back to the plan (Auto) and flies it to its end without the remote. You can still fly from the GCS.")
                  : qsTr("Not possible: the mission needs a good GPS.")
        }
        RowLayout {
            visible: !root.confirming
            Layout.fillWidth: true
            spacing: Config.spacingMedium
            CustomButton {
                objectName: "rcLetFailsafeButton"
                Layout.fillWidth: true
                text: qsTr("Let the failsafe continue")
                onClicked: if (root.controller) root.controller.letFailsafeContinue()
            }
            CustomButton {
                objectName: "rcFlyFromGcsButton"
                Layout.fillWidth: true
                variant: "primary"
                text: qsTr("Fly from the GCS")
                onClicked: {
                    root.limitedChoice = !!root.controller && !root.controller.gpsGood
                    root.confirming = true
                }
            }
        }

        // ---- page 2: confirm
        Text {
            visible: root.confirming
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            font.pixelSize: Config.fontSizeBody
            color: Colors.textPrimary
            text: qsTr("You will fly the drone with the GCS controls. Its failsafe stops.")
        }
        Text {
            visible: root.confirming
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            font.pixelSize: Config.fontSizeSmall
            color: root.limitedChoice ? Colors.warning : Colors.textSecondary
            text: root.limitedChoice
                  ? (root.controller ? root.controller.limitedHint(root.stabilizeChoice) : "") + " "
                    + qsTr("With a bad GPS, the GCS switches to Loiter by itself once the GPS has been good for 5 s.")
                  : qsTr("Loiter: it holds its position and height when you let go of the controls.")
        }
        CheckBox {
            objectName: "rcLimitedCheck"
            visible: root.confirming
            text: root.controller && !root.controller.gpsGood
                  ? qsTr("Limited mode (GPS is not reliable)")
                  : qsTr("Limited mode (I do not trust the GPS)")
            checked: root.limitedChoice
            onToggled: root.limitedChoice = checked
        }
        RowLayout {
            visible: root.confirming && root.limitedChoice
            Layout.fillWidth: true
            Layout.leftMargin: Config.spacingLarge
            spacing: Config.spacingMedium
            RadioButton {
                objectName: "rcAltHoldRadio"
                text: qsTr("AltHold (recommended)")
                checked: !root.stabilizeChoice
                onClicked: root.stabilizeChoice = false
            }
            RadioButton {
                objectName: "rcStabilizeRadio"
                text: qsTr("Stabilize")
                checked: root.stabilizeChoice
                onClicked: root.stabilizeChoice = true
            }
        }
        RowLayout {
            visible: root.confirming
            Layout.fillWidth: true
            spacing: Config.spacingMedium
            CustomButton {
                objectName: "rcCancelButton"
                Layout.fillWidth: true
                text: qsTr("Cancel")
                onClicked: root.confirming = false
            }
            CustomButton {
                objectName: "rcConfirmButton"
                Layout.fillWidth: true
                variant: "primary"
                text: qsTr("Confirm: fly from the GCS")
                onClicked: {
                    if (!root.controller) return
                    root.controller.useStabilize(root.stabilizeChoice)
                    root.controller.takeControl(root.limitedChoice)
                }
            }
        }
    }
}
