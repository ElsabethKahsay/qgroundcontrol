// Compact label + value column used in the flight stats banner.
import QtQuick
import QtQuick.Layouts
import com.uav.preflight 1.0

Column {
    id: root
    spacing: 2

    property string label
    property string value
    property color valueColor: Colors.textPrimary

    Text {
        text: root.label
        font.pixelSize: Config.fontSizeSmall
        color: Colors.textSecondary
    }
    Text {
        text: root.value
        font.pixelSize: Config.fontSizeH3 * Config.fontScale
        font.bold: true
        color: root.valueColor
    }
}