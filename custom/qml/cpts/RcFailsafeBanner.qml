// The strip at the top of the Fly view while the RC is lost, while the GCS is
// flying, during the watch after a hand-over, and for one message after that.
// While the GCS flies it also carries the notice when the drone changes mode
// by itself (EKF or battery failsafe), the message when the GCS switches
// between Loiter and limited mode because the GPS changed, and the pilot's own
// choice between the two, and between AltHold and Stabilize in limited mode.

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import com.uav.preflight 1.0

Rectangle {
    id: root
    objectName: "rcFailsafeBanner"

    property var controller: (typeof RcFailsafe !== "undefined") ? RcFailsafe : null
    readonly property string _state: controller ? controller.state : "normal"
    readonly property bool _notice: !!controller && controller.droneModeNotice !== ""
    property bool _confirmGiveBack: false
    /// "" or the mode change waiting for the pilot's confirmation: "limited" / "loiter" / "swap"
    /// ("swap": from AltHold to Stabilize or back)
    property string _confirmMode: ""

    /// GCS mode with the remote flying: "Fly from the GCS" is offered.
    readonly property bool _canTake: !!controller && controller.canTakeFromRemote
    property bool _confirmTake: false
    readonly property bool _onPad: !!controller && controller.onPad

    visible: _state !== "normal" || _canTake || (!!controller && controller.message !== "")
    implicitWidth: Math.min(760, (parent ? parent.width : 800) - 2 * Config.spacingLarge)
    implicitHeight: col.implicitHeight + 2 * Config.spacingSmall
    radius: Config.radiusMedium
    border.width: 2
    color: _state === "rcLost" ? Colors.errorDim
         : _state === "gcsFlying" ? (controller && controller.limited ? Colors.checkWarnDim : Colors.surface)
         : Colors.surface
    border.color: _state === "rcLost" ? Colors.error
                : _state === "gcsFlying" ? (controller && controller.limited ? Colors.warning : Colors.skywinAccent)
                : _state === "watch" ? Colors.warning : Colors.divider

    on_StateChanged: { _confirmGiveBack = false; _confirmMode = ""; _confirmTake = false }
    on_CanTakeChanged: _confirmTake = false
    // The mode changed under an open question: ask again from the start.
    Connections {
        target: root.controller
        function onChanged() {
            if (root._confirmMode === "swap" && !root.controller.limited)
                root._confirmMode = ""
        }
    }

    ColumnLayout {
        id: col
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        anchors.margins: Config.spacingMedium
        spacing: Config.spacingSmall

        RowLayout {
            Layout.fillWidth: true
            spacing: Config.spacingMedium

            Text {
                objectName: "rcBannerText"
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                font.pixelSize: Config.fontSizeBody
                font.bold: root._state !== "normal"
                color: Colors.textPrimary
                text: {
                    var c = root.controller
                    if (!c) return ""
                    switch (root._state) {
                    case "rcLost":
                        if (c.missionContinued)
                            return qsTr("RC LOST · flying the mission without the remote · now %1").arg(c.mode || "—")
                        return c.lostReason === "gcsLink"
                               ? qsTr("GCS LINK WAS LOST · RC still lost · its failsafe: %1 · now %2").arg(c.failsafeAction).arg(c.mode || "—")
                               : qsTr("RC LOST · its failsafe: %1 · now %2").arg(c.failsafeAction).arg(c.mode || "—")
                    case "gcsFlying":
                        if (c.onPad)
                            return qsTr("GCS HAS THE CONTROLS · on the ground, armed · now %1").arg(c.mode || "—")
                        return c.limited
                               ? qsTr("LIMITED · no GPS hold · FLYING FROM THE GCS (%1) · now %2").arg(c.limitedName).arg(c.mode || "—")
                               : qsTr("FLYING FROM THE GCS · now %1").arg(c.mode || "—")
                    case "watch":
                        return qsTr("REMOTE HAS CONTROL · GCS watching %1 s").arg(Math.ceil(c.watchLeftMs / 1000))
                    default:
                        return c.message !== "" ? c.message
                                                : qsTr("GCS MODE · the remote is flying · now %1").arg(c.mode || "—")
                    }
                }
            }

            CustomButton {
                objectName: "rcBannerFlyButton"
                visible: root._state === "rcLost" && !!root.controller && !root.controller.askOpen
                variant: "primary"
                text: qsTr("Fly from the GCS")
                onClicked: root.controller.reopenAsk()
            }
            SpinBox {
                id: takeOffAlt
                objectName: "rcTakeOffAlt"
                visible: root._onPad
                from: 2
                to: 30
                value: 5
                editable: true
                textFromValue: function(v) { return v + " m" }
                valueFromText: function(t) { return parseInt(t) || 5 }
            }
            CustomButton {
                id: takeOffButton
                objectName: "rcTakeOffButton"
                property bool confirming: false
                visible: root._onPad
                onVisibleChanged: confirming = false
                enabled: !!root.controller && root.controller.canTakeOff
                variant: "primary"
                text: confirming ? qsTr("Confirm: take off to %1 m").arg(takeOffAlt.value) : qsTr("Take off")
                onClicked: {
                    if (confirming)
                        root.controller.takeOff(takeOffAlt.value)
                    confirming = !confirming
                }
            }
            CustomButton {
                objectName: "rcTakeButton"
                visible: root._canTake && !root._confirmTake
                text: qsTr("Fly from the GCS")
                onClicked: root._confirmTake = true
            }
            CustomButton {
                objectName: "rcTakeConfirmButton"
                visible: root._canTake && root._confirmTake
                baseColor: Colors.warningFill
                textColor: Colors.textInverse
                text: qsTr("Confirm: take it from the remote")
                onClicked: root.controller.takeFromRemote()
            }
            CustomButton {
                visible: root._canTake && root._confirmTake
                text: qsTr("Cancel")
                onClicked: root._confirmTake = false
            }
            CustomButton {
                objectName: "rcOfferButton"
                visible: root._state === "gcsFlying" && root.controller.wholeFlight && !root._onPad
                         && root._confirmMode === "" && root.controller.handover === ""
                text: qsTr("Give control to the RC")
                onClicked: root.controller.offerToRemote()
            }
            CustomButton {
                // The pilot's own choice: limited mode at any time, Loiter with a
                // good GPS. It holds until the GPS changes again.
                objectName: "rcBannerModeButton"
                visible: root._state === "gcsFlying" && root._confirmMode === "" && !root._onPad
                         && !root._confirmGiveBack && !root._notice
                enabled: !!root.controller && (!root.controller.limited || root.controller.gpsGood)
                text: root.controller && root.controller.limited ? qsTr("Back to Loiter") : qsTr("Limited mode")
                onClicked: root._confirmMode = root.controller.limited ? "loiter" : "limited"
            }
            CustomButton {
                objectName: "rcBannerSwapButton"
                visible: root._state === "gcsFlying" && root._confirmMode === ""
                         && !root._confirmGiveBack && !root._notice && root.controller.limited
                text: root.controller && root.controller.limitedStabilize ? qsTr("Use AltHold") : qsTr("Use Stabilize")
                onClicked: root._confirmMode = "swap"
            }
            CustomButton {
                objectName: "rcBannerGiveBackButton"
                visible: root._state === "gcsFlying" && !root.controller.wholeFlight && !root._confirmGiveBack && root._confirmMode === ""
                text: qsTr("Give back to the failsafe")
                onClicked: root._confirmGiveBack = true
            }
            CustomButton {
                objectName: "rcBannerGiveBackConfirm"
                visible: root._state === "gcsFlying" && root._confirmGiveBack
                baseColor: Colors.warningFill
                textColor: Colors.textInverse
                text: qsTr("Confirm: back to %1").arg(root.controller ? root.controller.failsafeAction : "")
                onClicked: root.controller.giveBackToFailsafe()
            }
            CustomButton {
                visible: root._state === "gcsFlying" && root._confirmGiveBack
                text: qsTr("Cancel")
                onClicked: root._confirmGiveBack = false
            }
            CustomButton {
                objectName: "rcBannerOkButton"
                visible: root._state === "normal" && !!root.controller && root.controller.message !== ""
                text: qsTr("OK")
                onClicked: root.controller.clearMessage()
            }
        }

        // RC lost with an unreliable GPS: the copter's EKF failsafe will land it.
        Text {
            objectName: "rcBannerGpsHint"
            visible: root._state === "rcLost" && !!root.controller && !root.controller.gpsGood
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            font.pixelSize: Config.fontSizeSmall
            font.bold: true
            color: Colors.warning
            text: qsTr("GPS is unreliable (%1): the drone may land by itself. Flying from the GCS in limited mode stops that.")
                  .arg(root.controller ? (root.controller.gpsReason || qsTr("no fix")) : "")
        }

        // Confirming a change of mode
        RowLayout {
            objectName: "rcModeConfirm"
            visible: root._state === "gcsFlying" && root._confirmMode !== ""
            Layout.fillWidth: true
            spacing: Config.spacingMedium
            Text {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                font.pixelSize: Config.fontSizeSmall
                font.bold: true
                color: root._confirmMode === "loiter" ? Colors.textPrimary : Colors.warning
                text: {
                    var c = root.controller
                    if (!c || root._confirmMode === "loiter")
                        return qsTr("Loiter: it holds its position and height when you let go of the controls.")
                    var stab = root._confirmMode === "swap" ? !c.limitedStabilize : c.limitedStabilize
                    return (stab ? qsTr("Stabilize: ") : qsTr("AltHold: ")) + c.limitedHint(stab)
                }
            }
            CustomButton {
                objectName: "rcConfirmLimitedButton"
                visible: root._confirmMode === "limited"
                baseColor: Colors.warningFill
                textColor: Colors.textInverse
                text: qsTr("Confirm: limited mode")
                onClicked: { root.controller.setLimited(true); root._confirmMode = "" }
            }
            CustomButton {
                objectName: "rcConfirmSwapButton"
                visible: root._confirmMode === "swap"
                baseColor: Colors.warningFill
                textColor: Colors.textInverse
                text: root.controller && root.controller.limitedStabilize ? qsTr("Confirm: AltHold") : qsTr("Confirm: Stabilize")
                onClicked: { root.controller.useStabilize(!root.controller.limitedStabilize); root._confirmMode = "" }
            }
            CustomButton {
                objectName: "rcConfirmLoiterButton"
                visible: root._confirmMode === "loiter"
                variant: "primary"
                enabled: !!root.controller && root.controller.gpsGood
                text: qsTr("Confirm: Loiter")
                onClicked: { root.controller.setLimited(false); root._confirmMode = "" }
            }
            CustomButton {
                objectName: "rcModeCancelButton"
                text: qsTr("Cancel")
                onClicked: root._confirmMode = ""
            }
        }

        // How the remote asks for control back: the GCS cannot see its signal
        // return while flying (ArduPilot reports RC healthy on the GCS controls).
        Text {
            objectName: "rcBannerSwitchHint"
            visible: root._state === "gcsFlying" && !!root.controller && root.controller.handover === ""
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            font.pixelSize: Config.fontSizeSmall
            color: Colors.textSecondary
            text: root._onPad ? qsTr("The controls work once you take off. The remote's sticks do nothing; its mode switch and its GCS cut-off switch still work.")
                : root.controller && root.controller.wholeFlight
                  ? qsTr("The remote's sticks do nothing. Its pilot flips the mode switch to ask for control, or the GCS cut-off switch to take it.")
                  : qsTr("When the remote's signal is back, its pilot flips any switch to ask for control.")
        }

        // A message while flying: the GCS switched mode because the GPS
        // changed, or took control back after a hand-over
        Text {
            visible: root._state === "gcsFlying" && !!root.controller && root.controller.message !== ""
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            font.pixelSize: Config.fontSizeSmall
            color: Colors.warning
            text: root.controller ? root.controller.message : ""
        }

        // The drone changed mode by itself while the GCS flies
        RowLayout {
            objectName: "rcDroneModeNotice"
            visible: root._state === "gcsFlying" && root._notice
            Layout.fillWidth: true
            spacing: Config.spacingMedium
            Text {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                font.pixelSize: Config.fontSizeSmall
                font.bold: true
                color: Colors.warning
                text: qsTr("The drone switched to %1 by itself (its own failsafe).").arg(root.controller ? root.controller.droneModeNotice : "")
            }
            CustomButton {
                objectName: "rcNoticeLoiter"
                visible: !!root.controller && root.controller.gpsGood
                text: qsTr("Back to Loiter")
                onClicked: root.controller.answerDroneMode(true, false)
            }
            CustomButton {
                objectName: "rcNoticeLimited"
                baseColor: Colors.warningFill
                textColor: Colors.textInverse
                text: qsTr("Limited mode (%1)").arg(root.controller ? root.controller.limitedName : "")
                onClicked: root.controller.answerDroneMode(true, true)
            }
            CustomButton {
                objectName: "rcNoticeAccept"
                text: qsTr("Let it")
                onClicked: root.controller.answerDroneMode(false, false)
            }
        }
    }
}
