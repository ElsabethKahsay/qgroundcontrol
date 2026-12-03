// Phase 2 GCS failsafe: the controls while flying from the GCS (RC lost and
// the pilot confirmed). A click is one step (about 1 m, 1 m up or down, 15
// degrees: RcFailsafeController's measured pushes); press and hold to keep
// moving, let go to stop: in Loiter the
// drone then stops and holds its position and height; in limited mode
// (AltHold) it levels and holds its height but drifts with the wind.
//
// Laid out like a Mode 2 remote: left = throttle (up/down) and yaw (turn),
// right = pitch (forward/back) and roll (left/right). Keyboard: W/S or ↑/↓
// pitch, A/D or ←/→ roll, Q/E yaw, R/F throttle. The sticks are sent again
// every 200 ms; RcFailsafeController treats anything older than 600 ms as let
// go, so a lost key-release cannot keep the drone moving.
//
// Step 6: a status line always shows the link (round trip, packets lost), GPS,
// height, home and battery. A slow or lossy link turns it amber; no message
// for 1 s ("stale") greys the controls out and the controller sends neutral.
// If the GCS controls stop reaching the drone for RC_FS_TIMEOUT (1 s on this
// aircraft) it flies its own RC failsafe (SITL step 6); the banner then offers
// Loiter again.

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import com.uav.preflight 1.0

Rectangle {
    id: root
    objectName: "gcsFlightControls"

    property var controller: (typeof RcFailsafe !== "undefined") ? RcFailsafe : null
    readonly property bool active: !!controller && controller.state === "gcsFlying"
    readonly property bool stale: !!controller && controller.linkQuality === "stale"
    readonly property bool slow: !!controller && controller.linkQuality === "bad"
    readonly property var telemetry: (typeof TelemetryProvider !== "undefined") ? TelemetryProvider : null
    readonly property var profile: (typeof VehicleProfileManager !== "undefined") ? VehicleProfileManager : null
    // Battery: the GCS's own figures, the same as the Fly view's battery chip
    // (BatteryStatusChip): the counted charge, then the live estimate, then the FC's %;
    // time left from the motor table when linked, else the live estimate.
    readonly property int _soc: profile && profile.displaySocPct >= 0 ? profile.displaySocPct
                              : profile && profile.liveSOC >= 0 ? profile.liveSOC
                              : telemetry && telemetry.batterySocPct >= 0 ? telemetry.batterySocPct : -1
    readonly property var _pl: profile ? profile.powerLive : ({})
    readonly property double _minLeft: !!_pl && _pl.active === true && _pl.armed ? _pl.timeLeftMin
                                     : profile && profile.liveTimeMins >= 0 ? profile.liveTimeMins : -1

    visible: active
    implicitWidth: row.implicitWidth + 2 * Config.spacingMedium
    implicitHeight: col.implicitHeight + 2 * Config.spacingMedium
    radius: Config.radiusLarge
    color: Qt.rgba(Colors.surface.r, Colors.surface.g, Colors.surface.b, 0.94)
    border.width: 2
    border.color: stale ? Colors.error : (controller && controller.limited) || slow ? Colors.warning : Colors.skywinAccent

    // ---- what is held: keys and buttons
    property bool kFwd: false; property bool kBack: false
    property bool kLeft: false; property bool kRight: false
    property bool kYawL: false; property bool kYawR: false
    property bool kUp: false; property bool kDown: false

    readonly property real pitchCmd: ((kFwd || bFwd.held) ? 1 : 0) - ((kBack || bBack.held) ? 1 : 0)
    readonly property real rollCmd: ((kRight || bRight.held) ? 1 : 0) - ((kLeft || bLeft.held) ? 1 : 0)
    readonly property real yawCmd: ((kYawR || bYawR.held) ? 1 : 0) - ((kYawL || bYawL.held) ? 1 : 0)
    readonly property real throttleCmd: ((kUp || bUp.held) ? 1 : 0) - ((kDown || bDown.held) ? 1 : 0)

    function send() {
        if (controller && active)
            controller.setSticks(pitchCmd, rollCmd, yawCmd, throttleCmd)
    }
    function releaseKeys() {
        kFwd = kBack = kLeft = kRight = kYawL = kYawR = kUp = kDown = false
    }
    onPitchCmdChanged: send()
    onRollCmdChanged: send()
    onYawCmdChanged: send()
    onThrottleCmdChanged: send()
    onStaleChanged: if (stale) releaseKeys()
    onActiveChanged: {
        releaseKeys()
        if (active)
            keyCatcher.forceActiveFocus()
    }

    Timer {
        interval: 200          // RcFailsafeController.kStickRefreshMs
        repeat: true
        running: root.active
        onTriggered: root.send()
    }

    // Keys: held while down; auto-repeat ignored; focus lost = let go.
    Item {
        id: keyCatcher
        objectName: "gcsKeyCatcher"
        anchors.fill: parent
        focus: root.active
        onActiveFocusChanged: if (!activeFocus) root.releaseKeys()
        function setKey(key, down) {
            if (down && root.stale)
                return key === Qt.Key_W || key === Qt.Key_Up || key === Qt.Key_S || key === Qt.Key_Down
                    || key === Qt.Key_A || key === Qt.Key_Left || key === Qt.Key_D || key === Qt.Key_Right
                    || key === Qt.Key_Q || key === Qt.Key_E || key === Qt.Key_R || key === Qt.Key_F
            switch (key) {
            case Qt.Key_W: case Qt.Key_Up:    root.kFwd = down; return true
            case Qt.Key_S: case Qt.Key_Down:  root.kBack = down; return true
            case Qt.Key_A: case Qt.Key_Left:  root.kLeft = down; return true
            case Qt.Key_D: case Qt.Key_Right: root.kRight = down; return true
            case Qt.Key_Q: root.kYawL = down; return true
            case Qt.Key_E: root.kYawR = down; return true
            case Qt.Key_R: root.kUp = down; return true
            case Qt.Key_F: root.kDown = down; return true
            }
            return false
        }
        Keys.onPressed: (event) => { if (!event.isAutoRepeat && setKey(event.key, true)) event.accepted = true
                                     else if (event.isAutoRepeat) event.accepted = true }
        Keys.onReleased: (event) => { if (!event.isAutoRepeat && setKey(event.key, false)) event.accepted = true }
        MouseArea {
            anchors.fill: parent
            onPressed: (mouse) => { keyCatcher.forceActiveFocus(); mouse.accepted = false }
        }
    }

    // A press-and-hold arrow.
    component HoldButton: Rectangle {
        id: hb
        property string label
        property bool lit: false             // held by the matching key
        readonly property bool held: ma.pressed && !root.stale
        opacity: root.stale ? 0.35 : 1.0
        implicitWidth: 56
        implicitHeight: 48
        radius: Config.radiusMedium
        color: (held || lit) ? Colors.skywinAccent : Colors.bgPrimary
        border.width: 1
        border.color: (held || lit) ? Colors.skywinAccent : Colors.divider
        Text {
            anchors.centerIn: parent
            text: hb.label
            font.pixelSize: Config.fontSizeH3
            font.bold: true
            color: (hb.held || hb.lit) ? Colors.textInverse : Colors.textPrimary
        }
        MouseArea {
            id: ma
            anchors.fill: parent
            enabled: !root.stale
            onPressed: keyCatcher.forceActiveFocus()
        }
    }

    ColumnLayout {
        id: col
        anchors.centerIn: parent
        spacing: Config.spacingSmall

        // The link and the flight, always visible
        Text {
            objectName: "gcsLinkStatus"
            Layout.alignment: Qt.AlignHCenter
            font.pixelSize: Config.fontSizeSmall
            font.bold: root.slow || root.stale
            color: root.stale ? Colors.error : root.slow ? Colors.warning : Colors.textPrimary
            text: {
                var c = root.controller
                if (!c) return ""
                var rtt = c.linkRttMs >= 0 ? qsTr("%1 ms").arg(c.linkRttMs) : qsTr("measuring")
                // QGC counts the gaps in what the drone sends; losses towards the drone are not counted
                var loss = c.linkLossPct >= 0 ? qsTr("%1 % lost from the drone").arg(Math.round(c.linkLossPct)) : qsTr("loss —")
                // Round trip: a message to the drone and its answer back (how late a press arrives, x2)
                return qsTr("Radio link to the drone: answers in %1 · %2").arg(rtt).arg(loss)
            }
        }
        Text {
            objectName: "gcsFlightStatus"
            Layout.alignment: Qt.AlignHCenter
            font.pixelSize: Config.fontSizeSmall
            color: Colors.textSecondary
            text: {
                var c = root.controller, t = root.telemetry
                if (!c) return ""
                // GPS: the fix and satellites, and the app's own judgement (GpsTrust)
                var gps = t ? qsTr("GPS %1 sats").arg(t.gpsSatellites) : qsTr("GPS")
                gps += c.gpsGood ? qsTr(" (good)") : qsTr(" (NOT reliable: %1)").arg(c.gpsReason || qsTr("no fix"))
                var parts = [gps]
                if (t) parts.push(qsTr("%1 m up").arg(Math.round(t.altitudeRelative)))
                if (c.homeDistanceM >= 0) parts.push(qsTr("home %1 m %2").arg(Math.round(c.homeDistanceM)).arg(c.homeDirection))
                if (root._soc >= 0) parts.push(qsTr("battery %1 %").arg(root._soc))
                if (root._minLeft >= 0) parts.push(qsTr("%1 min left").arg(Math.round(root._minLeft)))
                return parts.join(" · ")
            }
        }
        Text {
            objectName: "gcsStaleNote"
            visible: root.stale
            Layout.alignment: Qt.AlignHCenter
            font.pixelSize: Config.fontSizeBody
            font.bold: true
            color: Colors.error
            text: qsTr("NO MESSAGES FROM THE DRONE FOR %1 s · controls released")
                  .arg(root.controller ? (root.controller.linkAgeMs / 1000).toFixed(1) : "—")
        }
        Text {
            objectName: "gcsStaleFailsafeNote"
            visible: root.stale
            Layout.alignment: Qt.AlignHCenter
            Layout.maximumWidth: 560
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignHCenter
            font.pixelSize: Config.fontSizeSmall
            color: Colors.error
            text: qsTr("If the GCS controls stop reaching the drone for %1 s it flies its own failsafe (%2). When the link is back, the GCS offers Loiter again.")
                  .arg(root.controller ? root.controller.rcFsTimeoutS.toFixed(1) : "1")
                  .arg(root.controller ? root.controller.failsafeAction : "")
        }
        Text {
            objectName: "gcsSlowNote"
            visible: root.slow
            Layout.alignment: Qt.AlignHCenter
            font.pixelSize: Config.fontSizeSmall
            font.bold: true
            color: Colors.warning
            text: qsTr("Slow or lossy link: presses reach the drone late. Use short presses and let go early.")
        }

        Text {
            objectName: "gcsHelpText"
            Layout.alignment: Qt.AlignHCenter
            text: root.controller && root.controller.limited
                  ? qsTr("LIMITED (AltHold): click = a short lean, it drifts on · let go = level, holds height")
                  : qsTr("Click = one step (1 m · up/down 1 m · turn 15°) · hold = keep moving · let go = stop and hold")
            font.pixelSize: Config.fontSizeSmall
            font.bold: true
            color: root.controller && root.controller.limited ? Colors.warning : Colors.textPrimary
        }

        RowLayout {
            id: row
            spacing: Config.spacingLarge

            // Left pad: throttle and yaw
            ColumnLayout {
                spacing: 4
                Text { Layout.alignment: Qt.AlignHCenter; text: qsTr("Height · turn"); font.pixelSize: Config.fontSizeSmall; color: Colors.textSecondary }
                GridLayout {
                    columns: 3; rowSpacing: 4; columnSpacing: 4
                    Item { implicitWidth: 56; implicitHeight: 48 }
                    HoldButton { id: bUp; objectName: "gcsUp"; label: "▲"; lit: root.kUp }
                    Item { implicitWidth: 56; implicitHeight: 48 }
                    HoldButton { id: bYawL; objectName: "gcsYawLeft"; label: "⟲"; lit: root.kYawL }
                    Item { implicitWidth: 56; implicitHeight: 48 }
                    HoldButton { id: bYawR; objectName: "gcsYawRight"; label: "⟳"; lit: root.kYawR }
                    Item { implicitWidth: 56; implicitHeight: 48 }
                    HoldButton { id: bDown; objectName: "gcsDown"; label: "▼"; lit: root.kDown }
                    Item { implicitWidth: 56; implicitHeight: 48 }
                }
                Text { Layout.alignment: Qt.AlignHCenter; text: qsTr("R/F up/down · Q/E turn"); font.pixelSize: Config.fontSizeSmall; color: Colors.textMuted }
            }

            // Middle: strength and status
            ColumnLayout {
                spacing: 4
                Layout.preferredWidth: 170
                // How hard a button pushes the stick: 50 % = half the drone's top speed and climb rate
                Text { text: qsTr("Speed %1 %").arg(Math.round((root.controller ? root.controller.strength : 0.5) * 100)); font.pixelSize: Config.fontSizeSmall; color: Colors.textPrimary }
                Slider {
                    objectName: "gcsStrength"
                    Layout.fillWidth: true
                    from: 0.25; to: 1.0; stepSize: 0.25
                    value: root.controller ? root.controller.strength : 0.5
                    onMoved: { if (root.controller) root.controller.strength = value; keyCatcher.forceActiveFocus() }
                }
                Text {
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    font.pixelSize: Config.fontSizeSmall
                    color: Colors.textSecondary
                    text: qsTr("Now: %1").arg(root.controller && root.controller.mode ? root.controller.mode : "—")
                }
                Text {
                    objectName: "gcsReversedNote"
                    visible: !!root.controller && root.controller.reversed.length > 0
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    font.pixelSize: Config.fontSizeSmall
                    color: Colors.textMuted
                    text: qsTr("Reversed on this aircraft (handled): %1").arg(root.controller ? root.controller.reversed.join(", ") : "")
                }
            }

            // Right pad: pitch and roll
            ColumnLayout {
                spacing: 4
                Text { Layout.alignment: Qt.AlignHCenter; text: qsTr("Move"); font.pixelSize: Config.fontSizeSmall; color: Colors.textSecondary }
                GridLayout {
                    columns: 3; rowSpacing: 4; columnSpacing: 4
                    Item { implicitWidth: 56; implicitHeight: 48 }
                    HoldButton { id: bFwd; objectName: "gcsForward"; label: "▲"; lit: root.kFwd }
                    Item { implicitWidth: 56; implicitHeight: 48 }
                    HoldButton { id: bLeft; objectName: "gcsLeft"; label: "◀"; lit: root.kLeft }
                    Item { implicitWidth: 56; implicitHeight: 48 }
                    HoldButton { id: bRight; objectName: "gcsRight"; label: "▶"; lit: root.kRight }
                    Item { implicitWidth: 56; implicitHeight: 48 }
                    HoldButton { id: bBack; objectName: "gcsBack"; label: "▼"; lit: root.kBack }
                    Item { implicitWidth: 56; implicitHeight: 48 }
                }
                Text { Layout.alignment: Qt.AlignHCenter; text: qsTr("W/S or ↑/↓ · A/D or ←/→"); font.pixelSize: Config.fontSizeSmall; color: Colors.textMuted }
            }
        }
    }
}
