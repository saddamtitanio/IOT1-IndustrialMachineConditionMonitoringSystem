// Runs the highest-priority safety and condition-monitoring task on Core 1.
// On ESP32 #1 (sensor_node), it collects current and vibration samples, checks
// warning/critical thresholds, cuts motor power when a fault latches, and queues
// telemetry packets. On ESP32 #2 (monitor_node), it forwards operator commands
// over MQTT and applies incoming state updates from ESP32 #1.

#include "condition_monitor.h"

#include <string.h>

#include "config.h"
#include "rtos_shared.h"
#include "actuator_display.h"
#include "iot_network.h"

// Reads commands typed into the USB Serial Monitor for quick testing and debugging
static void checkSerialCommands(bool &forcePrint) {
    if (Serial.available() <= 0) {
        return;
    }

    String input = Serial.readStringUntil('\n');
    input.trim();
    if (input.length() == 0) {
        return;
    }

    if (input.equalsIgnoreCase("HELP")) {
        Serial.println("[CLI] Available commands: START, STOP, RESET, TOGGLE, STATUS");
    } else if (input.equalsIgnoreCase("STATUS")) {
        forcePrint = true;
    } else {
        ControlCmd cmd;
        if (parseCommand(input.c_str(), cmd)) {
            xQueueSend(cmdQueue, &cmd, 0);
        }
    }
}

// Updates the shared event bits so other tasks can check motor and alarm states quickly
static void syncConditionEvents(bool motorRunning, MachineCondition cond) {
    EventBits_t toSet = 0;
    EventBits_t toClear = EVT_MOTOR_ON | EVT_WARN_STATE | EVT_CRIT_STATE;

    if (motorRunning) {
        toSet |= EVT_MOTOR_ON;
    }
    if (cond == COND_WARNING) {
        toSet |= EVT_WARN_STATE;
    }
    if (cond == COND_CRITICAL) {
        toSet |= EVT_CRIT_STATE;
    }

    xEventGroupClearBits(sysEvents, toClear);
    if (toSet != 0) {
        xEventGroupSetBits(sysEvents, toSet);
    }
}

#if (NODE_ROLE == ROLE_SENSOR_NODE)
// Allocates a TelemetryPacket on the FreeRTOS heap and sends its pointer to mqttQueue.
// If the queue is full during an urgent fault trip, the oldest packet is freed to make room.
static void enqueueTelemetryPointer(const SystemState &snap, bool urgent) {
    TelemetryPacket *pkt = (TelemetryPacket *)pvPortMalloc(sizeof(TelemetryPacket));
    if (pkt == NULL) {
        Serial.println("[ERROR] pvPortMalloc failed - heap exhausted!");
        return;
    }

    pkt->state = snap;
    pkt->urgentAlert = urgent;

    if (xQueueSend(mqttQueue, &pkt, 0) != pdPASS) {
        if (urgent) {
            TelemetryPacket *oldest = NULL;
            if (xQueueReceive(mqttQueue, &oldest, 0) == pdPASS && oldest != NULL) {
                vPortFree(oldest);
            }
            if (xQueueSend(mqttQueue, &pkt, 0) != pdPASS) {
                vPortFree(pkt);
            }
        } else {
            vPortFree(pkt);
        }
    }
}

// Clears a latched fault and prepares the motor to start running again
static void resetFaultState(bool &faultLatched, bool &motorOn, uint8_t &critCount, char *reason, size_t reasonSize) {
    faultLatched = false;
    motorOn = true;
    critCount = 0;
    strncpy(reason, "NONE", reasonSize);
}
#endif

void conditionProcessorTask(void *) {
#if (NODE_ROLE == ROLE_SENSOR_NODE)
    float currAmps = 0.0f;
    float vibG = 0.0f;
    float ax = 0.0f;
    float ay = 0.0f;
    float az = 1.0f;
    float tempC = 24.0f;

    bool motorOn = true;
    bool faultLatched = false;
    MachineCondition cond = COND_NORMAL;
    char reason[24] = "NONE";
    uint8_t critCount = 0;
#endif

    xEventGroupSetBits(sysEvents, EVT_MOTOR_ON);
    setMotorDriver(true);

    while (true) {
        bool forcePrint = false;
        checkSerialCommands(forcePrint);

#if (NODE_ROLE == ROLE_SENSOR_NODE)
        bool stateChanged = false;
        bool urgentTrip = false;

        // Handle any pending START, STOP, RESET, or button TOGGLE commands
        ControlCmd cmd;
        while (xQueueReceive(cmdQueue, &cmd, 0) == pdPASS) {
            if (cmd == CMD_RESET) {
                resetFaultState(faultLatched, motorOn, critCount, reason, sizeof(reason));
                stateChanged = true;
                Serial.println("[SAFETY] Fault cleared -> Motor restarted");
            } else if (cmd == CMD_START) {
                if (!faultLatched) {
                    motorOn = true;
                    stateChanged = true;
                    Serial.println("[CTRL] Motor started");
                } else {
                    Serial.println("[SAFETY] Fault is latched! Use RESET first.");
                }
            } else if (cmd == CMD_STOP) {
                motorOn = false;
                critCount = 0;
                stateChanged = true;
                Serial.println("[CTRL] Motor stopped");
            } else if (cmd == CMD_TOGGLE) {
                if (faultLatched) {
                    resetFaultState(faultLatched, motorOn, critCount, reason, sizeof(reason));
                    Serial.println("[SAFETY] Button reset fault -> Motor restarted");
                } else {
                    motorOn = !motorOn;
                    critCount = 0;
                    Serial.printf("[CTRL] Motor -> %s\n", motorOn ? "RUN" : "STOP");
                }
                stateChanged = true;
            }
        }

        // Drain all available sensor readings from the queue
        SensorReading reading;
        if (xQueueReceive(sensorQueue, &reading, pdMS_TO_TICKS(25)) == pdPASS) {
            do {
                if (reading.source == SRC_CURRENT) {
                    currAmps = reading.value;
                } else if (reading.source == SRC_VIBRATION) {
                    vibG = reading.value;
                    ax = reading.ax;
                    ay = reading.ay;
                    az = reading.az;
                    tempC = reading.tempC;
                }
            } while (xQueueReceive(sensorQueue, &reading, 0) == pdPASS);
        }

        MachineCondition prevCond = cond;

        // State machine: require CRIT_SAMPLE_COUNT consecutive critical readings before
        // tripping the motor so brief startup inrush spikes do not cause false shutdowns.
        if (faultLatched) {
            cond = COND_CRITICAL;
            motorOn = false;
        } else if (!motorOn) {
            cond = COND_IDLE;
            strncpy(reason, "NONE", sizeof(reason));
        } else {
            bool critCurr = currAmps >= CURRENT_CRIT_THRES;
            bool critVib = vibG >= VIB_CRIT_THRES;
            bool warnCurr = currAmps >= CURRENT_WARN_THRES;
            bool warnVib = vibG >= VIB_WARN_THRES;

            if (critCurr || critVib) {
                critCount++;
                if (critCount >= CRIT_SAMPLE_COUNT) {
                    faultLatched = true;
                    motorOn = false;
                    setMotorDriver(false);
                    cond = COND_CRITICAL;
                    urgentTrip = true;

                    if (critCurr && critVib) {
                        strncpy(reason, "CURR+VIB FAULT", sizeof(reason));
                    } else if (critCurr) {
                        strncpy(reason, "OVERCURRENT", sizeof(reason));
                    } else {
                        strncpy(reason, "HIGH VIBRATION", sizeof(reason));
                    }
                    Serial.printf("[TRIP] %s! I=%.2fA, Vib=%.2fg -> Motor shut off\n",
                                  reason, currAmps, vibG);
                } else {
                    cond = COND_WARNING;
                }
            } else {
                critCount = 0;
                if (warnCurr || warnVib) {
                    cond = COND_WARNING;
                    if (warnCurr && warnVib) {
                        strncpy(reason, "WARN:CURR+VIB", sizeof(reason));
                    } else if (warnCurr) {
                        strncpy(reason, "WARN:HIGH CURR", sizeof(reason));
                    } else {
                        strncpy(reason, "WARN:VIBRATION", sizeof(reason));
                    }
                } else {
                    cond = COND_NORMAL;
                    strncpy(reason, "NONE", sizeof(reason));
                }
            }
        }

        if (cond != prevCond) {
            stateChanged = true;
        }

        bool motorRunning = motorOn && !faultLatched;
        setMotorDriver(motorRunning);
        setPowerSaveMode(cond == COND_IDLE);
        syncConditionEvents(motorRunning, cond);

        SystemState snap = {
            currAmps, vibG, ax, ay, az, tempC,
            motorOn, faultLatched, cond, "NONE", millis()
        };
        strncpy(snap.faultReason, reason, sizeof(snap.faultReason) - 1);
        snap.faultReason[sizeof(snap.faultReason) - 1] = '\0';
        writeSystemState(snap);

        // Wake the actuator task right away if the condition changed
        if (stateChanged && actuatorTaskHandle != NULL) {
            xTaskNotifyGive(actuatorTaskHandle);
        }

        EventBits_t cleared = xEventGroupClearBits(sysEvents, EVT_HEARTBEAT_DUE);
        bool timerTick = (cleared & EVT_HEARTBEAT_DUE) != 0;

        if (urgentTrip || stateChanged || timerTick) {
            enqueueTelemetryPointer(snap, urgentTrip);
        }

        if (timerTick || forcePrint) {
            EventBits_t netFlags = xEventGroupGetBits(sysEvents);
            const char *netState = (netFlags & EVT_MQTT_UP) ? "MQTT_OK" :
                                   (netFlags & EVT_WIFI_UP) ? "WIFI_ONLY" : "OFFLINE";
            const char *motorLabel = snap.motorOn ? "RUN " : (snap.faultLatched ? "TRIP" : "STOP");

            Serial.printf(
                "[ICMS] I=%4.2fA | Vib=%4.2fg (X:%+.2f Y:%+.2f Z:%+.2f) | T=%4.1fC | Motor=%s | Cond=%-8s | %s\n",
                snap.currentAmps, snap.vibrationG,
                snap.ax, snap.ay, snap.az, snap.tempC,
                motorLabel, conditionLabel(snap.condition), netState
            );
        }
#else
        // On ESP32 #2, local button or Blynk commands are forwarded to ESP32 #1 over MQTT
        ControlCmd cmd;
        while (xQueueReceive(cmdQueue, &cmd, 0) == pdPASS) {
            sendRemoteCommand(cmd);
        }

        // Apply incoming telemetry updates received from ESP32 #1
        SystemState remote;
        if (xQueueReceive(remoteStateQueue, &remote, pdMS_TO_TICKS(50)) == pdPASS) {
            writeSystemState(remote);
            setPowerSaveMode(remote.condition == COND_IDLE);
            syncConditionEvents(remote.motorOn && !remote.faultLatched, remote.condition);

            if (actuatorTaskHandle != NULL) {
                xTaskNotifyGive(actuatorTaskHandle);
            }

            const char *motorLabel = remote.motorOn ? "RUN" : (remote.faultLatched ? "TRIP" : "STOP");
            Serial.printf("[MONITOR] I=%4.2fA | Vib=%4.2fg | Motor=%s | Cond=%s (%s)\n",
                          remote.currentAmps, remote.vibrationG,
                          motorLabel, conditionLabel(remote.condition), remote.faultReason);
        } else if (forcePrint) {
            SystemState cur = {};
            readSystemState(cur);
            const char *motorLabel = cur.motorOn ? "RUN" : (cur.faultLatched ? "TRIP" : "STOP");
            Serial.printf("[MONITOR] I=%4.2fA | Vib=%4.2fg | Motor=%s | Cond=%s (%s)\n",
                          cur.currentAmps, cur.vibrationG,
                          motorLabel, conditionLabel(cur.condition), cur.faultReason);
        }
#endif
    }
}
