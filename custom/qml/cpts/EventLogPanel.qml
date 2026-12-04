// Component: EventLogPanel
// Purpose: Scrollable vehicle STATUSTEXT / status-message log for the Fly view.
//   Hidden until the Events quick action toggles it.  Messages are appended on
//   Vehicle::textMessageReceived, newest first, with timestamps and an
//   All / Warning / Error severity filter.  The GCS's own alerts are logged
//   here too, as errors starting "GCS:": the terrain along the mission
//   (VehicleProfileManager.terrainWarning) and what went wrong in flight
//   (VehicleProfileManager.flightAlert), each when it comes on and when it
//   clears, so they stay on record after their banner is gone. History is kept
//   for the whole session: a vehicle change (or a lost link) adds a line
//   instead of clearing it.
// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 UAV Preflight Contributors

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import com.uav.preflight 1.0

import QGroundControl.ScreenTools
import QGroundControl.Controls

Rectangle {
    id: root

    /// Active Vehicle object (bind from the parent; may be null when disconnected).
    property var vehicle: null

    signal closeRequested()
    /// Pinned: a click elsewhere does not close the panel (only its ✕).
    property bool pinned: false
    onVisibleChanged: if (visible) pinned = false

    readonly property int kMaxEvents: 200
    // The panel's text: the app's small size, 10 % larger for reading at a glance.
    readonly property real textScale: 1.1
    readonly property int _textSize: Math.round(Config.fontSizeSmall * textScale)

    // ── Filters ──
    property string activeFilter: "all"     // "all" | "warning" | "error"

    readonly property string _filterLabel: activeFilter === "error" ? qsTr("Errors")
                                          : activeFilter === "warning" ? qsTr("Warnings") : qsTr("All events")

    // ── Models ──
    ListModel { id: allEvents }
    // For tests and the panel's header: how many are kept, and the text of
    // one (0 = newest).
    readonly property int eventCount: allEvents.count
    function eventText(i) { return i >= 0 && i < allEvents.count ? allEvents.get(i).text : "" }
    ListModel { id: viewEvents }
    property int _lastCount: 0

    function _severityCat(sev) {
        if (sev <= 3) return "error"       // EMERGENCY..ERROR
        if (sev === 4) return "warning"    // WARNING
        return "info"                       // NOTICE..DEBUG
    }

    function _passes(sev) {
        if (activeFilter === "all") return true
        if (activeFilter === "warning") return sev <= 4
        if (activeFilter === "error") return sev <= 3
        return true
    }

    function _appendEvent(sev, text) {
        allEvents.insert(0, {
            "cat": _severityCat(sev),
            "sev": sev,
            "text": text,
            "ts": Qt.formatDateTime(new Date(), "hh:mm:ss.zzz")
        })
        while (allEvents.count > kMaxEvents) allEvents.remove(allEvents.count - 1)
        _rebuildView()
    }

    function _rebuildView() {
        viewEvents.clear()
        for (var i = 0; i < allEvents.count; i++) {
            var m = allEvents.get(i)
            if (_passes(m.sev)) {
                viewEvents.append({ "cat": m.cat, "text": m.text, "ts": m.ts, "sev": m.sev })
            }
        }
        _lastCount = viewEvents.count
        emptyLabel.visible = viewEvents.count === 0
    }

    // Vehicle message feed
    Connections {
        target: vehicle
        function onTextMessageReceived(sysid, componentid, severity, text, description) {
            root._appendEvent(severity, text)
        }
    }

    // The GCS's own alerts (see the header).
    readonly property var _vpm: typeof VehicleProfileManager !== "undefined" ? VehicleProfileManager : null
    property string _lastTerrain: ""
    property string _lastAlert: ""
    function noteGcsAlert(kind, text, last) {
        if (text === last) return text
        if (text.length > 0) _appendEvent(2, "GCS: " + text)
        else if (last.length > 0) _appendEvent(5, "GCS: " + kind + " cleared")
        return text
    }
    Connections {
        target: root._vpm
        function onTerrainWarningChanged() {
            root._lastTerrain = root.noteGcsAlert(qsTr("terrain warning"), root._vpm.terrainWarning, root._lastTerrain)
        }
        function onFlightAlertChanged() {
            root._lastAlert = root.noteGcsAlert(qsTr("flight alert"), root._vpm.flightAlert, root._lastAlert)
        }
    }
    Component.onCompleted: {
        if (_vpm) {
            _lastTerrain = noteGcsAlert("", _vpm.terrainWarning, "")
            _lastAlert = noteGcsAlert("", _vpm.flightAlert, "")
        }
    }

    onVehicleChanged: {
        // Kept for the session: a line marks the change instead of a clear.
        if (allEvents.count > 0)
            _appendEvent(5, vehicle ? qsTr("— vehicle connected —") : qsTr("— vehicle disconnected —"))
    }

    function _setFilter(f) {
        activeFilter = f
        _rebuildView()
    }

    // ── Visual ──
    width: 340
    height: 340
    radius: Config.radiusLarge
    color: Qt.rgba(Colors.surface.r, Colors.surface.g, Colors.surface.b, 0.96)
    border.color: Colors.border
    border.width: 1

    // Fills the panel, top to bottom: the message list takes the height left
    // under the header and the filters (without a bottom it would get none).
    ColumnLayout {
        anchors.fill: parent
        anchors.leftMargin: Config.spacingMedium
        anchors.rightMargin: Config.spacingMedium
        anchors.topMargin: Config.spacingSmall
        anchors.bottomMargin: Config.spacingMedium
        spacing: Config.spacingSmall

        // Header + close
        RowLayout {
            Layout.fillWidth: true
            spacing: Config.spacingSmall

            Text {
                text: qsTr("EVENT LOG")
                font.pixelSize: root._textSize
                font.weight: Font.DemiBold
                color: Colors.textSecondary
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignVCenter
            }
            Text {
                text: root._filterLabel
                font.pixelSize: root._textSize
                color: Colors.textSecondary
                Layout.alignment: Qt.AlignVCenter
            }
                Item {
                objectName: "eventsPin"
                implicitWidth: root._textSize
                implicitHeight: root._textSize
                Layout.alignment: Qt.AlignVCenter
                // Pinned: only the ✕ closes the panel; unpinned: a click elsewhere does too.
                QGCColoredImage {
                    anchors.fill: parent
                    source: "/InstrumentValueIcons/pin.svg"
                    sourceSize.height: height
                    fillMode: Image.PreserveAspectFit
                    color: root.pinned ? Colors.accentCyan : Colors.textSecondary
                    rotation: root.pinned ? 0 : 45
                }
                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.pinned = !root.pinned
                }
            }
            Text {
                text: qsTr("\u2715")
                font.pixelSize: root._textSize
                color: Colors.textSecondary
                Layout.alignment: Qt.AlignVCenter
                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.closeRequested()
                }
            }
        }

        // Filter segmented control
        RowLayout {
            Layout.fillWidth: true
            spacing: Config.spacingSmall

            Repeater {
                model: [ { key: "all", label: qsTr("All") },
                         { key: "warning", label: qsTr("Warning") },
                         { key: "error", label: qsTr("Error") } ]

                delegate: Rectangle {
                    property bool isActive: root.activeFilter === modelData.key
                    width: flLabel.implicitWidth + ScreenTools.defaultFontPixelWidth * 1.6
                    height: ScreenTools.defaultFontPixelHeight * 1.7
                    radius: height / 2
                    color: isActive ? Colors.teal
                                    : (_ma.containsMouse ? Colors.surfaceLight : Colors.surface)
                    border.color: isActive ? Colors.accentCyan
                                    : (root.activeFilter === modelData.key ? Colors.accentCyan
                                    : Qt.rgba(Colors.accentCyan.r, Colors.accentCyan.g, Colors.accentCyan.b, 0.4))
                    border.width: 1
                    Layout.alignment: Qt.AlignVCenter

                    Behavior on color { ColorAnimation { duration: 120 } }

                    Text {
                        id: flLabel
                        anchors.centerIn: parent
                        text: modelData.label
                        font.pixelSize: root._textSize
                        font.weight: Font.DemiBold
                        color: isActive ? Colors.dialogText : Colors.textPrimary
                    }

                    MouseArea {
                        id: _ma
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root._setFilter(modelData.key)
                    }
                }
            }

            Item {
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignVCenter
                Text {
                    anchors.right: parent.right
                    text: viewEvents.count + (viewEvents.count === 1 ? qsTr(" message") : qsTr(" messages"))
                    font.pixelSize: root._textSize
                    color: Colors.textSecondary
                }
            }
        }

        // Message list
        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            radius: Config.radiusSmall
            color: Qt.rgba(Colors.surface2.r, Colors.surface2.g, Colors.surface2.b, 0.60)
            clip: true
            border.color: "transparent"
            border.width: 0

            Rectangle {
                anchors.fill: parent
                border.color: Qt.rgba(Colors.border.r, Colors.border.g, Colors.border.b, 0.5)
                border.width: 1
                radius: Config.radiusSmall
                color: "transparent"
            }

            Text {
                id: emptyLabel
                anchors.centerIn: parent
                visible: viewEvents.count === 0
                text: vehicle ? qsTr("No events yet") : qsTr("No vehicle connected")
                font.pixelSize: root._textSize
                color: Colors.textDisabled
            }

            ListView {
                id: msgList
                objectName: "eventList"
                anchors.fill: parent
                anchors.margins: Config.spacingSmall
                model: viewEvents
                clip: true
                spacing: 2
                ScrollBar.vertical: ScrollBar {
                    policy: msgList.contentHeight > msgList.height ? ScrollBar.AsNeeded : ScrollBar.AlwaysOff
                }

                delegate: Item {
                    width: msgList.width
                    // The time line and the message, one under the other.
                    height: rowCol.implicitHeight + 6

                    Column {
                        id: rowCol
                        width: parent.width
                        spacing: 1

                        Text {
                            text: model.ts + (model.cat === "error" ? "   [ERR]"
                                             : model.cat === "warning" ? "   [WRN]"
                                                                       : "   [INF]")
                            font.pixelSize: root._textSize
                            color: model.cat === "error" ? Colors.error
                                   : model.cat === "warning" ? Colors.warning
                                                             : Colors.textDisabled
                        }
                        Text {
                            id: msgText
                            width: parent.width
                            text: model.text
                            font.pixelSize: root._textSize
                            color: model.cat === "error" ? Colors.error
                                   : model.cat === "warning" ? Colors.warning
                                                             : Colors.textPrimary
                            wrapMode: Text.Wrap
                        }
                    }
                }
            }
        }
    }
}