// The on-screen controls while flying from the GCS. A click is one step
// (about 1 m sideways or forward, 1 m up or down, a 1-2 degree nudge of turn); hold
// to keep moving; let go and the drone stops. In Loiter it then holds its
// position; in limited mode it drifts, and in Stabilize it does not hold its
// height either.
//
// Laid out like a Mode 2 remote: throttle and yaw on the left, pitch and roll
// on the right. Keys follow the same split: W/S up and down, A/D turn (the
// left stick); the arrow keys forward, back and sideways (the right). Held input is re-sent every 200 ms and the
// controller drops anything older than 600 ms, so a lost key-release cannot
// keep the drone moving.
//
// The top line shows the link. Slow or lossy turns it amber; nothing for 1 s
// greys the controls out while neutral is sent. If our controls stop
// reaching the drone for RC_FS_TIMEOUT it flies its own failsafe again and
// the RC-lost question comes back.

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import com.uav.preflight 1.0

Rectangle {
    id: root
    objectName: "gcsFlightControls"

    property var controller: (typeof RcFailsafe !== "undefined") ? RcFailsafe : null
    readonly property bool active: !!controller && controller.state === "gcsFlying"
    /// Every text on the pad is this much larger than the app's standard sizes.
    readonly property real fontScale: 1.05
    readonly property bool stale: !!controller && controller.linkQuality === "stale"
    readonly property bool slow: !!controller && controller.linkQuality === "bad"
    readonly property var telemetry: (typeof TelemetryProvider !== "undefined") ? TelemetryProvider : null
    readonly property var profile: (typeof VehicleProfileManager !== "undefined") ? VehicleProfileManager : null

    visible: active
    enabled: !(controller && controller.onPad)
    opacity: enabled ? 1 : 0.5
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
                return key === Qt.Key_W || key === Qt.Key_S || key === Qt.Key_A || key === Qt.Key_D
                    || key === Qt.Key_Up || key === Qt.Key_Down || key === Qt.Key_Left || key === Qt.Key_Right
            switch (key) {
            case Qt.Key_W:     root.kUp = down; return true
            case Qt.Key_S:     root.kDown = down; return true
            case Qt.Key_A:     root.kYawL = down; return true
            case Qt.Key_D:     root.kYawR = down; return true
            case Qt.Key_Up:    root.kFwd = down; return true
            case Qt.Key_Down:  root.kBack = down; return true
            case Qt.Key_Left:  root.kLeft = down; return true
            case Qt.Key_Right: root.kRight = down; return true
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
            font.pixelSize: Math.round(Config.fontSizeH3 * root.fontScale)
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
            font.pixelSize: Math.round(Config.fontSizeSmall * root.fontScale)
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
            objectName: "gcsStaleNote"
            visible: root.stale
            Layout.alignment: Qt.AlignHCenter
            font.pixelSize: Math.round(Config.fontSizeBody * root.fontScale)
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
            font.pixelSize: Math.round(Config.fontSizeSmall * root.fontScale)
            color: Colors.error
            text: qsTr("If the GCS controls stop reaching the drone for %1 s it flies its own failsafe (%2). When the link is back, the GCS offers Loiter again.")
                  .arg(root.controller ? root.controller.rcFsTimeoutS.toFixed(1) : "1")
                  .arg(root.controller ? root.controller.failsafeAction : "")
        }
        Text {
            objectName: "gcsSlowNote"
            visible: root.slow
            Layout.alignment: Qt.AlignHCenter
            font.pixelSize: Math.round(Config.fontSizeSmall * root.fontScale)
            font.bold: true
            color: Colors.warning
            text: qsTr("Slow or lossy link: presses reach the drone late. Use short presses and let go early.")
        }

        // What a click does, as two short lists side by side.
        Text {
            objectName: "gcsHelpText"
            visible: root.controller && root.controller.limited
            Layout.alignment: Qt.AlignHCenter
            text: helpLegend._stabilize ? qsTr("LIMITED (Stabilize): no GPS or height hold, the drone drifts")
                                        : qsTr("LIMITED (AltHold): holds its height, no GPS hold, the drone drifts")
            font.pixelSize: Math.round(Config.fontSizeSmall * root.fontScale)
            font.bold: true
            color: Colors.warning
        }
        RowLayout {
            id: helpLegend
            objectName: "gcsHelpLegend"
            Layout.alignment: Qt.AlignHCenter
            spacing: Config.spacingLarge * 2
            readonly property bool _limited: !!root.controller && root.controller.limited
            readonly property bool _stabilize: _limited && root.controller.limitedStabilize
            Repeater {
                model: [
                    { title: qsTr("One click"),
                      lines: helpLegend._stabilize ? [qsTr("A short lean, then it drifts on"), qsTr("Up or down: a small nudge")]
                                             : helpLegend._limited ? [qsTr("A short lean, then it drifts on"), qsTr("Up or down: 1 m")]
                                             : [qsTr("Forward, back, sideways: 1 m"), qsTr("Up or down: 1 m"), qsTr("Turn: 1–2°")] },
                    { title: qsTr("Hold the button"),
                      lines: helpLegend._stabilize ? [qsTr("Keeps leaning"), qsTr("Let go: levels, height NOT held")]
                                             : helpLegend._limited ? [qsTr("Keeps leaning"), qsTr("Let go: levels, holds height")]
                                             : [qsTr("Keeps moving"), qsTr("Let go: stops and holds")] }
                ]
                delegate: ColumnLayout {
                    required property var modelData
                    Layout.alignment: Qt.AlignTop
                    spacing: 2
                    Text {
                        text: modelData.title
                        font.pixelSize: Math.round(Config.fontSizeSmall * root.fontScale)
                        font.bold: true
                        color: Colors.textPrimary
                    }
                    Repeater {
                        model: modelData.lines
                        delegate: Text {
                            required property string modelData
                            text: "\u2022 " + modelData
                            font.pixelSize: Math.round(Config.fontSizeSmall * root.fontScale)
                            color: Colors.textSecondary
                        }
                    }
                }
            }
        }

        RowLayout {
            id: row
            spacing: Config.spacingLarge

            // Left pad: throttle and yaw
            ColumnLayout {
                spacing: 4
                Text { Layout.alignment: Qt.AlignHCenter; text: qsTr("Height · turn"); font.pixelSize: Math.round(Config.fontSizeSmall * root.fontScale); color: Colors.textSecondary }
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
                Text { Layout.alignment: Qt.AlignHCenter; text: qsTr("W/S up/down · A/D turn"); font.pixelSize: Math.round(Config.fontSizeSmall * root.fontScale); color: Colors.textMuted }
            }

            // Middle: strength and status
            ColumnLayout {
                spacing: 4
                Layout.preferredWidth: 170
                // How hard a button pushes the stick: 50 % = half the drone's top speed and climb rate
                Text { text: qsTr("Speed %1 %").arg(Math.round((root.controller ? root.controller.strength : 0.5) * 100)); font.pixelSize: Math.round(Config.fontSizeSmall * root.fontScale); color: Colors.textPrimary }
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
                    font.pixelSize: Math.round(Config.fontSizeSmall * root.fontScale)
                    color: Colors.textSecondary
                    text: qsTr("Now: %1").arg(root.controller && root.controller.mode ? root.controller.mode : "—")
                }
                Text {
                    objectName: "gcsReversedNote"
                    visible: !!root.controller && root.controller.reversed.length > 0
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    font.pixelSize: Math.round(Config.fontSizeSmall * root.fontScale)
                    color: Colors.textMuted
                    text: qsTr("Reversed on this aircraft (handled): %1").arg(root.controller ? root.controller.reversed.join(", ") : "")
                }
            }

            // Right pad: pitch and roll
            ColumnLayout {
                spacing: 4
                Text { Layout.alignment: Qt.AlignHCenter; text: qsTr("Move"); font.pixelSize: Math.round(Config.fontSizeSmall * root.fontScale); color: Colors.textSecondary }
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
                Text { Layout.alignment: Qt.AlignHCenter; text: qsTr("↑/↓ forward/back · ←/→ sideways"); font.pixelSize: Math.round(Config.fontSizeSmall * root.fontScale); color: Colors.textMuted }
            }
        }

        // Landing: here (a second click within 4 s confirms), or at a point
        // picked on the map (good GPS). The controls keep being sent: in Land
        // the pad nudges the position; stopping them would bring the RC
        // failsafe back.
        RowLayout {
            objectName: "gcsLandRow"
            Layout.alignment: Qt.AlignHCenter
            spacing: Config.spacingMedium
            readonly property string _landing: root.controller ? root.controller.landing : ""
            property bool _confirmHere: false
            Timer { id: confirmHereTimer; interval: 4000; onTriggered: parent._confirmHere = false }
            CustomButton {
                objectName: "gcsLandHere"
                visible: parent._landing === ""
                variant: parent._confirmHere ? "primary" : "normal"
                text: parent._confirmHere ? qsTr("Confirm: land here") : qsTr("Land here")
                font.pixelSize: Math.round(Config.fontSizeSmall * root.fontScale)
                onClicked: {
                    if (parent._confirmHere) {
                        parent._confirmHere = false
                        if (root.controller) root.controller.landHere()
                    } else {
                        parent._confirmHere = true
                        confirmHereTimer.restart()
                    }
                    keyCatcher.forceActiveFocus()
                }
            }
            CustomButton {
                objectName: "gcsLandAt"
                visible: parent._landing === ""
                enabled: !!root.controller && root.controller.canLandAt
                text: qsTr("Land at a point on the map…")
                font.pixelSize: Math.round(Config.fontSizeSmall * root.fontScale)
                onClicked: { if (root.controller) root.controller.landPicking = true; keyCatcher.forceActiveFocus() }
            }
            Text {
                objectName: "gcsLandStatus"
                visible: parent._landing !== ""
                font.pixelSize: Math.round(Config.fontSizeSmall * root.fontScale)
                font.bold: true
                color: Colors.warning
                text: parent._landing === "goingTo"
                      ? qsTr("Flying to the landing point (%1 m)").arg(root.controller ? Math.round(root.controller.landDistanceM) : 0)
                      : qsTr("Landing: the pad nudges it sideways")
            }
            CustomButton {
                objectName: "gcsLandStop"
                visible: parent._landing !== ""
                text: qsTr("Stop landing")
                font.pixelSize: Math.round(Config.fontSizeSmall * root.fontScale)
                onClicked: { if (root.controller) root.controller.cancelLanding(); keyCatcher.forceActiveFocus() }
            }
        }
    }
}
