import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs

import QGroundControl
import QGroundControl.Controls
import QGroundControl.Palette
import QGroundControl.MultiVehicleManager
import QGroundControl.ScreenTools
import QGroundControl.Controllers
import com.uav.preflight 1.0

Rectangle {
    id:     _root
    width:  parent.width
    height: ScreenTools.toolbarHeight
    color:  qgcPal.toolbarBackground

    property var    _activeVehicle:     QGroundControl.multiVehicleManager.activeVehicle
    property bool   _communicationLost: _activeVehicle ? _activeVehicle.vehicleLinkManager.communicationLost : false
    property color  _mainStatusBGColor: qgcPal.brandingPurple

    function dropMainStatusIndicatorTool() {
        mainStatusIndicator.dropMainStatusIndicator();
    }

    QGCPalette { id: qgcPal }

    // ── Land: the choice (here / a point on the map) and stopping it ──
    readonly property var    _rc:      typeof RcFailsafe !== "undefined" ? RcFailsafe : null
    readonly property string _landing: _rc ? _rc.landing : ""

    Dialog {
        id:              landDialog
        objectName:      "landDialog"
        parent:          Overlay.overlay
        title:           qsTr("Land")
        header: Label {
            text:           landDialog.title
            font.bold:      true
            font.pixelSize: Config.fontSizeDialogTitle
            color:          Colors.textPrimary
            padding:        Config.spacingMedium
            bottomPadding:  0
            background:     Rectangle { color: "transparent" }
        }
        modal:           true
        closePolicy:     Popup.CloseOnEscape | Popup.CloseOnPressOutside
        anchors.centerIn: Overlay.overlay
        width:           ScreenTools.defaultFontPixelWidth * 46

        ColumnLayout {
            width:   parent.width
            spacing: Config.spacingMedium
            Text {
                Layout.fillWidth: true
                wrapMode:       Text.WordWrap
                text:           qsTr("Land here: the drone comes straight down where it is and disarms on the ground (ArduPilot LAND).")
                font.pixelSize: Config.fontSizeSmall
                color:          Colors.textPrimary
            }
            Text {
                Layout.fillWidth: true
                wrapMode:       Text.WordWrap
                text:           _root._rc && _root._rc.canLandAt
                                ? qsTr("Or pick a point on the map, up to %1 m away: it flies there at its current height, then lands.").arg(Math.round(_root._rc.landAtMaxM))
                                : qsTr("Picking a point on the map needs a good GPS.")
                font.pixelSize: Config.fontSizeSmall
                color:          _root._rc && _root._rc.canLandAt ? Colors.textSecondary : Colors.warning
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: Config.spacingMedium
                QGCButton {
                    objectName:       "landCancelButton"
                    text:             qsTr("Cancel")
                    Layout.fillWidth: true
                    onClicked:        landDialog.close()
                }
                QGCButton {
                    objectName:       "landPickButton"
                    text:             qsTr("Pick on the map")
                    enabled:          !!_root._rc && _root._rc.canLandAt
                    Layout.fillWidth: true
                    onClicked:        { _root._rc.landPicking = true; landDialog.close() }
                }
                QGCButton {
                    objectName:       "landHereButton"
                    text:             qsTr("Land here")
                    primary:          true
                    Layout.fillWidth: true
                    onClicked:        { _root._rc.landHere(); landDialog.close() }
                }
            }
        }
    }

    Dialog {
        id:              stopLandDialog
        objectName:      "stopLandDialog"
        parent:          Overlay.overlay
        title:           qsTr("Stop the landing?")
        header: Label {
            text:           stopLandDialog.title
            font.bold:      true
            font.pixelSize: Config.fontSizeDialogTitle
            color:          Colors.textPrimary
            padding:        Config.spacingMedium
            bottomPadding:  0
            background:     Rectangle { color: "transparent" }
        }
        standardButtons: Dialog.Ok | Dialog.Cancel
        modal:           true
        closePolicy:     Popup.CloseOnEscape
        anchors.centerIn: Overlay.overlay
        width:           ScreenTools.defaultFontPixelWidth * 40
        Text {
            width:          parent.width
            wrapMode:       Text.WordWrap
            text:           qsTr("The drone stops the landing and holds where it is (Loiter). Without a good GPS it cannot hold its position and drifts.")
            font.pixelSize: Config.fontSizeSmall
            color:          Colors.textPrimary
        }
        onAccepted: if (_root._rc) _root._rc.cancelLanding()
    }

    // ── Return to launch: the confirm dialog and the copter's answer ──
    readonly property var  _bridge: typeof TelemetryProvider !== "undefined" ? TelemetryProvider : null
    readonly property bool _inRtl:  !!_bridge && _bridge.flightMode.toUpperCase().indexOf("RTL") !== -1
    property string _rtlResultLabel: ""
    property bool   _rtlResultConfirmed: false
    property int    _rtlToastSecsLeft: 0

    function _showRtlResult(ok, label) {
        _rtlResultConfirmed = ok
        _rtlResultLabel = label
        _rtlToastSecsLeft = 6
        rtlToastTimer.restart()
    }

    Timer {
        id:          rtlToastTimer
        interval:    1000
        repeat:      true
        onTriggered: {
            _root._rtlToastSecsLeft -= 1
            if (_root._rtlToastSecsLeft <= 0) {
                rtlToastTimer.stop()
                _root._rtlToastSecsLeft = 0
            }
        }
    }
    Component.onDestruction: rtlToastTimer.stop()

    Dialog {
        id:              rtlDialog
        objectName:      "rtlConfirmDialog"
        parent:          Overlay.overlay
        title:           qsTr("Return to launch?")
        header: Label {
            text:           rtlDialog.title
            font.bold:      true
            font.pixelSize: Config.fontSizeDialogTitle
            color:          Colors.textPrimary
            elide:          Label.ElideRight
            padding:        Config.spacingMedium
            bottomPadding:  0
            background:     Rectangle { color: "transparent" }
        }
        standardButtons: Dialog.Ok | Dialog.Cancel
        modal:           true
        closePolicy:     Popup.CloseOnEscape
        anchors.centerIn: Overlay.overlay
        width:           ScreenTools.defaultFontPixelWidth * 40

        Text {
            width:          parent.width
            wrapMode:       Text.WordWrap
            text:           qsTr("The copter flies home and lands (ArduPilot RTL). You can take over at any time with the remote.")
            font.pixelSize: Config.fontSizeSmall
            color:          Colors.textPrimary
        }
        onAccepted: {
            if (_root._bridge && !_root._bridge.returnToLaunch())
                _root._showRtlResult(false, qsTr("RTL not sent: no copter connected"))
        }
    }

    Connections {
        target:               _root._bridge
        ignoreUnknownSignals: true
        function onRtlCommandCompleted(success) {
            _root._showRtlResult(success, success ? qsTr("Returning to launch")
                                                  : qsTr("RTL not confirmed by the copter"))
        }
    }

    // The copter's answer, just below the Return button.
    Rectangle {
        id:           rtlResultToast
        objectName:   "rtlResultToast"
        parent:       Overlay.overlay
        visible:      _root._rtlToastSecsLeft > 0
        x:            rtlToolbarButton.mapToItem(Overlay.overlay, 0, 0).x
        y:            _root.height + ScreenTools.defaultFontPixelHeight * 0.4
        z:            QGroundControl.zOrderWidgets + 5
        width:        rtlToastRow.implicitWidth + ScreenTools.defaultFontPixelWidth * 3
        height:       ScreenTools.defaultFontPixelHeight * 2.2
        radius:       height / 2
        color:        _root._rtlResultConfirmed ? Qt.rgba(Colors.successFill.r, Colors.successFill.g, Colors.successFill.b, 0.93)
                                                : Qt.rgba(Colors.warningFill.r, Colors.warningFill.g, Colors.warningFill.b, 0.92)
        border.width: 1
        border.color: _root._rtlResultConfirmed ? Qt.rgba(Colors.success.r, Colors.success.g, Colors.success.b, 0.55)
                                                : Qt.rgba(Colors.warning.r, Colors.warning.g, Colors.warning.b, 0.55)
        Row {
            id:               rtlToastRow
            anchors.centerIn: parent
            spacing:          ScreenTools.defaultFontPixelWidth * 0.6
            Text {
                text:           _root._rtlResultConfirmed ? "\u2713" : "\u26A0"
                font.pixelSize: Config.fontSizeBody
                color:          Colors.textPrimary
                anchors.verticalCenter: parent.verticalCenter
            }
            Text {
                text:           _root._rtlResultLabel
                font.pixelSize: Config.fontSizeSmall
                font.weight:    Font.DemiBold
                color:          Colors.textPrimary
                anchors.verticalCenter: parent.verticalCenter
            }
        }
    }

    Rectangle {
        anchors.left:   parent.left
        anchors.right:  parent.right
        anchors.bottom: parent.bottom
        height:         1
        color:          qgcPal.buttonBorder
    }

    Rectangle {
        anchors.fill: viewButtonRow
        gradient: Gradient {
            orientation: Gradient.Horizontal
            GradientStop { position: 0;                                     color: _mainStatusBGColor }
            GradientStop { position: currentButton.x + currentButton.width; color: _mainStatusBGColor }
            GradientStop { position: 1;                                     color: _root.color }
        }
    }

    RowLayout {
        id:                     viewButtonRow
        anchors.bottomMargin:   1
        anchors.top:            parent.top
        anchors.bottom:         parent.bottom
        spacing:                ScreenTools.defaultFontPixelWidth / 2

        // FORK PATCH: the Skywin logo replaces QGC's. The stock button draws
        // its icon in a small square, which squeezes a wide logo; this draws
        // the logo at its own aspect ratio, 2.6 text lines tall.
        // qrc:/custom/brand/logo is a transparent PNG (white lettering, teal
        // accent), so it sits on the status band with no box of its own.
        QGCToolBarButton {
            id:                     currentButton
            Layout.preferredHeight: viewButtonRow.height
            logo:                   true
            onClicked:              mainWindow.showToolSelectDialog()

            contentItem: Item {
                implicitHeight: ScreenTools.defaultFontPixelHeight * 2.6
                implicitWidth:  implicitHeight * _logoAspect

                readonly property real _logoAspect: _logo.sourceSize.height > 0
                                                    ? _logo.sourceSize.width / _logo.sourceSize.height : 2.75

                Image {
                    id:           _logo
                    anchors.fill: parent
                    source:       "qrc:/custom/brand/logo"
                    fillMode:     Image.PreserveAspectFit
                    smooth:       true
                    mipmap:       true
                }
            }
        }

        MainStatusIndicator {
            id: mainStatusIndicator
            Layout.preferredHeight: viewButtonRow.height
        }

        // FORK PATCH: Return to launch, next to the flight mode
        // (the first indicator to its right). On whenever a copter is
        // connected and not already returning; asks first; the copter's own
        // answer is shown below the bar. One RTL path:
        // TelemetryProvider.returnToLaunch() (ArduPilot's RTL mode command).
        QGCButton {
            id:                 rtlToolbarButton
            objectName:         "rtlToolbarButton"
            text:               qsTr("Return")
            enabled:            !!_activeVehicle && !_root._inRtl
            Layout.alignment:   Qt.AlignVCenter
            onClicked:          rtlDialog.open()
            ToolTip.visible:    hovered
            ToolTip.text:       qsTr("Return to launch (RTL)")
            ToolTip.delay:      400
        }

        // Land: here (ArduPilot LAND), or at a point picked on the map (good
        // GPS needed: it flies there in Guided, then lands). While a landing
        // is under way the button stops it (the drone then holds).
        QGCButton {
            id:                 landToolbarButton
            objectName:         "landToolbarButton"
            text:               _root._landing !== "" ? qsTr("Stop landing") : qsTr("Land")
            enabled:            !!_root._rc && (_root._rc.canLand || _root._landing !== "")
            Layout.alignment:   Qt.AlignVCenter
            onClicked:          _root._landing !== "" ? stopLandDialog.open() : landDialog.open()
            ToolTip.visible:    hovered
            ToolTip.text:       _root._landing !== "" ? qsTr("Stop the landing: the drone holds where it is")
                                                      : qsTr("Land here, or pick a point on the map")
            ToolTip.delay:      400
        }

        QGCButton {
            id:                 disconnectButton
            text:               qsTr("Disconnect")
            onClicked:          _activeVehicle.closeVehicle()
            visible:            _activeVehicle && _communicationLost
        }
    }

    QGCFlickable {
        id:                     toolsFlickable
        anchors.leftMargin:     ScreenTools.defaultFontPixelWidth * ScreenTools.largeFontPointRatio * 1.5
        anchors.rightMargin:    ScreenTools.defaultFontPixelWidth / 2
        anchors.left:           viewButtonRow.right
        anchors.bottomMargin:   1
        anchors.top:            parent.top
        anchors.bottom:         parent.bottom
        anchors.right:          parent.right
        contentWidth:           toolIndicators.width
        flickableDirection:     Flickable.HorizontalFlick

        FlyViewToolBarIndicators { id: toolIndicators }
    }

    Rectangle {
        anchors.bottom: parent.bottom
        height:         _root.height * 0.05
        width:          _activeVehicle ? _activeVehicle.loadProgress * parent.width : 0
        color:          qgcPal.colorGreen
        visible:        !largeProgressBar.visible
    }

    Rectangle {
        id:             largeProgressBar
        anchors.bottom: parent.bottom
        anchors.left:   parent.left
        anchors.right:  parent.right
        height:         parent.height
        color:          qgcPal.window
        visible:        _showLargeProgress

        property bool _initialDownloadComplete: _activeVehicle ? _activeVehicle.initialConnectComplete : true
        property bool _userHide:                false
        property bool _showLargeProgress:       !_initialDownloadComplete && !_userHide && qgcPal.globalTheme === QGCPalette.Light

        Connections {
            target:                 QGroundControl.multiVehicleManager
            function onActiveVehicleChanged(activeVehicle) { largeProgressBar._userHide = false }
        }

        Rectangle {
            anchors.top:    parent.top
            anchors.bottom: parent.bottom
            width:          _activeVehicle ? _activeVehicle.loadProgress * parent.width : 0
            color:          qgcPal.colorGreen
        }

        QGCLabel {
            anchors.centerIn:   parent
            text:               qsTr("Downloading")
            font.pointSize:     ScreenTools.largeFontPointSize
        }

        QGCLabel {
            anchors.margins:    _margin
            anchors.right:      parent.right
            anchors.bottom:     parent.bottom
            text:               qsTr("Click anywhere to hide")

            property real _margin: ScreenTools.defaultFontPixelWidth / 2
        }

        MouseArea {
            anchors.fill:   parent
            onClicked:      largeProgressBar._userHide = true
        }
    }
}