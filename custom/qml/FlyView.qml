/****************************************************************************
 *
 * Custom FlyView override: half-video / half-map split layout.
 *
 * Layout:
 *   ┌───────────────────┬───────────────────┐
 *   │                   │         [Compass] │
 *   │                   │                   │
 *   │   VIDEO  (left)   │    MAP   (right)  │
 *   │                   │                   │
 *   │                   │                   │
 *   │  [Floating Telemetry Box]              │
 *   └───────────────────┴───────────────────┘
 *
 * Double-click either panel (or use divider button) to swap sides.
 * GStreamer is NOT touched: FlyViewVideo manages its own pipeline.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (c) 2026 UAV Preflight Contributors
 *
 ****************************************************************************/

import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts

import QtLocation
import QtPositioning
import QtQuick.Window
import QtQml.Models

import QGroundControl
import QGroundControl.Controllers
import QGroundControl.Controls
import QGroundControl.FactSystem
import QGroundControl.FlightDisplay
import QGroundControl.FlightMap
import QGroundControl.Palette
import QGroundControl.ScreenTools
import QGroundControl.Vehicle

import com.uav.preflight 1.0

// 3D Viewer modules
import Viewer3D

Item {
    id: _root

    // These should only be used by MainRootWindow
    property var planController: _planController
    property var guidedController: _guidedController

    // Properties of UTM adapter
    property bool utmspSendActTrigger: false

    PlanMasterController {
        id: _planController
        flyView: true
        Component.onCompleted: start()
    }

    // The floating telemetry box is draggable and does not block a fixed
    // bottom edge, so we no longer need a strip height constant.

    property bool _mainWindowIsMap: !_videoIsMain
    property bool _isFullWindowItemDark: _mainWindowIsMap ? mapControl.isSatelliteMap : true
    property var _activeVehicle: QGroundControl.multiVehicleManager.activeVehicle
    property var _missionController: _planController.missionController
    property var _geoFenceController: _planController.geoFenceController
    property var _rallyPointController: _planController.rallyPointController
    property real _margins: ScreenTools.defaultFontPixelWidth / 2
    property var _guidedController: guidedActionsController
    property var _guidedValueSlider: guidedValueSlider
    property var _widgetLayer: widgetLayer
    property real _toolsMargin: ScreenTools.defaultFontPixelWidth * 0.75
    property rect _centerViewport: Qt.rect(0, 0, width, height)
    property real _rightPanelWidth: ScreenTools.defaultFontPixelWidth * 30
    property var _mapControl: mapControl
    // Landing from the GCS (RcFailsafeController): the point tapped on the
    // map, waiting for its confirmation (null = none).
    readonly property var _rc: typeof RcFailsafe !== "undefined" ? RcFailsafe : null
    property var _landPending: null
    // How the last landing ended ("Landed.", "Landing stopped: ..."), shown for 8 s.
    property string _landEndMsg: ""
    readonly property string _landingNow: _rc ? _rc.landing : ""
    on_LandingNowChanged: if (_landingNow === "" && _rc && _rc.landMessage !== "") { _landEndMsg = _rc.landMessage; landEndTimer.restart() }
    Timer { id: landEndTimer; interval: 8000; onTriggered: _root._landEndMsg = "" }

    property real _fullItemZorder: 0
    property real _pipItemZorder: QGroundControl.zOrderWidgets

    // Split layout state
    // false = video on left (default), map on right
    property bool _videoIsMain: true    // true means video is on the "left" panel
    property real _splitRatio: 0.4     // 40/60

    function _swapPanels() {
        _videoIsMain = !_videoIsMain;
        QGroundControl.saveBoolGlobalSetting("CustomFlyViewVideoIsMain", _videoIsMain);
    }

    Component.onCompleted: {
        _videoIsMain = QGroundControl.loadBoolGlobalSetting("CustomFlyViewVideoIsMain", true);
    }

    // The floating telemetry box is draggable and not full-width, so the
    // center viewport is simply the area below the toolbar.
    function _calcCenterViewPort() {
        _centerViewport = Qt.rect(
            0,
            toolbar.height,
            width,
            height - toolbar.height
        );
    }

    // The floating telemetry box floats above the map and does not
    // permanently block the bottom edge, so no bottom inset is needed.
    QGCToolInsets {
        id: _toolInsets
        leftEdgeBottomInset:  0
        bottomEdgeLeftInset:  0
    }

    FlyViewToolBar {
        id: toolbar
        visible: !QGroundControl.videoManager.fullScreen
        onHeightChanged: _calcCenterViewPort()
    }

    //  MAIN CONTENT AREA: below toolbar
    Item {
        id: mainContent
        anchors.top: toolbar.bottom
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        anchors.right: parent.right

        // Left panel container
        Item {
            id: leftPanel
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.left: parent.left
            width: parent.width * _splitRatio
        }

        // Divider + swap button
        Rectangle {
            id: panelDivider
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.left: leftPanel.right
            width: 3
            color: Colors.background
            z: QGroundControl.zOrderWidgets + 2

            Rectangle {
                id: swapBtn
                anchors.centerIn: parent
                width: ScreenTools.defaultFontPixelHeight * 2.6
                height: width
                radius: width / 2
                color: _swapMA.containsMouse ? Qt.rgba(Colors.accentCyan.r, Colors.accentCyan.g, Colors.accentCyan.b, 0.30) : Colors.surface
                border.color: Qt.rgba(Colors.accentCyan.r, Colors.accentCyan.g, Colors.accentCyan.b, 0.55)
                border.width: 1.5
                z: QGroundControl.zOrderWidgets + 3

                Behavior on color {
                    ColorAnimation {
                        duration: 150
                    }
                }

                Text {
                    anchors.centerIn: parent
                    text: qsTr("⇄")
                    font.pixelSize: ScreenTools.defaultFontPixelHeight * 1.2
                    color: Colors.accentCyan
                }

                MouseArea {
                    id: _swapMA
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: _swapPanels()

                    ToolTip.visible: containsMouse
                    ToolTip.text: qsTr("Swap Map / Video")
                    ToolTip.delay: 300
                }
            }
        }

        // Right panel container
        Item {
            id: rightPanel
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.left: panelDivider.right
            anchors.right: parent.right
        }

        //  MAP: lives in the "map panel" (right by default)
        FlyViewMap {
            id: mapControl
            planMasterController: _planController

            // FIX 2: Was ScreenTools.defaultFontPixelHeight * 9.
            // That reserved space inside the map for a side instrument panel
            // that does not exist in our split layout, pushing map content
            // left inside its own panel. Zero = map fills its panel fully.
            rightPanelWidth: 0

            // FIX 1: Was pipMode: _videoIsMain.
            // When _videoIsMain was true (default), the map got pipMode:true,
            // causing it to render as a secondary/thumbnail view with reduced
            // controls. In a 50/50 split the map is always a full peer panel,
            // never a PIP thumbnail.
            pipMode: false

            toolInsets: customOverlay.totalToolInsets
            mapName: "FlightDisplayView"
            enabled: !viewer3DWindow.isOpen

            pipView: _dummyPipView

            parent: _videoIsMain ? rightPanel : leftPanel
            anchors.fill: parent

            // Mission estimate in flight: beside each waypoint ahead, the time
            // to it and the charge on arrival (pessimistic), updated every 2 s;
            // the last safe turn-back point marked. From
            // VehicleProfileManager.missionLive (empty on the ground).
            MapItemView {
                objectName: "missionEstimateLabels"
                readonly property var _live: typeof VehicleProfileManager !== "undefined" ? VehicleProfileManager.missionLive : ({})
                model: _live.ready === true ? (_live.waypoints || []) : []
                delegate: MapQuickItem {
                    readonly property bool _turnBack: modelData.seq === mapControl._missionTurnBackSeq
                    visible:        modelData.lat !== undefined && (modelData.lat !== 0 || modelData.lon !== 0)
                    coordinate:     QtPositioning.coordinate(modelData.lat || 0, modelData.lon || 0)
                    anchorPoint.x:  -ScreenTools.defaultFontPixelWidth
                    anchorPoint.y:  labelBox.height / 2
                    z:              QGroundControl.zOrderMapItems + 1
                    sourceItem: Rectangle {
                        id:         labelBox
                        width:      labelText.implicitWidth + ScreenTools.defaultFontPixelWidth
                        height:     labelText.implicitHeight + 2
                        radius:     3
                        color:      Qt.rgba(0, 0, 0, 0.65)
                        border.color: _turnBack ? Colors.warning : "transparent"
                        Text {
                            id:                 labelText
                            anchors.centerIn:   parent
                            text:               modelData.timeText + " · " + Math.round(modelData.socPessimisticPct) + " %"
                                                + (_turnBack ? qsTr(" · last turn-back") : "")
                            font.pixelSize:     ScreenTools.smallFontPointSize * 1.3
                            color:              modelData.state === 0 || modelData.state === 1 ? Colors.textPrimary : Colors.error
                        }
                    }
                }
            }
            // The landing point: the one tapped (waiting for its confirmation)
            // or the one the drone is flying to.
            MapQuickItem {
                objectName:     "landPointMarker"
                readonly property bool _going: !!_root._rc && _root._rc.landing === "goingTo"
                visible:        _going || !!_root._landPending
                coordinate:     _going ? QtPositioning.coordinate(_root._rc.landLat, _root._rc.landLon)
                                       : (_root._landPending ? _root._landPending : QtPositioning.coordinate())
                anchorPoint.x:  landMark.width / 2
                anchorPoint.y:  landMark.height / 2
                z:              QGroundControl.zOrderMapItems + 2
                sourceItem: Rectangle {
                    id:           landMark
                    width:        ScreenTools.defaultFontPixelHeight * 2
                    height:       width
                    radius:       width / 2
                    color:        Qt.rgba(Colors.warning.r, Colors.warning.g, Colors.warning.b, 0.35)
                    border.color: Colors.warning
                    border.width: 2
                    Text {
                        anchors.centerIn: parent
                        text:             "H"
                        font.bold:        true
                        font.pixelSize:   ScreenTools.defaultFontPixelHeight
                        color:            Colors.textPrimary
                    }
                }
            }
            readonly property int _missionTurnBackSeq: {
                var m = typeof VehicleProfileManager !== "undefined" ? VehicleProfileManager.missionLive : ({})
                return m.turnBackSeq !== undefined ? m.turnBackSeq : -2
            }
        }

        // Double-click overlay on MAP panel to swap
        MouseArea {
            parent: mapControl
            anchors.fill: parent
            acceptedButtons: Qt.LeftButton
            propagateComposedEvents: true
            z: 0   // below map interaction layer; only intercepts double-click

            onPressed: function(mouse) { mouse.accepted = false }
            onClicked: function(mouse) { mouse.accepted = false }
            onDoubleClicked: function(mouse) {
                _swapPanels()
                mouse.accepted = true
            }
        }

        // Landing at a point: the next tap on the map picks it
        MouseArea {
            objectName:   "landPickArea"
            parent:       mapControl
            anchors.fill: parent
            z:            QGroundControl.zOrderTopMost
            visible:      !!_root._rc && _root._rc.landPicking
            cursorShape:  Qt.CrossCursor
            onClicked: function(mouse) {
                _root._landPending = mapControl.toCoordinate(Qt.point(mouse.x, mouse.y), false)
                _root._rc.landPicking = false
                landAtDialog.open()
            }
        }
        Rectangle {
            objectName:     "landPickHint"
            parent:         mapControl
            visible:        !!_root._rc && _root._rc.landPicking
            z:              QGroundControl.zOrderTopMost + 1
            anchors.top:    parent.top
            anchors.topMargin: ScreenTools.defaultFontPixelHeight * 4
            anchors.horizontalCenter: parent.horizontalCenter
            width:          pickHintRow.implicitWidth + ScreenTools.defaultFontPixelWidth * 3
            height:         ScreenTools.defaultFontPixelHeight * 2.4
            radius:         height / 2
            color:          Qt.rgba(Colors.surface.r, Colors.surface.g, Colors.surface.b, 0.94)
            border.color:   Colors.warning
            border.width:   2
            Row {
                id:               pickHintRow
                anchors.centerIn: parent
                spacing:          ScreenTools.defaultFontPixelWidth * 1.5
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text:           qsTr("Tap the map where to land (up to %1 m away)").arg(_root._rc ? Math.round(_root._rc.landAtMaxM) : 1000)
                    font.pixelSize: Config.fontSizeSmall
                    font.bold:      true
                    color:          Colors.textPrimary
                }
                QGCButton {
                    objectName: "landPickCancel"
                    text:       qsTr("Cancel")
                    onClicked:  _root._rc.landPicking = false
                }
            }
        }

        // Landing under way (or how it ended)
        Rectangle {
            id:             landStatusChip
            objectName:     "landStatusChip"
            parent:         mapControl
            readonly property string _landing: _root._rc ? _root._rc.landing : ""
            readonly property string _text: _landing === "goingTo"
                                            ? (_root._rc.landDistanceM >= 0 ? qsTr("Flying to the landing point: %1 m").arg(Math.round(_root._rc.landDistanceM))
                                                                            : qsTr("Flying to the landing point"))
                                            : _landing === "landing" ? qsTr("Landing")
                                            : _root._landEndMsg
            visible:        _text !== "" && !(_root._rc && _root._rc.landPicking)
            z:              QGroundControl.zOrderTopMost + 1
            anchors.top:    parent.top
            anchors.topMargin: ScreenTools.defaultFontPixelHeight * 4
            anchors.horizontalCenter: parent.horizontalCenter
            width:          landStatusText.implicitWidth + ScreenTools.defaultFontPixelWidth * 3
            height:         ScreenTools.defaultFontPixelHeight * 2.2
            radius:         height / 2
            color:          Qt.rgba(Colors.surface.r, Colors.surface.g, Colors.surface.b, 0.94)
            border.color:   _landing !== "" ? Colors.warning : Colors.textSecondary
            border.width:   2
            Text {
                id:               landStatusText
                anchors.centerIn: parent
                text:             landStatusChip._text
                font.pixelSize:   Config.fontSizeSmall
                font.bold:        true
                color:            Colors.textPrimary
            }
        }

        //  VIDEO: lives in the "video panel" (left by default)
        //  NOTE: DO NOT modify FlyViewVideo internals, GStreamer lifecycle
        FlyViewVideo {
            id: videoControl
            pipView: _dummyPipView
            visible: QGroundControl.videoManager.hasVideo

            parent: _videoIsMain ? leftPanel : rightPanel
            anchors.fill: parent
        }

        // Double-click overlay on VIDEO panel to swap
        MouseArea {
            parent: videoControl
            anchors.fill: parent
            acceptedButtons: Qt.LeftButton
            propagateComposedEvents: true
            z: 0

            onPressed: function(mouse) { mouse.accepted = false }
            onClicked: function(mouse) { mouse.accepted = false }
            onDoubleClicked: function(mouse) {
                _swapPanels()
                mouse.accepted = true
            }
        }

        // Phase 3: boxes from the object detector, drawn over the video
        Item {
            id: detectionOverlay
            parent: videoControl
            anchors.fill: parent
            z: 1
            clip: true

            readonly property var _det: typeof DetectionProvider !== "undefined" ? DetectionProvider : null
            readonly property bool _on: _det && _det.enabled && _det.active
            visible: _det !== null && _det.active && QGroundControl.videoManager.decoding

            // The same video rectangle FlightDisplayViewVideo uses for each fit mode
            readonly property real _ar: QGroundControl.videoManager.gstreamerEnabled
                                        ? QGroundControl.videoManager.videoSize.width / Math.max(1, QGroundControl.videoManager.videoSize.height)
                                        : QGroundControl.videoManager.aspectRatio
            readonly property int _fit: QGroundControl.settingsManager.videoSettings.videoFit.rawValue
            readonly property real _panelAr: width / Math.max(1, height)
            readonly property real _vw: (_ar > 0 && (_fit === 1 || (_fit === 2 && _panelAr < _ar) || (_fit === 3 && _panelAr > _ar)))
                                        ? height * _ar : width
            readonly property real _vh: (_ar > 0 && (_fit === 0 || (_fit === 2 && _panelAr > _ar) || (_fit === 3 && _panelAr < _ar)))
                                        ? width / _ar : height
            readonly property real _vx: (width - _vw) / 2
            readonly property real _vy: (height - _vh) / 2

            Repeater {
                model: detectionOverlay._on ? detectionOverlay._det.objects : []

                Rectangle {
                    readonly property bool _sel: modelData.id === detectionOverlay._det.selectedId
                    x: detectionOverlay._vx + modelData.x * detectionOverlay._vw
                    y: detectionOverlay._vy + modelData.y * detectionOverlay._vh
                    width: modelData.bw * detectionOverlay._vw
                    height: modelData.bh * detectionOverlay._vh
                    color: "transparent"
                    border.width: _sel ? 3 : 2
                    border.color: _sel ? Colors.detectionSelected : Colors.detectionBox

                    Rectangle {
                        anchors.bottom: parent.top
                        anchors.left: parent.left
                        width: boxLabel.implicitWidth + 6
                        height: boxLabel.implicitHeight + 2
                        color: parent.border.color

                        Text {
                            id: boxLabel
                            anchors.centerIn: parent
                            text: modelData.label + " #" + modelData.id
                            font.pixelSize: Config.fontSizeSmall
                            font.bold: true
                            color: "black"
                        }
                    }

                    MouseArea {
                        objectName: "detectionBox"
                        anchors.fill: parent
                        onClicked: parent._sel ? detectionOverlay._det.clearSelection()
                                               : detectionOverlay._det.select(modelData.id)
                    }
                }
            }

            // Status and on/off switch, top left of the video
            Rectangle {
                objectName: "detectionChip"
                x: ScreenTools.defaultFontPixelWidth
                y: ScreenTools.defaultFontPixelHeight * 0.5
                width: detectionChipText.implicitWidth + ScreenTools.defaultFontPixelWidth * 2
                height: detectionChipText.implicitHeight + ScreenTools.defaultFontPixelHeight * 0.5
                radius: height / 2
                color: Qt.rgba(0, 0, 0, 0.6)
                border.color: detectionOverlay._det && detectionOverlay._det.enabled ? Colors.detectionBox : Colors.textDisabled

                Text {
                    id: detectionChipText
                    anchors.centerIn: parent
                    font.pixelSize: Config.fontSizeSmall
                    font.bold: true
                    color: Colors.textPrimary
                    text: {
                        const d = detectionOverlay._det
                        if (!d) return ""
                        if (!d.enabled) return qsTr("DETECT off · tap to turn on")
                        let t = qsTr("DETECT · %1 objects · %2 fps · %3 ms behind").arg(d.objects.length).arg(Math.round(d.fps)).arg(d.delayMs)
                        if (d.selectedId > 0)
                            t += d.selectedInView ? qsTr(" · selected %1 #%2").arg(d.selectedLabel).arg(d.selectedId)
                                                  : qsTr(" · %1 #%2 out of view").arg(d.selectedLabel).arg(d.selectedId)
                        return t
                    }
                }

                MouseArea {
                    anchors.fill: parent
                    onClicked: detectionOverlay._det.enabled = !detectionOverlay._det.enabled
                }
            }
        }

        // "No Video" placeholder
        Rectangle {
            visible: !QGroundControl.videoManager.hasVideo
            parent: _videoIsMain ? leftPanel : rightPanel
            anchors.fill: parent
            color: Colors.background

            Column {
                anchors.centerIn: parent
                spacing: ScreenTools.defaultFontPixelHeight * 0.6

                Text {
                    text: qsTr("NO SIGNAL")
                    font.pixelSize: ScreenTools.defaultFontPixelHeight * 2.4
                    color: Colors.textDisabled
                    anchors.horizontalCenter: parent.horizontalCenter
                }
                Text {
                    text: qsTr("No Video Stream")
                    font.pointSize: ScreenTools.defaultFontPointSize * 1.05
                    color: Colors.textDisabled
                    anchors.horizontalCenter: parent.horizontalCenter
                }
            }

            MouseArea {
                anchors.fill: parent
                onDoubleClicked: _swapPanels()
            }
        }

        // Dummy PipView for compatibility
        Item {
            id: _dummyPipView
            visible: false
            width: 0
            height: 0

            property var _pipContentItem: _dummyPipContent
            property var _windowContentItem: _dummyWindowContent

            Item {
                id: _dummyPipContent
            }
            Item {
                id: _dummyWindowContent
            }
        }

        //  WIDGET LAYER: toolbar strip + guided actions only.
        //  Instrument panel (bottom-right bloat) is hidden via corePlugin
        //  override; we draw our own compass in FlyViewCustomLayer.
        FlyViewWidgetLayer {
            id: widgetLayer
            anchors.fill: parent
            z: _fullItemZorder + 2
            parentToolInsets: _toolInsets
            mapControl: _mapControl
            visible: !QGroundControl.videoManager.fullScreen
            utmspActTrigger: utmspSendActTrigger
            isViewer3DOpen: viewer3DWindow.isOpen
        }

        // Custom overlay: telemetry strip at the bottom, compass top-right of the
        // map panel, preflight banner.
        FlyViewCustomLayer {
            id: customOverlay
            anchors.fill: parent
            z: _fullItemZorder + 3
            parentToolInsets: widgetLayer.totalToolInsets
            mapControl: _mapControl
            visible: !QGroundControl.videoManager.fullScreen

            // Panel geometry for the compass widget positioning.
            property rect mapPanelRect: _videoIsMain
                ? Qt.rect(rightPanel.x, 0, rightPanel.width, rightPanel.height)
                : Qt.rect(leftPanel.x,  0, leftPanel.width,  leftPanel.height)

            property rect videoPanelRect: _videoIsMain
                ? Qt.rect(leftPanel.x,  0, leftPanel.width,  leftPanel.height)
                : Qt.rect(rightPanel.x, 0, rightPanel.width, rightPanel.height)
        }

        FlyViewInsetViewer {
            id: widgetLayerInsetViewer
            anchors.fill: parent
            z: widgetLayer.z + 1
            insetsToView: widgetLayer.totalToolInsets
            visible: false
        }

        Connections {
            target: widgetLayer
            function onPreflightChecklistRequested() {
                customOverlay.openPreflightDialog()
            }
        }

        // FORK PATCH: RC-primary operation. The pilot flies from the
        // transmitter; the GCS only monitors and can send RTL or Land. Every
        // other stock guided action is switched off here, by overriding the
        // controller's show* bindings, so nothing in the Fly view can move the
        // aircraft into GUIDED or AUTO behind the pilot:
        //   - mission start / continue / resume prompts (they appear on their
        //     own when a mission is loaded),
        //   - the map-click menu (Go to, Orbit, ROI, Set home, Set estimator
        //     origin): with all of these off, FlyViewMap.onMapClicked opens
        //     nothing, so a tap on the map does nothing,
        //   - in-flight adjustments (altitude, speed, heading, loiter radius,
        //     pause) and takeoff,
        //   - the stock Emergency Stop, which is a forced disarm in the air.
        // Kept: RTL, Land, Land Abort, Arm/Disarm (both go through the arming
        // gate), Gripper.
        GuidedActionsController {
            id: guidedActionsController
            missionController: _missionController
            guidedValueSlider: _guidedValueSlider

            showStartMission:       false
            showContinueMission:    false
            showResumeMission:      false
            showTakeoff:            false
            showPause:              false
            showChangeAlt:          false
            showChangeSpeed:        false
            showChangeHeading:      false
            showChangeLoiterRadius: false
            showGotoLocation:       false
            showOrbit:              false
            showROI:                false
            showSetHome:            false
            showSetEstimatorOrigin: false
            showEmergenyStop:       false
        }

        GuidedValueSlider {
            id: guidedValueSlider
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            z: QGroundControl.zOrderTopMost
            visible: false
        }

        Viewer3D {
            id: viewer3DWindow
            anchors.fill: parent
        }
    }

    // The tapped landing point: confirm (fly there and land), pick again, or cancel.
    Dialog {
        id:              landAtDialog
        objectName:      "landAtDialog"
        parent:          Overlay.overlay
        title:           qsTr("Land at this point?")
        header: Label {
            text:           landAtDialog.title
            font.bold:      true
            font.pixelSize: Config.fontSizeDialogTitle
            color:          Colors.textPrimary
            padding:        Config.spacingMedium
            bottomPadding:  0
            background:     Rectangle { color: "transparent" }
        }
        modal:           true
        closePolicy:     Popup.CloseOnEscape
        anchors.centerIn: Overlay.overlay
        width:           ScreenTools.defaultFontPixelWidth * 48
        readonly property double _dist: _root._landPending && _root._rc
                                        ? _root._rc.distanceToM(_root._landPending.latitude, _root._landPending.longitude) : -1
        readonly property bool _tooFar: _dist > (_root._rc ? _root._rc.landAtMaxM : 1000)
        onRejected: _root._landPending = null

        ColumnLayout {
            width:   parent.width
            spacing: Config.spacingMedium
            Text {
                objectName:       "landAtText"
                Layout.fillWidth: true
                wrapMode:         Text.WordWrap
                text:             landAtDialog._dist < 0 ? qsTr("The drone's position is not known.")
                                  : landAtDialog._tooFar ? qsTr("Too far: %1 m away (at most %2 m). Pick a nearer point.")
                                                               .arg(Math.round(landAtDialog._dist)).arg(Math.round(_root._rc.landAtMaxM))
                                  : qsTr("%1 m away. The drone flies there at its current height (Guided), then lands and disarms.")
                                        .arg(Math.round(landAtDialog._dist))
                font.pixelSize:   Config.fontSizeSmall
                color:            landAtDialog._tooFar || landAtDialog._dist < 0 ? Colors.warning : Colors.textPrimary
            }
            Text {
                Layout.fillWidth: true
                wrapMode:         Text.WordWrap
                text:             qsTr("Check the point is clear and flat. The way there is a straight line: nothing is avoided.")
                font.pixelSize:   Config.fontSizeSmall
                color:            Colors.textSecondary
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: Config.spacingMedium
                QGCButton {
                    objectName:       "landAtCancel"
                    text:             qsTr("Cancel")
                    Layout.fillWidth: true
                    onClicked:        landAtDialog.reject()
                }
                QGCButton {
                    objectName:       "landAtPickAgain"
                    text:             qsTr("Pick again")
                    Layout.fillWidth: true
                    onClicked:        { _root._landPending = null; landAtDialog.close(); _root._rc.landPicking = true }
                }
                QGCButton {
                    objectName:       "landAtConfirm"
                    text:             qsTr("Fly there and land")
                    primary:          true
                    enabled:          landAtDialog._dist >= 0 && !landAtDialog._tooFar && !!_root._rc && _root._rc.canLandAt
                    Layout.fillWidth: true
                    onClicked: {
                        _root._rc.landAt(_root._landPending.latitude, _root._landPending.longitude)
                        _root._landPending = null
                        landAtDialog.close()
                    }
                }
            }
        }
    }
}
