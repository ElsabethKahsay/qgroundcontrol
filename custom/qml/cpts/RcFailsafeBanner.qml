// The strip at the top of the Fly view while the RC is lost, while the GCS is
// flying, during the watch after a hand-over, and for one message after that.
// While the GCS flies it also carries the notice when the drone changes mode
// by itself (EKF or battery failsafe) and the switch between Loiter and
// limited mode (AltHold), which always needs the pilot to confirm.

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
    /// "" or the mode change waiting for the pilot's confirmation: "limited" / "loiter"
    property string _confirmMode: ""
    readonly property string _offer: controller && _state === "gcsFlying" && !_notice ? controller.gpsOffer : ""

    visible: _state !== "normal" || (!!controller && controller.message !== "")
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

    on_StateChanged: { _confirmGiveBack = false; _confirmMode = "" }
    on_OfferChanged: _confirmMode = ""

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
                        return c.limited
                               ? qsTr("LIMITED · drifts with the wind · FLYING FROM THE GCS (AltHold) · now %1").arg(c.mode || "—")
                               : qsTr("FLYING FROM THE GCS · now %1").arg(c.mode || "—")
                    case "watch":
                        return qsTr("REMOTE HAS CONTROL · GCS watching %1 s").arg(Math.ceil(c.watchLeftMs / 1000))
                    default:
                        return c.message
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
            CustomButton {
                // The pilot's own choice: limited mode at any time, Loiter with a good GPS.
                objectName: "rcBannerModeButton"
                visible: root._state === "gcsFlying" && root._offer === "" && root._confirmMode === ""
                         && !root._confirmGiveBack && !root._notice
                enabled: !!root.controller && (!root.controller.limited || root.controller.gpsGood)
                text: root.controller && root.controller.limited ? qsTr("Back to Loiter") : qsTr("Limited mode")
                onClicked: root._confirmMode = root.controller.limited ? "loiter" : "limited"
            }
            CustomButton {
                objectName: "rcBannerGiveBackButton"
                visible: root._state === "gcsFlying" && !root._confirmGiveBack && root._confirmMode === ""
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
                visible: root._state === "normal"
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
            text: qsTr("GPS is unreliable (%1): the drone may land by itself. Flying from the GCS in limited mode (AltHold) stops that.")
                  .arg(root.controller ? (root.controller.gpsReason || qsTr("no fix")) : "")
        }

        // What the GPS calls for while the GCS flies. Never switched without the pilot.
        RowLayout {
            objectName: "rcGpsOffer"
            visible: root._offer !== "" && root._confirmMode === ""
            Layout.fillWidth: true
            spacing: Config.spacingMedium
            Text {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                font.pixelSize: Config.fontSizeSmall
                font.bold: true
                color: root._offer === "limited" ? Colors.warning : Colors.textPrimary
                text: root._offer === "limited"
                      ? qsTr("GPS is unreliable (%1). Loiter cannot hold the position and the drone may land by itself.")
                            .arg(root.controller ? (root.controller.gpsReason || qsTr("no fix")) : "")
                      : qsTr("GPS is good again. Loiter holds the position when you let go.")
            }
            CustomButton {
                objectName: "rcGpsOfferLimited"
                visible: root._offer === "limited"
                baseColor: Colors.warningFill
                textColor: Colors.textInverse
                text: qsTr("Limited mode")
                onClicked: root._confirmMode = "limited"
            }
            CustomButton {
                objectName: "rcGpsOfferLoiter"
                visible: root._offer === "loiter"
                variant: "primary"
                text: qsTr("Back to Loiter")
                onClicked: root._confirmMode = "loiter"
            }
            CustomButton {
                objectName: "rcGpsOfferDecline"
                text: root._offer === "limited" ? qsTr("Stay in Loiter") : qsTr("Stay limited")
                onClicked: root.controller.declineGpsOffer()
            }
        }

        // Confirming a change between Loiter and limited mode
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
                color: root._confirmMode === "limited" ? Colors.warning : Colors.textPrimary
                text: root._confirmMode === "limited"
                      ? qsTr("Limited mode (AltHold): it holds its height but NOT its position; it drifts with the wind and you steer to hold it.")
                      : qsTr("Loiter: it holds its position and height when you let go of the controls.")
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
            text: qsTr("When the remote's signal is back, its pilot flips any switch to ask for control.")
        }

        // A message while flying (e.g. control taken back after a hand-over)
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
                text: qsTr("Limited mode (AltHold)")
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
