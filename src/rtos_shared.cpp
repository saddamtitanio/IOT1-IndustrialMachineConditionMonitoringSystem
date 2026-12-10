// Creates and manages the shared FreeRTOS primitives (queues, mutexes, binary
// semaphore, event group, and 1 Hz software timer), along with shared state
// accessors, command string parsing, and idle power-saving logic.

#include "rtos_shared.h"

#include <WiFi.h>
#include <esp_bt.h>
#include <string.h>

QueueHandle_t sensorQueue = NULL;
QueueHandle_t cmdQueue = NULL;
QueueHandle_t mqttQueue = NULL;
#if (NODE_ROLE == ROLE_MONITOR_NODE)
QueueHandle_t remoteStateQueue = NULL;
#endif

SemaphoreHandle_t i2cMutex = NULL;
SemaphoreHandle_t stateMutex = NULL;
SemaphoreHandle_t btnSemaphore = NULL;
EventGroupHandle_t sysEvents = NULL;
TimerHandle_t heartbeatTimer = NULL;
TaskHandle_t actuatorTaskHandle = NULL;

// Shared snapshot protected by stateMutex so UI and actuator tasks always read consistent values
static SystemState sharedState = {
    0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 24.0f,
    true, false, COND_NORMAL, "NONE", 0
};

// Runs every 1000 ms on the FreeRTOS timer daemon. We only set an event bit here
// so heavy Serial and MQTT work happens inside the regular tasks instead.
static void heartbeatTimerCallback(TimerHandle_t xTimer) {
    uint32_t timerId = (uint32_t)pvTimerGetTimerID(xTimer);
    if (timerId == 1 && sysEvents != NULL) {
        xEventGroupSetBits(sysEvents, EVT_HEARTBEAT_DUE);
    }
}

bool initRtosResources() {
    // Turn off the Bluetooth radio at boot since we only use Wi-Fi
    btStop();

    sensorQueue = xQueueCreate(16, sizeof(SensorReading));
    cmdQueue = xQueueCreate(8, sizeof(ControlCmd));
    mqttQueue = xQueueCreate(6, sizeof(TelemetryPacket *));

#if (NODE_ROLE == ROLE_MONITOR_NODE)
    // Single-slot queue overwritten with the newest MQTT state from ESP32 #1
    remoteStateQueue = xQueueCreate(1, sizeof(SystemState));
    if (remoteStateQueue == NULL) {
        return false;
    }
#endif

    i2cMutex = xSemaphoreCreateMutex();
    stateMutex = xSemaphoreCreateMutex();
    btnSemaphore = xSemaphoreCreateBinary();
    sysEvents = xEventGroupCreate();

    heartbeatTimer = xTimerCreate(
        "HeartbeatTimer",
        pdMS_TO_TICKS(HEARTBEAT_PERIOD_MS),
        pdTRUE,
        (void *)1,
        heartbeatTimerCallback
    );

    if (sensorQueue == NULL || cmdQueue == NULL || mqttQueue == NULL ||
        i2cMutex == NULL || stateMutex == NULL || btnSemaphore == NULL ||
        sysEvents == NULL || heartbeatTimer == NULL) {
        return false;
    }

    xTimerStart(heartbeatTimer, 0);
    return true;
}

// Safely copies the latest system state out for display or actuator updates
void readSystemState(SystemState &dest) {
    if (xSemaphoreTake(stateMutex, pdMS_TO_TICKS(20)) == pdTRUE) {
        dest = sharedState;
        xSemaphoreGive(stateMutex);
    }
}

// Updates the shared system state under mutex protection
void writeSystemState(const SystemState &src) {
    if (xSemaphoreTake(stateMutex, pdMS_TO_TICKS(20)) == pdTRUE) {
        sharedState = src;
        xSemaphoreGive(stateMutex);
    }
}

// Maps plain-text command strings from Serial or MQTT into our ControlCmd enum
bool parseCommand(const char *str, ControlCmd &outCmd) {
    if (str == NULL || str[0] == '\0') {
        return false;
    }
    if (strcasecmp(str, "START") == 0 || strcasecmp(str, "ON") == 0) {
        outCmd = CMD_START;
        return true;
    }
    if (strcasecmp(str, "STOP") == 0 || strcasecmp(str, "OFF") == 0) {
        outCmd = CMD_STOP;
        return true;
    }
    if (strcasecmp(str, "RESET") == 0 || strcasecmp(str, "CLEAR") == 0) {
        outCmd = CMD_RESET;
        return true;
    }
    if (strcasecmp(str, "TOGGLE") == 0) {
        outCmd = CMD_TOGGLE;
        return true;
    }
    return false;
}

// Enables Wi-Fi modem sleep and drops CPU frequency to 80 MHz when the motor is stopped,
// then restores 240 MHz once the motor runs again.
void setPowerSaveMode(bool idleMode) {
    static bool currentIdleMode = false;
    if (idleMode == currentIdleMode) {
        return;
    }
    currentIdleMode = idleMode;

    if (idleMode) {
        WiFi.setSleep(true);
        setCpuFrequencyMhz(80);
        Serial.println("[POWER] Motor idle -> Modem Sleep enabled (Wi-Fi PS ON, CPU 80 MHz)");
    } else {
        setCpuFrequencyMhz(240);
        WiFi.setSleep(false);
        Serial.println("[POWER] Motor active -> Full performance restored (CPU 240 MHz)");
    }
}
