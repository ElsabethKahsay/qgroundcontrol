// Component: ActionCheckCard
// Purpose: The button of an action check (select a pack, open the motor table,
//   run a test). Shows "Running..." while the action runs. It is the app's
//   standard button (CustomButton), so it looks like every other button; the
//   check's own status is shown by the card around it.
// Properties:
//   check (var, required) — the check object with properties {checkId, status, evaluate()}
//   actionLabel (string) — custom label for the action button (default: "Run")
//   running (bool) — whether the action is currently executing
//   repeatable (bool) — keep the button usable after a pass (e.g. "Change pack")
// Signals:
//   actionTriggered(string checkId) — emitted when user clicks the action button
//   actionCompleted(string checkId, bool success) — emitted when action finishes
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import com.uav.preflight 1.0

Item {
    id: root

    required property var check

    property string actionLabel: "Run"
    property bool running: false
    /// Keep the button live after a pass (e.g. "Change pack").
    property bool repeatable: false

    signal actionTriggered(string checkId)
    signal actionCompleted(string checkId, bool success)

    implicitHeight: actionBtn.implicitHeight

    readonly property bool passed: check && check.status === 1
    readonly property bool failed: check && check.status === 2

    CustomButton {
        id: actionBtn
        width: parent.width
        text: running ? qsTr("Running...") : actionLabel
        enabled: !running && check && (!passed || repeatable)
        onClicked: if (check) root.actionTriggered(check.checkId)
    }
}
