// Component: BatteryStatusChip
// Purpose: Live battery SOC + remaining-flight-time chip for the Fly view.
//   Reads SOC/current from TelemetryProvider (BATTERY_STATUS) and the pack
//   capacity from VehicleProfileManager; never recalculates SOC from voltage.
//   Display states:
//     no signal / stale (no BATTERY_STATUS in 5 s)  → "— · —"
//     FC not configured (battery_remaining = -1)    → "? · —"
//     disarmed or current below gate (3 A)          → "87% · —"
//     armed + current streaming + capacity known    → "87% · ~29 min"
//   Tapping the chip toggles a lightweight detail popover that may coexist
//   with the panel quick actions: the charge and where it comes from, why
//   RETURN NOW is on, time/distance left, the rest of the trip, charge left
//   and usable above the reserve, charge used this flight, the current and
//   voltage (per cell, reserve voltage), the pack (flagged while it is still
//   the default), the motor table, the pre-flight estimate and the payload.
// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 UAV Preflight Contributors

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import com.uav.preflight 1.0

import QGroundControl
import QGroundControl.Controls
import QGroundControl.ScreenTools

Rectangle {
    id: root

    // Minimum gate current (A) below which flight time is never shown.
    readonly property double kMinGateA: 3.0

    // ── Live data sources ──
    readonly property var _tel: typeof TelemetryProvider !== "undefined" ? TelemetryProvider : null
    readonly property var _profile: typeof VehicleProfileManager !== "undefined" ? VehicleProfileManager : null

    readonly property bool _connected: _tel ? _tel.isConnected : false
    // Pack waived for this flight: the stored S/P/mAh may be another pack's,
    // so no flight-time estimate is shown, only the charge.
    readonly property bool _packWaived: _profile ? _profile.batteryPackWaived : false
    // No pack selected for this flight (none entered, or waived): no estimate
    // at all; the % is the autopilot's own, as stock QGC shows it, and the
    // chip says so. The default pack (6S 1P 5000 mAh) is never assumed.
    readonly property bool _noPack: !!_profile && _profile.packEntered === false
    readonly property bool _noEstimate: _noPack || _packWaived
    // SOC + estimated time come from VehicleProfileManager (the shared live
    // estimate refreshed every 2 s) so the chip always agrees with the panel.
    readonly property int _soc: {
        // The GCS's own figure when the estimate runs (displaySocPct: the
        // charge counted from the arm in flight, the pack's resting voltage on
        // the ground), the FC's % otherwise.
        if (_profile && _profile.displaySocPct >= 0) return _profile.displaySocPct
        if (_profile && _profile.liveSOC >= 0) return _profile.liveSOC
        if (_tel && _tel.batterySocPct >= 0) return _tel.batterySocPct
        return -1
    }
    // Where the % comes from, for the tooltip.
    readonly property bool _socFromCount: _profile ? _profile.displaySocFromCount : false
    readonly property double _timeMin:  _profile ? _profile.liveTimeMins : -1
    // Motor-table estimate (copter linked to its motor table): replaces the
    // generic estimate. Before the arm it shows the cruise
    // endurance with the payload; in flight the time left; "RETURN NOW" when
    // the rest of the trip (target, time there, home, land) no longer fits.
    readonly property var  _pl: _profile ? _profile.powerLive : ({})
    // The mission estimate in flight (empty on the ground or with no mission).
    readonly property var  _ml: _profile ? _profile.missionLive : ({})
    readonly property bool _plActive: !!_pl && _pl.active === true && !_noEstimate
    // The GCS joined an armed copter whose current sensor reads 0 A: the
    // charge (and so the % and time left) is unknown — the FC's 100 % is not
    // a real reading. Advice only; nothing here holds the arm.
    readonly property bool _chargeUnknown: !!_pl && _pl.chargeUnknown === true
    // The pack held below its critical voltage in flight: empty whatever the
    // counted % says (VehicleProfileManager::lowVoltStep). Shown first.
    readonly property bool _voltageEmpty: !!_pl && _pl.voltageEmpty === true
    readonly property bool _returnNow: _plActive && _pl.returnNow === true
    // Already returning or landing and the way down uses the reserve (the
    // trip to a target; not a reason to "return": it already is).
    readonly property bool _landingOnReserve: _plActive && _pl.landingOnReserve === true
    readonly property bool  _armed:     _tel ? _tel.armed : false
    readonly property double _iSmooth:  _tel ? _tel.batteryCurrentSmoothAmps : 0
    readonly property double _voltage:  _tel ? _tel.batteryVoltage : 0
    readonly property int    _series:       _profile ? _profile.batterySeriesCells : 0
    readonly property int    _parallel:     _profile ? _profile.batteryParallelCells : 0
    readonly property int    _cellMah:      _profile ? _profile.batteryCellMah : 0
    readonly property double _capacityAh:   _noEstimate ? 0
        : (_profile && _profile.capacityAh > 0)
        ? _profile.capacityAh
        : (_parallel > 0 && _cellMah > 0 ? (_parallel * _cellMah) / 1000.0 : 0)

    // remaining_Ah = capacity × (SOC/100);
    // usable_Ah = capacity × (SOC/100 − reserve) — the reserve is a share of the
    // whole pack, so usable reaches 0 at the reserve (same rule as the C++ estimate).
    readonly property double _remainingAh:  (_soc >= 0 && _capacityAh > 0)
        ? _capacityAh * (_soc / 100.0)
        : -1
    readonly property double _usableAh: (_profile && _capacityAh > 0)
        ? _profile.usableAhAboveReserveFor(_soc) + 0 * _profile.batteryReserve   // re-evaluate on reserve change
        : -1
    // At or below the reserve while flying: land now.
    readonly property bool _atReserve: _timeShown && _timeMin <= 0

    // Before arming there is no current draw to time against, so the chip
    // shows the pre-flight estimate instead: the selected pack's usable
    // energy (above the reserve) divided by this vehicle's energy use per
    // minute, learned from its past flights or a per-airframe default.
    // It is refreshed every few seconds while connected and disarmed.
    property var _preEst: null
    readonly property bool _preEstShown: _connected && !_armed && !_noEstimate && !!_preEst && _preEst.configured
                                         && !_preEst.atReserve
    function _refreshPreEst() {
        if (typeof PowerModel === "undefined" || !PowerModel || !_profile || !_connected || _armed) {
            _preEst = null
            return
        }
        _preEst = PowerModel.preflightEstimate(_profile.currentDeviceUid, _profile.currentPayloadWeightKg)
    }
    Timer {
        id: preEstTimer
        interval: 3000
        repeat: true
        running: root._connected && !root._armed
        triggeredOnStart: true
        onTriggered: root._refreshPreEst()
    }

    readonly property bool _gateOk: _connected && _armed && _iSmooth >= kMinGateA
    readonly property bool _socKnown: _connected && _fresh && _soc >= 0
    readonly property bool _canComputeTime:
        _socKnown && _gateOk && _capacityAh > 0 && _iSmooth > 0

    // Where the shown % comes from, in words, for the detail popover.
    readonly property string _socSource: _socFromCount ? (_armed ? qsTr("charge at arming less used") : qsTr("resting voltage"))
                                                       : qsTr("flight controller")
    // A new copter starts with this default pack (6S 1P 5000 mAh LiPo) until
    // its own is set on the Vehicles page; every estimate depends on it.
    readonly property bool _packIsDefault: _series === 6 && _parallel === 1 && _cellMah === 5000
                                           && !!_profile && _profile.batteryType === "LiPo"
    readonly property string _packText: (_series > 0 && _parallel > 0 && _cellMah > 0)
        ? _series + "S " + _parallel + "P " + _capacityAh.toFixed(1) + " Ah " + (_profile ? _profile.batteryType : "")
          + " · " + qsTr("reserve %1 %").arg(Math.round((_profile ? _profile.batteryReserve : 0.2) * 100))
        : qsTr("not set")
    // Charge used since the arm: the estimate's start charge (resting
    // voltage at the arm) less its charge now; -1 when either is unknown.
    readonly property double _usedAh: (_plActive && _armed && _capacityAh > 0
                                       && typeof _pl.startSocPct === "number" && _pl.startSocPct >= 0
                                       && typeof _pl.socNowPct === "number" && _pl.socNowPct >= 0)
        ? Math.max(0, _capacityAh * (_pl.startSocPct - _pl.socNowPct) / 100.0) : -1
    // The motor table's current is the one counted when the GCS keeps the
    // count (no measuring sensor); the sensor's own reading otherwise.
    readonly property bool _tableCurrentShown: _plActive && _armed && _pl.chargeSource !== "fc"
                                               && typeof _pl.tableCurrentA === "number" && _pl.tableCurrentA >= 0

    Connections {
        target: _profile
        ignoreUnknownSignals: true
        function onBatteryConfigChanged() {}
        function onLiveDataChanged() {}
    }

    // Detail popover toggling (opened by chip tap or the Flight-time quick action).
    property bool detailOpen: false
    /// The detail panel is pinned: a click elsewhere does not close it (only its ✕).
    property bool detailPinned: false
    onDetailOpenChanged: if (detailOpen) detailPinned = false
    function toggleDetail() { detailOpen = !detailOpen }

    // Freshness. Primary source is the bridge's BATTERY_STATUS age
    // (VehicleTelemetry.batteryDataValid / batteryStale). When the FC never
    // reports SOC the bridge cannot say, so fall back to "a battery value
    // changed in the last 5 s" (_changeFresh).
    readonly property bool _fresh: _connected && !VehicleTelemetry.batteryStale
                                   && (VehicleTelemetry.batteryDataValid || _changeFresh)
    property bool _changeFresh: _connected && (_voltage > 0.1 || _soc >= 0 || (_tel && _tel.batteryCurrentAmps > 0))
    Timer {
        id: freshnessTimer
        interval: 5000
        repeat: false
        onTriggered: root._changeFresh = false
    }
    Connections {
        target: root._tel
        function onBatterySocPctChanged()               { root._changeFresh = true; freshnessTimer.restart() }
        function onBatteryCurrentSmoothAmpsChanged()    { root._changeFresh = true; freshnessTimer.restart() }
        function onBatteryCurrentAmpsChanged()          { root._changeFresh = true; freshnessTimer.restart() }
        function onBatteryVoltageChanged()              { root._changeFresh = true; freshnessTimer.restart() }
    }

    // ── Label + color per display-state table ──
    readonly property string _label: {
        if (!_connected)            return "— · —"   // no vehicle
        if (!_fresh)                return "STALE"   // stale / no BATTERY_STATUS
        if (_voltageEmpty)          return "0% · LOW VOLTAGE \u2014 LAND"
        if (_chargeUnknown)         return "? · charge unknown"   // joined in flight, dead sensor
        if (_soc < 0)               return "? · —"   // FC not configured
        if (_noEstimate)            return _soc + "% · autopilot"
        if (_returnNow)             return "RETURN NOW"
        if (_landingOnReserve)      return _soc + "% · ON RESERVE"
        // The time left is in the Fly view's info box ("Left"); the chip
        // says the charge, and the reserve when it is reached.
        if (!_plActive && _gateOk && _atReserve) return _soc + "% · RESERVE \u2014 LAND"
        return _soc + "%"
    }
    readonly property bool _timeShown: _socKnown && _timeMin >= 0 && !_noEstimate

    // A distance from the live estimate; "-- km" while it is not known (no
    // mission speed read from the copter yet).
    function _km(km) { return km >= 0 ? Number(km).toFixed(1) + " km" : "\u2014 km" }

    readonly property string _tooltipBase: {
        if (!_connected)            return "No vehicle connected"
        if (!_fresh)                return "No battery telemetry (stale)"
        if (_soc < 0)               return "Battery SOC not reported by flight controller"
        if (_packWaived)            return "Battery pack waived by " + _profile.batteryPackWaivedBy
                                           + ": the charge shown is the autopilot's own (as stock QGC), no estimate for this flight"
        if (_noPack)                return "Battery pack not entered: the charge shown is the autopilot's own (as stock QGC). "
                                           + "Select the pack in the checklist for the charge, time left and RETURN NOW estimate"
        if (_landingOnReserve)      return "Returning: the way home and the landing need " + Number(_pl.tripNeedAh).toFixed(1)
                                           + " Ah, " + Number(_pl.usableAh).toFixed(1) + " Ah left above the reserve: "
                                           + "the landing will use the reserve"
        if (_returnNow)             return _pl.returnNowFrom === "mission" ? _pl.returnNowWhy
                                         : "The rest of the trip needs " + Number(_pl.tripNeedAh).toFixed(1) + " Ah, "
                                           + Number(_pl.usableAh).toFixed(1) + " Ah left above the reserve: return now"
                                           + (_pl.gpsPoor ? " (GPS unreliable: the distance home may be wrong)" : "")
        if (_plActive && !_armed)   return _pl.typeName + ": cruise ~" + Math.round(_pl.cruiseMin) + " min / "
                                           + root._km(_pl.cruiseKm) + ", hover ~" + Math.round(_pl.hoverMin)
                                           + " min with the payload entered"
                                           + (_pl.startSocPct < 100 ? " (pack not full: about " + Math.round(_pl.startSocPct)
                                                                       + " % from its voltage)" : "")
        if (_plActive)              return _pl.typeName + ": ~" + Math.round(_pl.timeLeftMin) + " min / "
                                           + root._km(_pl.distLeftKm) + " left at the current draw"
                                           + (_pl.gpsPoor ? " (GPS unreliable: the distance may be wrong)" : "")
                                           + " \u2014 tap for detail"
        if (_preEstShown)           return "Pre-flight estimate for the selected pack (" + _preEst.sourceLabel + ") \u2014 the live estimate starts once armed"
        if (!_gateOk)               return "Arm and draw ≥ " + kMinGateA.toFixed(1) + " A to estimate flight time"
        if (!_canComputeTime)       return "Configure battery pack (N_S · N_P · mAh) to estimate flight time"
        if (_atReserve)             return "Battery is at the reserve (" + Math.round((_profile ? _profile.batteryReserve : 0.2) * 100) + " % of the pack): land now"
        return "Estimated flight time at current draw (" + _iSmooth.toFixed(1) + " A smoothed) \u2014 tap for detail"
    }
    readonly property string _tooltip: _voltageEmpty ? _pl.voltageEmptyWhy
        : _chargeUnknown
        ? (_pl.chargeUnknownWhy || "Charge unknown: the GCS joined during the flight and the current sensor reads 0 A")
        : _tooltipBase + (_connected && _fresh && _soc >= 0
           ? " \u2014 % from " + (_socFromCount ? (_armed ? "the charge at arming less what was used"
                                                         : "the pack's resting voltage")
                                               : "the flight controller")
           : "")

    readonly property color _textColor: {
        if (_connected && !_fresh) return Colors.statusStale
        if (_voltageEmpty)  return Colors.error
        if (_chargeUnknown) return Colors.warning
        if (!_socKnown) return Colors.textDisabled
        if (_atReserve || _returnNow) return Colors.error
        if (_landingOnReserve)      return Colors.warning
        if (_soc > 30)  return Colors.success
        if (_soc >= 15) return Colors.warning
        return Colors.error
    }

    // Flash when SOC < 10 %.
    property bool _flashOn: false
    Timer {
        id: lowSocFlashTimer
        interval: 500
        repeat: true
        running: root._socKnown && !root._chargeUnknown && root._soc >= 0 && root._soc < 10
        onTriggered: root._flashOn = !root._flashOn
    }

    // Stop repeating timers on teardown.
    Component.onDestruction: {
        freshnessTimer.stop()
        lowSocFlashTimer.stop()
    }

    // Reusable label/value row used by the detail popover.
    component DetailRow: RowLayout {
        property string label: ""
        property string value: ""
        property color valueColor: Colors.textPrimary
        spacing: Config.spacingSmall
        Layout.fillWidth: true

        Text {
            text: label
            font.pixelSize: Config.fontSizeSmall
            color: Colors.textSecondary
            Layout.preferredWidth: 130
            Layout.alignment: Qt.AlignVCenter
        }
        Text {
            text: value
            font.pixelSize: Config.fontSizeSmall
            font.weight: Font.DemiBold
            color: valueColor
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignVCenter
            horizontalAlignment: Text.AlignRight
            elide: Text.ElideRight
        }
    }

    // ── Visual ──
    width: ScreenTools.defaultFontPixelWidth * 15
    height: ScreenTools.defaultFontPixelHeight * 2.0
    radius: height / 2
    color: Colors.surface
    border.color: Qt.rgba(root._textColor.r, root._textColor.g, root._textColor.b, 0.6)
    border.width: 1.5
    z: root.detailOpen ? 9999 : (QGroundControl.zOrderWidgets + 2)

    // Pulsing opacity while flashing at < 10 % SOC.
    opacity: root._flashOn ? 0.45 : 1.0
    Behavior on opacity { NumberAnimation { duration: 120 } }

    RowLayout {
        id: col
        anchors.centerIn: parent
        spacing: ScreenTools.defaultFontPixelWidth * 0.5

        Rectangle {
            Layout.preferredWidth: 12
            Layout.preferredHeight: 18
            radius: Config.radiusSmall
            color: Colors.transparent
            border.color: root._textColor
            border.width: 1.5
            visible: root._connected

            Rectangle {
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottomMargin: 2
                anchors.leftMargin: 1
                anchors.rightMargin: 1
                height: root._socKnown ? Math.max(2, parent.height * (root._soc / 100.0) - 2) : 3
                radius: 1
                color: root._textColor
            }
        }

        ColumnLayout {
            spacing: 0
            Layout.alignment: Qt.AlignVCenter

            Text {
                text: root._label
                font.pixelSize: ScreenTools.defaultFontPixelHeight * 1.1
                font.bold: true
                color: root._textColor
            }
            Text {
                visible: root._timeShown
                text: qsTr("Live")
                font.pointSize: ScreenTools.smallFontPointSize
                color: Colors.textSecondary
            }
        }
    }

    // Hover shows where the % comes from; a click does nothing (the Fly
    // view's "Flight time" button opens the battery detail).
    MouseArea {
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.NoButton

        ToolTip.visible: containsMouse && !root.detailOpen
        ToolTip.text: root._tooltip
        ToolTip.delay: 400
    }

    // ── Detail popover (lightweight; may coexist with FC/Events panels) ──
    Rectangle {
        id: detailBox
        visible: root.detailOpen
        x: 0
        y: root.height + ScreenTools.defaultFontPixelHeight * 0.35
        width: 280
        height: detailCol.implicitHeight + Config.spacingMedium * 2
        radius: Config.radiusLarge
        color: Colors.surface
        border.color: Colors.skywinAccent
        border.width: 1
        z: 1000
        clip: false

        ColumnLayout {
            id: detailCol
            anchors { left: parent.left; right: parent.right; top: parent.top }
            anchors.leftMargin: Config.spacingMedium
            anchors.rightMargin: Config.spacingMedium
            anchors.topMargin: Config.spacingMedium
            spacing: Config.spacingSmall

            RowLayout {
                Layout.fillWidth: true
                spacing: Config.spacingSmall

                Text {
                    text: qsTr("BATTERY DETAIL")
                    font.pixelSize: Config.fontSizeSmall
                    font.weight: Font.DemiBold
                    color: Colors.textSecondary
                    Layout.fillWidth: true
                }
                Item {
                    objectName: "batteryDetailPin"
                    implicitWidth: Config.fontSizeSmall
                    implicitHeight: Config.fontSizeSmall
                    Layout.alignment: Qt.AlignVCenter
                    // Pinned: only the ✕ closes the panel; unpinned: a click elsewhere does too.
                    QGCColoredImage {
                        anchors.fill: parent
                        source: "/InstrumentValueIcons/pin.svg"
                        sourceSize.height: height
                        fillMode: Image.PreserveAspectFit
                        color: root.detailPinned ? Colors.accentCyan : Colors.textSecondary
                        rotation: root.detailPinned ? 0 : 45
                    }
                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.detailPinned = !root.detailPinned
                    }
                }
                Text {
                    text: qsTr("\u2715")
                    font.pixelSize: Config.fontSizeSmall
                    color: Colors.textSecondary
                    Layout.alignment: Qt.AlignVCenter
                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.detailOpen = false
                    }
                }
            }

            // The charge and where it comes from: counted from the arm in
            // flight, the pack's resting voltage on the ground, the flight
            // controller when the estimate is not running.
            DetailRow { label: qsTr("Charge");
                        objectName: "chipCharge"
                        value: root._chargeUnknown ? qsTr("unknown (joined in flight)")
                               : root._soc < 0 ? "—" : root._soc + " % · " + root._socSource
                        valueColor: root._textColor }
            // Why RETURN NOW is on: the mission's own reason, else how far the
            // rest of the trip is short.
            Text {
                objectName: "chipReturnWhy"
                Layout.fillWidth: true
                visible: root._returnNow
                text: qsTr("Why: ") + (root._pl.returnNowWhy
                                       ? root._pl.returnNowWhy
                                       : root._pl.tripKnown
                                         ? qsTr("the rest of the trip is short by %1 Ah").arg(Number(root._pl.tripShortAh).toFixed(1))
                                         : qsTr("the charge is at the reserve"))
                wrapMode: Text.Wrap
                font.pixelSize: Config.fontSizeSmall
                font.weight: Font.DemiBold
                color: Colors.error
            }
            // Time and distance left: the motor-table estimate when the copter
            // is linked to one (cruise endurance before the arm), else the
            // estimate from the flight controller's current.
            DetailRow { label: qsTr("Left");
                        objectName: "chipLeft"
                        value: root._chargeUnknown ? "—"
                               : root._plActive && root._armed
                                 ? (root._pl.timeLeftMin >= 0
                                    ? "~" + Math.round(root._pl.timeLeftMin) + " min / " + root._km(root._pl.distLeftKm) : "—")
                               : root._plActive
                                 ? (root._pl.cruiseMin >= 0
                                    ? "~" + Math.round(root._pl.cruiseMin) + " min / " + root._km(root._pl.cruiseKm) + qsTr(" cruising") : "—")
                               : root._timeMin >= 0 ? "~" + Math.round(root._timeMin) + " min" : "—"
                        valueColor: Colors.textPrimary }
            // The rest of the flight: from the mission estimate while it runs
            // (the same source as RETURN NOW), else the trip to a target.
            DetailRow { label: root._ml.ready === true ? qsTr("Mission") : qsTr("Rest of the trip");
                        objectName: "chipRestOfTrip"
                        visible: root._plActive
                        value: root._ml.ready === true
                               ? (root._ml.returnNow ? qsTr("return now")
                                  : qsTr("lands %1 % (pess. %2 %)").arg(Math.round(root._ml.landLikelyPct))
                                                                  .arg(Math.round(root._ml.landPessimisticPct)))
                               : !root._plActive || !root._pl.tripKnown ? "—"
                               : root._returnNow ? "short by " + Number(root._pl.tripShortAh).toFixed(1) + " Ah"
                               : Number(root._pl.tripNeedAh).toFixed(1) + " of " + Number(root._pl.usableAh).toFixed(1) + " Ah"
                        valueColor: root._returnNow ? Colors.error : Colors.success }
            // What is in the pack, and what can be used above the reserve.
            DetailRow { label: qsTr("Charge left");
                        objectName: "chipChargeLeft"
                        value: root._chargeUnknown || root._remainingAh < 0 ? "—"
                               : root._remainingAh.toFixed(1) + " of " + root._capacityAh.toFixed(1) + " Ah · "
                                 + Math.max(0, root._usableAh).toFixed(1) + qsTr(" usable")
                        valueColor: Colors.textPrimary }
            // Used since the arm, from the estimate's start charge (the
            // resting voltage at the arm) and its charge now.
            DetailRow { label: qsTr("Used this flight");
                        objectName: "chipUsed"
                        visible: root._plActive && root._armed
                        value: root._usedAh >= 0
                               ? root._usedAh.toFixed(1) + " Ah · " + qsTr("started at %1 %").arg(Math.round(root._pl.startSocPct))
                               : "—"
                        valueColor: Colors.textPrimary }
            // The current the charge is counted from: the motor table's when
            // the GCS counts (the sensor reads 0 A), the sensor's otherwise.
            DetailRow { label: qsTr("Current");
                        objectName: "chipCurrent"
                        value: root._tableCurrentShown
                               ? Number(root._pl.tableCurrentA).toFixed(1) + qsTr(" A (motor table)")
                               : root._fresh ? root._iSmooth.toFixed(1) + qsTr(" A (sensor)") : "—"
                        valueColor: Colors.textPrimary }
            DetailRow { label: qsTr("Voltage");
                        objectName: "chipVoltage"
                        value: root._voltage <= 0.1 ? "—"
                               : root._voltage.toFixed(1) + " V"
                                 + (root._series > 0 ? " · " + (root._voltage / root._series).toFixed(2) + qsTr(" V/cell") : "")
                                 + (root._armed && root._plActive && root._pl.reserveVolts > 0
                                    ? qsTr(" · reserve ~%1 V").arg(Number(root._pl.reserveVolts).toFixed(1)) : "")
                        valueColor: Colors.textPrimary }
            // The pack the estimate uses. A new copter starts with a default
            // 6S 1P 5000 mAh LiPo: said plainly, since every number above
            // depends on it.
            DetailRow { label: qsTr("Pack");
                        objectName: "chipPack"
                        value: root._noPack ? qsTr("not entered: no estimate, the autopilot's charge is shown")
                               : root._packWaived ? qsTr("waived: no estimate, the autopilot's charge is shown")
                               : root._packIsDefault
                               ? qsTr("default 6S 1P 5 Ah: set it on the Vehicles page")
                               : root._packText
                        valueColor: root._noEstimate || root._packIsDefault ? Colors.warning : Colors.textPrimary }
            DetailRow { label: qsTr("Motor table");
                        objectName: "chipEstimateSource"
                        visible: root._plActive
                        value: !root._plActive ? ""
                               : root._pl.typeName
                                 + (root._pl.motorsBeyond > 0 ? qsTr(" (beyond table)") : "")
                                 + (root._pl.throttleSource === "overall throttle" ? qsTr(" (from the overall throttle)") : "")
                        valueColor: Colors.textPrimary }
            // Before the arm, without a motor table: the pre-flight estimate
            // from this aircraft's own past flights; until it has enough of
            // them, how many more it needs (no guessed number).
            Text {
                objectName: "chipPreflight"
                Layout.fillWidth: true
                visible: root._preEstShown && !root._plActive
                text: !visible ? ""
                      : root._preEst.flightTimeMin < 0 ? qsTr("Pre-flight time: %1").arg(root._preEst.sourceLabel)
                      : root._preEst.rangeKm < 0
                        ? qsTr("Pre-flight: ~%1 min, %2").arg(Math.round(root._preEst.flightTimeMin))
                              .arg(root._preEst.sourceLabel + (root._preEst.assumedFull ? qsTr(", assuming a full pack") : ""))
                        : qsTr("Pre-flight: ~%1 min / %2 km, %3").arg(Math.round(root._preEst.flightTimeMin))
                              .arg(root._preEst.rangeKm.toFixed(1))
                              .arg(root._preEst.sourceLabel + (root._preEst.assumedFull ? qsTr(", assuming a full pack") : ""))
                wrapMode: Text.Wrap
                font.pixelSize: Config.fontSizeSmall
                color: root._preEst && root._preEst.isCalibrated ? Colors.success : Colors.textSecondary
            }
            // The payload: what is still aboard, and how many were released
            // (seen on the release servo output, or the button below).
            DetailRow { label: qsTr("Payload");
                        objectName: "chipPayload"
                        visible: root._plActive && root._armed
                        value: !root._plActive ? ""
                               : (root._pl.payloadAboardKg > 0 ? Number(root._pl.payloadAboardKg).toFixed(1) + " kg aboard"
                                                                : qsTr("none aboard"))
                                 + (root._pl.payloadsReleased > 0
                                    ? qsTr(", %1 of %2 released").arg(root._pl.payloadsReleased).arg(root._pl.payloadCount) : "")
                        valueColor: Colors.textPrimary }
            Text {
                Layout.fillWidth: true
                visible: root._plActive && root._armed && !root._pl.dropOutputSet
                text: qsTr("No release servo output set (Preflight Settings): tap below when a payload is dropped")
                wrapMode: Text.Wrap
                font.pixelSize: Config.fontSizeSmall
                color: Colors.textSecondary
            }
            CustomButton {
                objectName: "chipPayloadDropped"
                Layout.fillWidth: true
                visible: root._plActive && root._armed && root._pl.payloadAboardKg > 0
                text: qsTr("Payload dropped")
                onClicked: if (root._profile) root._profile.payloadDroppedTap()
            }
        }
    }
}