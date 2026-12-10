#ifndef TYPES_H
#define TYPES_H

#include <Arduino.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"

// Shared enums, data structures, and event flags passed between FreeRTOS tasks.

// Overall operating state of the monitored motor
enum MachineCondition : uint8_t {
    COND_IDLE = 0,
    COND_NORMAL,
    COND_WARNING,
    COND_CRITICAL
};

// Identifies which sensor task produced a reading in sensorQueue
enum SensorSource : uint8_t {
    SRC_CURRENT = 0,
    SRC_VIBRATION
};

// Single sensor sample sent from the current or vibration task to the condition processor
struct SensorReading {
    SensorSource source;
    float value;
    float ax;
    float ay;
    float az;
    float tempC;
    uint32_t timestamp;
};

// Motor control commands triggered from the button, Serial Monitor, MQTT, or Blynk
enum ControlCmd : uint8_t {
    CMD_START = 0,
    CMD_STOP,
    CMD_RESET,
    CMD_TOGGLE
};

// Snapshot of the latest motor measurements and fault status
struct SystemState {
    float currentAmps;
    float vibrationG;
    float ax;
    float ay;
    float az;
    float tempC;
    bool motorOn;
    bool faultLatched;
    MachineCondition condition;
    char faultReason[24];
    uint32_t updatedAt;
};

// Dynamically allocated packet passed by pointer through mqttQueue
struct TelemetryPacket {
    SystemState state;
    bool urgentAlert;
};

// Event group bit definitions used to coordinate status across tasks
#define EVT_WIFI_UP       (1 << 0)
#define EVT_MQTT_UP       (1 << 1)
#define EVT_MOTOR_ON      (1 << 2)
#define EVT_WARN_STATE    (1 << 3)
#define EVT_CRIT_STATE    (1 << 4)
#define EVT_HEARTBEAT_DUE (1 << 5)

// Converts the condition enum into a readable string for Serial, LCD, and JSON output
inline const char *conditionLabel(MachineCondition cond) {
    switch (cond) {
        case COND_IDLE:
            return "IDLE";
        case COND_NORMAL:
            return "NORMAL";
        case COND_WARNING:
            return "WARNING";
        case COND_CRITICAL:
            return "CRITICAL";
        default:
            return "UNKNOWN";
    }
}

#endif
