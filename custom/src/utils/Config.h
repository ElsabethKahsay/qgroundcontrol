#pragma once

#include <cstdint>

// ============================================================================
// Config.h — Central constants for the Skywin GCS preflight plugin.
// Grouped by subsystem. These are compile-time defaults; some are overridden
// at runtime by vehicle-specific configuration loaded from the database.
// ============================================================================

// ── Servo / PWM ─────────────────────────────────────────────────────────────
// Servo output limits and PWM signal ranges. Used by hardware test controllers
// and motor output validation.
constexpr int kServoMinInstance = 1;
constexpr int kServoMaxInstance = 16;
constexpr int kServoDefaultMinPwm = 1000;
constexpr int kServoDefaultMaxPwm = 2000;

// ── Maintenance ──────────────────────────────────────────────────────────────
// Percentage thresholds for maintenance warnings vs. critical alerts.
constexpr int kMaintWarningPercent  = 80;
constexpr int kMaintCriticalPercent = 100;

// ── Arming Gate ──────────────────────────────────────────────────────────────
// Command code for arm/disarm and periodic gate evaluation interval.
constexpr uint16_t kMavCmdArmDisarm    = 400;
constexpr int kArmingGateEvalMs        = 500;
constexpr int kTelemetryStalenessSec   = 10;
// Window during which an operator force-arm stays open before the gate re-closes
// and re-evaluates checks. Keeps force-arm an emergency bypass, not a permanent
// mode change. Re-gated on expiry AND on disarm.
constexpr int kForceArmOverrideSec     = 60;
// ALLOW_WITH_ACK unused-acknowledgment expiry window (seconds). Acknowledging in
// ArmGateDialog is a TWO-STEP operator flow: the dialog closes on acknowledgment,
// then the operator clicks Arm in the toolbar/status UI, which is what actually
// calls TelemetryBridge::arm(). The window must comfortably cover that gap plus
// human reaction time, otherwise a legitimate acknowledged arm is denied as if
// the acknowledgment had been unused. 15s is a deliberate operational choice,
// not a test-fitting value; tests override it via ArmingGate::setAckExpiryMs().
constexpr int kAckExpirySec             = 15;

// ── Telemetry polling ────────────────────────────────────────────────────────
// Interval for the telemetry update timer that polls vehicle state.
constexpr int kTelemetryUpdateMs = 200;

// ── Parameter loading ────────────────────────────────────────────────────────
// Timeout before parameter manager enters fallback mode.
constexpr int kParamLoadTimeoutMs = 10000;

// ── Check staleness ──────────────────────────────────────────────────────────
// Default timeout before a non-passed check is marked stale.
constexpr int kDefaultStaleTimeoutMs = 5000;

// ── ArduPilot force-arm / force-disarm magic ─────────────────────────────────
// MAV_CMD_COMPONENT_ARM_DISARM param2 values (ArduPilot AP_Arming):
// 2989 forces an ARM past the pre-arm checks; 21196 forces a DISARM (even in
// flight). Bench tests never send 21196: they use BenchDisarm's plain disarm.
constexpr float kForceArmParam2    = 2989.0f;
constexpr float kForceDisarmParam2 = 21196.0f;

// ── Post-flight checklist (parked for Phase 1) ───────────────────────────────
// false: on disarm every preflight check resets to Pending and the gate closes
// (PreflightManager::resetForNextFlight); the post-flight checklist, its pages
// and DB columns stay in the code but are not wired. true restores the
// post-flight flow.
constexpr bool kPostFlightEnabled = false;

// ── Force-arm ground-safety precondition ─────────────────────────────────────
// TelemetryBridge::forceArm() refuses to force-arm when the vehicle is not on
// the ground: any ground speed above this threshold (m/s) means the vehicle is
// moving and force-arming airborne must never be permitted.
constexpr float kForceArmMaxGroundSpeedMs = 1.0f;

// ── Geodesic ─────────────────────────────────────────────────────────────────
// Mean Earth radius in meters for Haversine distance calculations.
constexpr double kEarthRadiusM = 6371000.0;

// ── Filesystem / paths ───────────────────────────────────────────────────────
// On-disk layout under the standard QStandardPaths writable locations.
// Single source of truth for the export and weather-cache subdirectories.
constexpr const char *kExportSubdirName      = "UAVPreflightReports";
constexpr const char *kWeatherCacheSubdirName = "weather";
constexpr int kWeatherCacheMaxBytes = 50 * 1024 * 1024; // 50 MB
