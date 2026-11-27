// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 UAV Preflight Contributors
// File: src/HardwareTestProfile.cpp
// Description: Hardware test profile validation and JSON template loading.

#include "HardwareTestProfile.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include "Config.h"

/// Validates the profile by checking that:
///   - At least one step exists
///   - All PWM values are within the valid servo range (kServoDefaultMinPwm – kServoDefaultMaxPwm)
///   - For motor steps: throttlePct is 0–100 (if specified), motorInstance is 0–8
///   - For servo steps: servoInstance is within kServoMinInstance – kServoMaxInstance
///   - expectedMin ≤ expectedMax for all steps
///   - durationMs > 0 and settleMs ≥ 0
bool HardwareTestProfile::isValid() const
{
    if (steps.isEmpty()) {
        return false;
    }

    for (const TestStep &step : steps) {
        const bool isMotor = step.testType == QStringLiteral("motor");
        if (isMotor && step.throttlePct >= 0) {
            if (step.throttlePct < 0 || step.throttlePct > 100) {
                return false;
            }
        } else {
            if (step.targetPwm < kServoDefaultMinPwm || step.targetPwm > kServoDefaultMaxPwm) {
                return false;
            }
        }
        if (step.expectedMin < kServoDefaultMinPwm || step.expectedMin > kServoDefaultMaxPwm) {
            return false;
        }
        if (step.expectedMax < kServoDefaultMinPwm || step.expectedMax > kServoDefaultMaxPwm) {
            return false;
        }
        if (step.expectedMin > step.expectedMax) {
            return false;
        }
        // For motor_test, validate motorInstance (0-8, where 0=all)
        // For servo_test, validate servoInstance (1-16)
        if (isMotor) {
            if (step.motorInstance < 0 || step.motorInstance > 8) {
                return false;
            }
            // If motorInstance is 0 (all motors), we don't need a specific servoInstance
            if (step.motorInstance > 0 && (step.servoInstance < kServoMinInstance || step.servoInstance > kServoMaxInstance)) {
                return false;
            }
        } else { // servo_test
            if (step.servoInstance < kServoMinInstance || step.servoInstance > kServoMaxInstance) {
                return false;
            }
        }
        if (step.durationMs <= 0 || step.settleMs < 0) {
            return false;
        }
    }

    return true;
}
