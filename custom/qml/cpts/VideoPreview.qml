// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 UAV Preflight Contributors
// File: qml/cpts/VideoPreview.qml
// Description: Component to show the video stream and trigger gimbal tests.

import QtQuick
import QtQuick.Controls
import com.uav.preflight 1.0

Rectangle {
    id: root
    width: parent ? parent.width : 360
    height: 240
    color: Colors.surface
    radius: Config.radiusMedium
    border.color: Colors.border
    border.width: 1

    property bool linkActive: VideoManager.videoLinkActive

    Column {
        anchors.centerIn: parent
        spacing: Config.spacingMedium
        visible: !linkActive

        Text {
            text: qsTr("No Video Stream")
            color: Colors.textSecondary
            font.pixelSize: Config.fontSizeBody
            anchors.horizontalCenter: parent.horizontalCenter
        }
    }

    // Mock video stream (since QtMultimedia wasn't included)
    Item {
        anchors.fill: parent
        anchors.margins: 2
        visible: linkActive
        clip: true

        Rectangle {
            anchors.fill: parent
            color: Colors.background
            radius: Config.radiusMedium - 2
        }

        // Animated noise/grid to simulate video
        Grid {
            anchors.centerIn: parent
            columns: 10
            spacing: 2
            Repeater {
                model: 50
                Rectangle {
                    width: 20
                    height: 20
                    color: Qt.rgba(Math.random()*0.5, Math.random()*0.5, 0.8, 0.3)
                    
                    SequentialAnimation on opacity {
                        loops: Animation.Infinite
                        NumberAnimation { to: 0.1; duration: 500 + Math.random() * 1000 }
                        NumberAnimation { to: 0.8; duration: 500 + Math.random() * 1000 }
                    }
                }
            }
        }

        Text {
            text: "Stream: " + VideoManager.videoStreamUrl
            color: Colors.primary
            font.pixelSize: Config.fontSizeSmall
            anchors.bottom: parent.bottom
            anchors.left: parent.left
            anchors.margins: Config.spacingSmall
        }
        
        Text {
            text: VideoManager.isRecording ? "REC" : ""
            color: Colors.error
            font.pixelSize: Config.fontSizeBody
            anchors.top: parent.top
            anchors.right: parent.right
            anchors.margins: Config.spacingSmall
        }
    }

    // Controls overlay
    Row {
        anchors.bottom: parent.bottom
        anchors.right: parent.right
        anchors.margins: Config.spacingSmall
        spacing: Config.spacingSmall
        visible: linkActive

        CustomButton {
            text: VideoManager.isRecording ? qsTr("Stop REC") : qsTr("Start REC")
            variant: VideoManager.isRecording ? "normal" : "danger"   // red = record, as on a camera
            onClicked: {
                if (VideoManager.isRecording) {
                    VideoManager.stopRecording()
                } else {
                    VideoManager.startRecording()
                }
            }
        }
    }
}
