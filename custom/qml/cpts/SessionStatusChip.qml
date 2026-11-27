// Component: SessionStatusChip
// Purpose: Fly-view toolbar chip showing the connected UAV's name and the
//          current session mode. With no mode selected it reads "Select mode"
//          and opens the session-mode dialog on click.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import QtCore

import QGroundControl
import QGroundControl.Controls
import QGroundControl.ScreenTools

import com.uav.preflight 1.0

Item {
    id: root

    // Read by the toolbar's indicator Loader (corePlugin.toolBarIndicators).
    property bool showIndicator: true

    property var  _activeVehicle: QGroundControl.multiVehicleManager.activeVehicle
    property bool _armed:         _activeVehicle ? _activeVehicle.armed : false
    property bool _noMode:        FlightSession.mode === FlightSession.None

    readonly property string vehicleLabel: {
        if (!_activeVehicle) return qsTr("No vehicle")
        var n = (typeof VehicleRegistry !== 'undefined' && VehicleRegistry)
                ? (VehicleRegistry.currentVehicleName || VehicleRegistry.vehicleName) : ""
        return n && n.length > 0 ? n : qsTr("Vehicle %1").arg(_activeVehicle.id)
    }

    readonly property string modeLabel: {
        switch (FlightSession.mode) {
        case FlightSession.Flight:   return qsTr("FLIGHT")
        case FlightSession.Testing:  return qsTr("TESTING")
        case FlightSession.Training: return qsTr("TRAINING")
        default:                     return qsTr("Select mode")
        }
    }

    readonly property color modeColor: {
        switch (FlightSession.mode) {
        case FlightSession.Flight:   return Colors.statusPass
        case FlightSession.Testing:  return Colors.statusInfo
        case FlightSession.Training: return Colors.statusWarn
        default:                     return Colors.statusFail
        }
    }

    implicitWidth:  outer.implicitWidth + ScreenTools.defaultFontPixelWidth * 2
    implicitHeight: ScreenTools.toolbarHeight

    // ── Connect / disconnect (as in Mission Planner) ─────────────────
    // A link list, a baud list and one CONNECT / DISCONNECT button, at the
    // right end of the toolbar (moveConnectBarRight). The list
    // holds the links saved in Application Settings > Comm Links, then each
    // serial port found on this computer. A serial port is opened at the
    // chosen baud through a link that is not saved (QGC drops it when the
    // app closes); a saved link opens with its own settings. DISCONNECT
    // closes the vehicle's links, and asks first while the vehicle is armed.
    readonly property var _linkManager: QGroundControl.linkManager
    property var linkOptions: []

    Settings {
        id: connectSettings
        category: "FlyViewConnect"
        property string lastLink: ""
        property string baud: "57600"
    }

    // Builds the link list. configs: [{name, dynamic, type, portName, config}],
    // ports / portStrings: the serial ports (device paths and display names).
    // Saved links come first; a serial port is listed once.
    function buildLinkOptions(configs, ports, portStrings) {
        var out = []
        for (var i = 0; i < configs.length; ++i) {
            var c = configs[i]
            if (c.dynamic) continue
            out.push({ label: c.name, kind: "config", config: c.config, port: "" })
        }
        for (var j = 0; j < ports.length; ++j)
            out.push({ label: portStrings[j] || ports[j], kind: "serial", config: null, port: ports[j] })
        return out
    }

    function refreshLinkOptions() {
        var configs = []
        var model = _linkManager ? _linkManager.linkConfigurations : null
        for (var i = 0; model && i < model.count; ++i) {
            var c = model.get(i)
            if (c) configs.push({ name: c.name, dynamic: c.dynamic, config: c })
        }
        var ports = _linkManager && _linkManager.serialPorts ? _linkManager.serialPorts : []
        var strings = _linkManager && _linkManager.serialPortStrings ? _linkManager.serialPortStrings : []
        linkOptions = buildLinkOptions(configs, ports, strings)
        var idx = 0
        for (var k = 0; k < linkOptions.length; ++k)
            if (linkOptions[k].label === connectSettings.lastLink) idx = k
        linkCombo.currentIndex = linkOptions.length > 0 ? idx : -1
    }

    readonly property var _selectedLink: linkCombo.currentIndex >= 0 && linkCombo.currentIndex < linkOptions.length
                                         ? linkOptions[linkCombo.currentIndex] : null

    function connectSelected() {
        var opt = _selectedLink
        if (!opt || !_linkManager) return
        connectSettings.lastLink = opt.label
        if (opt.kind === "config") {
            if (!opt.config.link) _linkManager.createConnectedLink(opt.config)
            return
        }
        // Serial port: reuse this port's unsaved link, else make one.
        var cfg = null
        var model = _linkManager.linkConfigurations
        for (var i = 0; i < model.count; ++i) {
            var c = model.get(i)
            if (c && c.dynamic && c.linkType === LinkConfiguration.TypeSerial && c.portName === opt.port) cfg = c
        }
        if (cfg && cfg.link) return
        if (!cfg) {
            cfg = _linkManager.createConfiguration(LinkConfiguration.TypeSerial, "Skywin " + opt.label)
            cfg.portName = opt.port
            cfg.dynamic = true
            cfg.baud = parseInt(connectSettings.baud)
            _linkManager.endCreateConfiguration(cfg)
        } else {
            cfg.baud = parseInt(connectSettings.baud)
        }
        _linkManager.createConnectedLink(cfg)
    }

    function disconnectAll() {
        if (_activeVehicle) {
            _activeVehicle.closeVehicle()
            return
        }
        var model = _linkManager ? _linkManager.linkConfigurations : null
        for (var i = 0; model && i < model.count; ++i) {
            var c = model.get(i)
            if (c && c.link) c.link.disconnect()
        }
    }

    Connections {
        target: root._linkManager
        function onCommPortsChanged() { root.refreshLinkOptions() }
    }
    Connections {
        target: root._linkManager ? root._linkManager.linkConfigurations : null
        function onCountChanged() { root.refreshLinkOptions() }
    }

    RowLayout {
        id: outer
        anchors.centerIn: parent
        spacing: ScreenTools.defaultFontPixelWidth * 1.2

        RowLayout {
            id: connectBar
            objectName: "connectBar"
            Layout.alignment: Qt.AlignVCenter
            spacing: ScreenTools.defaultFontPixelWidth * 0.5

            QGCComboBox {
                id: linkCombo
                objectName: "linkCombo"
                Layout.preferredWidth: ScreenTools.defaultFontPixelWidth * 20
                enabled: !root._activeVehicle
                model: root.linkOptions.map(function (o) { return o.label })
                displayText: root.linkOptions.length > 0 ? currentText : qsTr("No links")
                onPressedChanged: if (pressed) root.refreshLinkOptions()
            }
            QGCComboBox {
                id: baudCombo
                objectName: "baudCombo"
                Layout.preferredWidth: ScreenTools.defaultFontPixelWidth * 11
                visible: !!root._selectedLink && root._selectedLink.kind === "serial"
                enabled: !root._activeVehicle
                model: root._linkManager && root._linkManager.serialBaudRates ? root._linkManager.serialBaudRates : []
                onActivated: (index) => connectSettings.baud = textAt(index)
                Component.onCompleted: {
                    var i = find(connectSettings.baud)
                    if (i >= 0) currentIndex = i
                }
            }
            QGCButton {
                id: connectButton
                objectName: "connectButton"
                text: root._activeVehicle ? qsTr("DISCONNECT") : qsTr("CONNECT")
                enabled: root._activeVehicle || !!root._selectedLink
                onClicked: {
                    if (!root._activeVehicle) root.connectSelected()
                    else if (root._armed) disconnectConfirm.open()
                    else root.disconnectAll()
                }
            }
        }

        Item {
            Layout.alignment: Qt.AlignVCenter
            implicitWidth: row.implicitWidth
            implicitHeight: row.implicitHeight

            RowLayout {
                id: row
                anchors.centerIn: parent
                spacing: ScreenTools.defaultFontPixelWidth * 0.8

                // Link dot + UAV name
                Rectangle {
                    Layout.alignment: Qt.AlignVCenter
                    width: ScreenTools.defaultFontPixelHeight * 0.5
                    height: width
                    radius: width / 2
                    color: root._activeVehicle ? Colors.statusPass : Colors.statusPending
                }
                Text {
                    Layout.alignment: Qt.AlignVCenter
                    Layout.maximumWidth: ScreenTools.defaultFontPixelWidth * 22
                    text: root.vehicleLabel
                    elide: Text.ElideRight
                    font.pointSize: ScreenTools.defaultFontPointSize
                    font.bold: true
                    color: root._activeVehicle ? Colors.textPrimary : Colors.textSecondary
                }

                // Session mode badge
                Rectangle {
                    Layout.alignment: Qt.AlignVCenter
                    Layout.preferredHeight: ScreenTools.defaultFontPixelHeight * 1.4
                    Layout.preferredWidth: modeText.implicitWidth + ScreenTools.defaultFontPixelWidth * 1.6
                    radius: height / 2
                    color: Qt.rgba(root.modeColor.r, root.modeColor.g, root.modeColor.b, 0.18)
                    border.color: root.modeColor
                    border.width: 1

                    Text {
                        id: modeText
                        anchors.centerIn: parent
                        text: root.modeLabel
                        font.pointSize: ScreenTools.smallFontPointSize
                        font.bold: true
                        color: root.modeColor
                    }
                }
            }

            // Mode can be chosen (or changed) only while disarmed.
            MouseArea {
                anchors.fill: parent
                enabled: !root._armed
                cursorShape: Qt.PointingHandCursor
                hoverEnabled: true
                ToolTip.visible: containsMouse
                ToolTip.delay: 400
                ToolTip.text: root._noMode ? qsTr("Select a session mode before preflight")
                                           : qsTr("Change session mode")
                onClicked: sessionStartDialog.open()
            }
        }
    }

    // ── Stock QGC battery indicator ─────────────────────────────────
    // The stock indicator is loaded by the same toolbar row as this chip
    // (one Loader per indicator URL), from QGC's own code. It is shown by
    // default. When the operator hides it (telemetry box menu) its Loader's
    // visible is set to false; when shown again, visible is handed back to the
    // indicator's own showIndicator.
    // The row recreates the vehicle's Loaders when the vehicle changes, so the
    // rule is applied again whenever the row's children change.
    property bool showStockBattery: typeof PreflightSettingsManager !== "undefined" && PreflightSettingsManager
                                    ? PreflightSettingsManager.showStockBatteryIndicator : true
    readonly property Item _indicatorRow: parent ? parent.parent : null

    function isStockBatteryUrl(url) {
        return /\/(APM)?BatteryIndicator\.qml$/.test(String(url))
    }

    // Returns how many stock battery Loaders were found in the row.
    function applyStockBattery(row, show) {
        if (!row) return 0
        var n = 0
        for (var i = 0; i < row.children.length; ++i) {
            var c = row.children[i]
            if (c === undefined || c.source === undefined || !isStockBatteryUrl(c.source)) continue
            c.visible = show ? (c.item ? c.item.showIndicator !== false : true) : false
            ++n
        }
        return n
    }

    onShowStockBatteryChanged: applyStockBattery(_indicatorRow, showStockBattery)
    on_IndicatorRowChanged:    applyStockBattery(_indicatorRow, showStockBattery)
    Component.onCompleted: {
        applyStockBattery(_indicatorRow, showStockBattery)
        refreshLinkOptions()
        Qt.callLater(moveConnectBarRight)
    }

    // The connect bar sits at the right end of the toolbar (as in Mission
    // Planner), so the toolbar's indicators keep their places. The chip is
    // loaded inside the toolbar's scrolling indicator row: the bar is moved
    // up to the toolbar itself, anchored right, and the indicator area is
    // made to end at the bar. Outside a toolbar (no scrolling area above the
    // row) the bar stays beside the chip.
    property Item _toolbarFlick: null
    property Item _toolbarRoot: null
    function findToolbarFlick(item) {
        for (var p = item; p; p = p.parent)
            if (p.contentWidth !== undefined && p.flickableDirection !== undefined) return p
        return null
    }
    function moveConnectBarRight() {
        var flick = findToolbarFlick(_indicatorRow)
        if (!flick || !flick.parent) return false
        _toolbarFlick = flick
        _toolbarRoot = flick.parent
        connectBar.parent = _toolbarRoot
        connectBar.anchors.right = _toolbarRoot.right
        connectBar.anchors.rightMargin = ScreenTools.defaultFontPixelWidth
        connectBar.anchors.verticalCenter = _toolbarRoot.verticalCenter
        flick.anchors.right = connectBar.left
        flick.anchors.rightMargin = ScreenTools.defaultFontPixelWidth
        return true
    }
    Component.onDestruction: {
        if (_toolbarFlick && _toolbarRoot) {
            _toolbarFlick.anchors.right = _toolbarRoot.right
            _toolbarFlick.anchors.rightMargin = ScreenTools.defaultFontPixelWidth / 2
        }
    }
    Connections {
        target: root._indicatorRow
        function onChildrenChanged() { Qt.callLater(root.applyStockBattery, root._indicatorRow, root.showStockBattery) }
    }

    Dialog {
        id: disconnectConfirm
        parent: Overlay.overlay
        anchors.centerIn: parent
        modal: true
        title: qsTr("Disconnect while armed?")
        standardButtons: Dialog.Yes | Dialog.No
        Label { text: qsTr("The vehicle is armed. Disconnecting stops telemetry and the flight record\nfrom this station; the GCS failsafe may act if it is set.") }
        onAccepted: root.disconnectAll()
    }

    SessionStartDialog {
        id: sessionStartDialog
        parent: Overlay.overlay
    }
}
