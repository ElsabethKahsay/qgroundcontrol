# ============================================================================
# UAVPreflight Plugin - Qt6 CMake Build
# ============================================================================

message(STATUS "QGC: Adding UAVPreflight Plugin")

# ============================================================================
# Custom Android Package Template
# ============================================================================

if(ANDROID)
    set(CUSTOM_ANDROID_DIR "${CMAKE_SOURCE_DIR}/custom/android")
    if(EXISTS "${CUSTOM_ANDROID_DIR}")
        file(GLOB CUSTOM_ANDROID_FILES "${CUSTOM_ANDROID_DIR}/*")
        if(CUSTOM_ANDROID_FILES)
            message(STATUS "QGC: Custom Android package template found. Overlaying custom files...")
            set(DEFAULT_ANDROID_DIR "${CMAKE_SOURCE_DIR}/android")
            set(FINAL_ANDROID_DIR "${CMAKE_BINARY_DIR}/custom/android")
            file(COPY "${DEFAULT_ANDROID_DIR}/." DESTINATION "${FINAL_ANDROID_DIR}")
            execute_process(COMMAND ${CMAKE_COMMAND} -E copy_directory "${CUSTOM_ANDROID_DIR}" "${FINAL_ANDROID_DIR}")
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
                "${DEFAULT_ANDROID_DIR}/"
                "${CUSTOM_ANDROID_DIR}/"
            )
            set(QGC_ANDROID_PACKAGE_SOURCE_DIR "${FINAL_ANDROID_DIR}" CACHE PATH "Path to a custom Android package template" FORCE)
            message(STATUS "QGC: Android package template path set to: ${QGC_ANDROID_PACKAGE_SOURCE_DIR}")
        else()
            message(STATUS "QGC: Custom Android package template empty. Using default.")
        endif()
    else()
        message(STATUS "QGC: No custom Android package template found. Using default.")
    endif()
endif()

# ============================================================================
# Custom Resources and Import Paths
# ============================================================================

list(APPEND CUSTOM_RESOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/custom.qrc
)
set(QGC_RESOURCES ${QGC_RESOURCES} ${CUSTOM_RESOURCES} CACHE STRING "Paths to .qrc Resources" FORCE)

set(QML_IMPORT_PATH ${QML_IMPORT_PATH}
    "${CMAKE_CURRENT_SOURCE_DIR}/res"
    "${CMAKE_CURRENT_SOURCE_DIR}/qml"
    CACHE STRING "Extra qml import paths" FORCE
)


# ============================================================================
# Custom Plugin Sources (listed explicitly to avoid VerifyGlobs loop)
# ============================================================================

set(CUSTOM_SOURCE_REL
    src/PreflightPlugin.cpp
    src/PreflightPlugin.h
    src/adapters/TelemetryBridge.cpp
    src/adapters/TelemetryBridge.h
    src/controllers/BenchDisarm.cpp
    src/controllers/BenchDisarm.h
    src/controllers/ControlSurfaceTestController.cpp
    src/controllers/ControlSurfaceTestController.h
    src/controllers/HardwareTestController.cpp
    src/controllers/HardwareTestController.h
    src/controllers/HardwareTestProfile.cpp
    src/controllers/HardwareTestProfile.h
    src/controllers/RcFailsafeController.cpp
    src/controllers/RcFailsafeController.h
    src/core/AbstractCheck.cpp
    src/core/AbstractCheck.h
    src/core/AmbientTemperatureCheck.cpp
    src/core/AmbientTemperatureCheck.h
    src/core/ArmingGate.cpp
    src/core/ArmingGate.h
    src/core/AttitudeCheck.cpp
    src/core/AttitudeCheck.h
    src/core/BaroHealthCheck.cpp
    src/core/BaroHealthCheck.h
    src/core/BatteryFailsafeCheck.cpp
    src/core/BatteryFailsafeCheck.h
    src/core/BatteryFailsafeParamCheck.cpp
    src/core/BatteryFailsafeParamCheck.h
    src/core/BatteryVoltageCheck.cpp
    src/core/BatteryVoltageCheck.h
    src/core/ChecklistEngine.cpp
    src/core/ChecklistEngine.h
    src/core/ChecklistItemModel.cpp
    src/core/ChecklistItemModel.h
    src/core/EkfFailsafeCheck.cpp
    src/core/EkfFailsafeCheck.h
    src/core/EscFirmwareCheck.cpp
    src/core/EscFirmwareCheck.h
    src/core/EscResponsivenessCheck.cpp
    src/core/EscResponsivenessCheck.h
    src/core/GcsFailsafeCheck.cpp
    src/core/GcsFailsafeCheck.h
    src/core/GcsControlParamCheck.cpp
    src/core/GcsControlParamCheck.h
    src/core/GpsFixCheck.cpp
    src/core/GpsFixCheck.h
    src/core/HeartbeatCheck.cpp
    src/core/HeartbeatCheck.h
    src/core/HomePositionCheck.cpp
    src/core/HomePositionCheck.h
    src/core/ImuCalCheck.cpp
    src/core/ImuCalCheck.h
    src/core/ManualConfirmCheck.cpp
    src/core/ManualConfirmCheck.h
    src/core/MavlinkProtocolCheck.cpp
    src/core/MavlinkProtocolCheck.h
    src/core/MetarTemperatureCheck.cpp
    src/core/MetarTemperatureCheck.h
    src/core/MotorCountCheck.cpp
    src/core/MotorCountCheck.h
    src/core/MotorSpinCheck.cpp
    src/core/MotorSpinCheck.h
    src/core/ParameterWatchlist.h
    src/core/PowerModel.cpp
    src/core/PowerModel.h
    src/core/PreflightManager.cpp
    src/core/PreflightManager.h
    src/core/PreflightStateMachine.cpp
    src/core/PreflightStateMachine.h
    src/core/RadioFailsafeCheck.cpp
    src/core/RadioFailsafeCheck.h
    src/core/RcArmingSwitchCheck.cpp
    src/core/RcArmingSwitchCheck.h
    src/core/RcCalibrationCheck.cpp
    src/core/RcCalibrationCheck.h
    src/core/RcChannelCountCheck.cpp
    src/core/RcChannelCountCheck.h
    src/core/RcCheck.cpp
    src/core/RcCheck.h
    src/core/RcFailsafeCheck.cpp
    src/core/RcFailsafeCheck.h
    src/core/RcModeSwitchCheck.cpp
    src/core/RcModeSwitchCheck.h
    src/core/RcRssiCheck.cpp
    src/core/RcRssiCheck.h
    src/core/RcThrottleMinCheck.cpp
    src/core/RcThrottleMinCheck.h
    src/core/RcTrimCheck.cpp
    src/core/RcTrimCheck.h
    src/core/RtlAltParamCheck.cpp
    src/core/RtlAltParamCheck.h
    src/core/TafDeteriorationCheck.cpp
    src/core/TafDeteriorationCheck.h
    src/core/TelemetryDropRateCheck.cpp
    src/core/TelemetryDropRateCheck.h
    src/core/UavParameterManager.cpp
    src/core/UavParameterManager.h
    src/core/VehicleProfileManager.cpp
    src/core/VehicleProfileManager.h
    src/core/WeatherWindGustCheck.cpp
    src/core/WeatherWindGustCheck.h
    src/core/ZoneComplianceCheck.cpp
    src/core/ZoneComplianceCheck.h
    src/mission/WaypointMath.cpp
    src/mission/WaypointMath.h
    src/mission/WaypointMathHelper.cpp
    src/mission/WaypointMathHelper.h
    src/ui/PreflightChecklistFilterModel.cpp
    src/ui/PreflightChecklistFilterModel.h
    src/ui/PreflightChecklistModel.cpp
    src/ui/PreflightChecklistModel.h
    src/utils/AlertManager.cpp
    src/utils/AlertManager.h
    src/utils/AutopilotInfoDetector.cpp
    src/utils/AutopilotInfoDetector.h
    src/utils/Config.h
    src/utils/DatabaseManager.cpp
    src/utils/DatabaseManager.h
    src/utils/ExportHelper.cpp
    src/utils/ExportHelper.h
    src/utils/Hysteresis.h
    src/utils/MaintenanceTracker.cpp
    src/utils/MaintenanceTracker.h
    src/utils/PreflightSettingsManager.cpp
    src/utils/PreflightSettingsManager.h
    src/utils/TemplateManager.cpp
    src/utils/TemplateManager.h
    src/utils/WeatherProvider.cpp
    src/utils/WeatherProvider.h
    src/detection/DetectionReceiver.cpp
    src/detection/DetectionReceiver.h
    src/detection/VehicleRegistry.cpp
    src/detection/VehicleRegistry.h
    src/managers/FlightSession.cpp
    src/managers/FlightSession.h
    src/managers/OperatorManager.cpp
    src/managers/OperatorManager.h
    src/managers/TelemetryEventLogger.cpp
    src/managers/TelemetryEventLogger.h
    src/models/FlightHistoryModel.cpp
    src/models/FlightHistoryModel.h
    src/models/NoFlyZoneModel.cpp
    src/models/NoFlyZoneModel.h
    src/models/VehicleListModel.cpp
    src/models/VehicleListModel.h
)

set(CUSTOM_SOURCES "")
foreach(_src IN LISTS CUSTOM_SOURCE_REL)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_src}")
        list(APPEND CUSTOM_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/${_src}")
    else()
        message(WARNING "QGC: custom source listed but missing, skipping: ${_src}")
    endif()
endforeach()

set(CUSTOM_SOURCES ${CUSTOM_SOURCES} CACHE INTERNAL "" FORCE)

# ============================================================================
# Custom Build Configuration
# ============================================================================

set(CUSTOM_INCLUDE_DIRECTORIES
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/src/core
    ${CMAKE_CURRENT_SOURCE_DIR}/src/ui
    ${CMAKE_CURRENT_SOURCE_DIR}/src/utils
    ${CMAKE_CURRENT_SOURCE_DIR}/src/adapters
    ${CMAKE_CURRENT_SOURCE_DIR}/src/controllers
    ${CMAKE_CURRENT_SOURCE_DIR}/src/mission
    ${CMAKE_CURRENT_SOURCE_DIR}/src/detection
    ${CMAKE_CURRENT_SOURCE_DIR}/src/managers
    ${CMAKE_CURRENT_SOURCE_DIR}/src/models
    CACHE INTERNAL "" FORCE
)

set(CUSTOM_DEFINITIONS
    QGC_CUSTOM_BUILD
    CUSTOMHEADER="PreflightPlugin.h"
    CUSTOMCLASS=PreflightPlugin
    CACHE INTERNAL "" FORCE
)

set(CUSTOM_QT_COMPONENTS
    Core
    Sql
    CACHE INTERNAL "" FORCE
)

set(CUSTOM_LIBRARIES
    Qt6::Sql
    CACHE INTERNAL "" FORCE
)

# ============================================================================
# Custom Tests
# ============================================================================

if(QGC_BUILD_TESTING)
    file(GLOB_RECURSE _custom_test_src
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/*.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/*.h
    )
    # Uses MockLink, which only exists in debug builds
    list(APPEND _custom_test_src
        ${CMAKE_CURRENT_SOURCE_DIR}/src/core/LiveArmDriver.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/src/core/LiveArmDriver.h
    )
    if(_custom_test_src)
        list(APPEND CUSTOM_SOURCES ${_custom_test_src})
        set(CUSTOM_SOURCES ${CUSTOM_SOURCES} CACHE INTERNAL "" FORCE)
        message(STATUS "QGC: PreflightPlugin tests enabled (${_custom_test_src} source files)")
    endif()
    list(APPEND CUSTOM_INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR}/tests/mocks)
    set(CUSTOM_INCLUDE_DIRECTORIES ${CUSTOM_INCLUDE_DIRECTORIES} CACHE INTERNAL "" FORCE)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/tests)
endif()

message(STATUS "QGC: UAVPreflight plugin configured successfully")
