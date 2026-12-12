// Wi-Fi, MQTT, and Blynk task on Core 0
// Node 1 sends telemetry/alerts and gets commands; Node 2 gets telemetry/alerts, updates Blynk, and sends commands

#include "config.h"
#include "iot_network.h"

#include <string.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>

#if (NODE_ROLE == ROLE_MONITOR_NODE)
#include <BlynkSimpleEsp32.h>
#endif

#include "rtos_shared.h"

static WiFiClient wifiClient;
static PubSubClient mqttClient(wifiClient);

#if (NODE_ROLE == ROLE_MONITOR_NODE)
static bool blynkEnabled = false;

// Blynk V3 motor switch
BLYNK_WRITE(VPIN_MOTOR_SWITCH) {
    ControlCmd cmd = (param.asInt() == 1) ? CMD_START : CMD_STOP;
    if (cmdQueue != NULL) {
        xQueueSend(cmdQueue, &cmd, 0);
        Serial.printf("[BLYNK] V3 motor switch -> %s\n", (cmd == CMD_START) ? "START" : "STOP");
    }
}

// Blynk V4 fault reset
BLYNK_WRITE(VPIN_FAULT_RESET) {
    if (param.asInt() == 1 && cmdQueue != NULL) {
        ControlCmd cmd = CMD_RESET;
        xQueueSend(cmdQueue, &cmd, 0);
        Serial.println("[BLYNK] V4 fault reset pressed");
    }
}

// Push state to Blynk V0-V3
static void pushStateToBlynk(const SystemState &st) {
    if (!blynkEnabled || !Blynk.connected()) {
        return;
    }

    char statusLabel[40];
    if (st.condition == COND_CRITICAL || st.condition == COND_WARNING) {
        snprintf(statusLabel, sizeof(statusLabel), "%s (%s)",
                 conditionLabel(st.condition), st.faultReason);
    } else {
        snprintf(statusLabel, sizeof(statusLabel), "%s", conditionLabel(st.condition));
    }

    Blynk.virtualWrite(VPIN_CURRENT, st.currentAmps);
    Blynk.virtualWrite(VPIN_VIBRATION, st.vibrationG);
    Blynk.virtualWrite(VPIN_STATUS_TEXT, statusLabel);
    Blynk.virtualWrite(VPIN_MOTOR_SWITCH, (st.motorOn && !st.faultLatched) ? 1 : 0);
}
#endif

// Send cmd over MQTT
void sendRemoteCommand(ControlCmd cmd) {
    const char *payload = (cmd == CMD_RESET) ? "RESET" :
                          (cmd == CMD_START) ? "START" :
                          (cmd == CMD_STOP)  ? "STOP"  : "TOGGLE";

    if (mqttClient.connected()) {
        mqttClient.publish(TOPIC_COMMAND, payload);
        Serial.printf("[MQTT] Published remote command: %s\n", payload);
    }
}

// Handle incoming MQTT msgs
static void mqttCallback(char *topic, byte *payload, unsigned int length) {
    char buf[384];
    unsigned int len = (length < sizeof(buf) - 1) ? length : (sizeof(buf) - 1);
    memcpy(buf, payload, len);
    buf[len] = '\0';

    while (len > 0 && (buf[len - 1] == '\r' || buf[len - 1] == '\n' || buf[len - 1] == ' ')) {
        buf[--len] = '\0';
    }
    if (len == 0) {
        return;
    }

#if (NODE_ROLE == ROLE_SENSOR_NODE)
    // Node 1 cmd handler (plain or JSON)
    if (strcmp(topic, TOPIC_COMMAND) == 0) {
        ControlCmd cmd;
        if (parseCommand(buf, cmd)) {
            xQueueSend(cmdQueue, &cmd, 0);
            Serial.printf("[MQTT] Received command: %s\n", buf);
            return;
        }

        JsonDocument doc;
        if (deserializeJson(doc, buf) == DeserializationError::Ok) {
            const char *cmdStr = doc["cmd"] | doc["command"] | "";
            if (parseCommand(cmdStr, cmd)) {
                xQueueSend(cmdQueue, &cmd, 0);
                Serial.printf("[MQTT] Received JSON command: %s\n", cmdStr);
            }
        }
        return;
    }
#else
    // Node 2 telemetry/alert parser
    if (strcmp(topic, TOPIC_TELEMETRY) == 0 || strcmp(topic, TOPIC_ALERT) == 0) {
        JsonDocument doc;
        if (deserializeJson(doc, buf) != DeserializationError::Ok) {
            return;
        }

        SystemState incoming = {};
        incoming.currentAmps = doc["current_A"] | 0.0f;
        incoming.vibrationG = doc["vibration_g"] | 0.0f;
        incoming.ax = doc["accel"]["x"] | 0.0f;
        incoming.ay = doc["accel"]["y"] | 0.0f;
        incoming.az = doc["accel"]["z"] | 1.0f;
        incoming.tempC = doc["temp_C"] | 24.0f;
        incoming.motorOn = doc["motor_on"] | false;
        incoming.faultLatched = doc["fault_latched"] | false;

        const char *condStr = doc["condition"] | "IDLE";
        if (strcmp(condStr, "CRITICAL") == 0) {
            incoming.condition = COND_CRITICAL;
        } else if (strcmp(condStr, "WARNING") == 0) {
            incoming.condition = COND_WARNING;
        } else if (strcmp(condStr, "NORMAL") == 0) {
            incoming.condition = COND_NORMAL;
        } else {
            incoming.condition = COND_IDLE;
        }

        const char *reason = doc["fault_reason"] | "NONE";
        strncpy(incoming.faultReason, reason, sizeof(incoming.faultReason) - 1);
        incoming.faultReason[sizeof(incoming.faultReason) - 1] = '\0';
        incoming.updatedAt = millis();

        xQueueOverwrite(remoteStateQueue, &incoming);
        pushStateToBlynk(incoming);
    }
#endif
}

// Core 0 net loop
void mqttCommTask(void *) {
    WiFi.mode(WIFI_STA);
    WiFi.begin(WIFI_SSID, WIFI_PASS);

    mqttClient.setServer(MQTT_SERVER, MQTT_PORT);
    mqttClient.setBufferSize(512);
    mqttClient.setCallback(mqttCallback);

#if (NODE_ROLE == ROLE_MONITOR_NODE)
    if (strlen(BLYNK_AUTH_TOKEN) > 0) {
        blynkEnabled = true;
        Blynk.config(BLYNK_AUTH_TOKEN);
    }
    uint32_t lastBlynkRetry = 0;
#endif

    uint32_t lastWifiRetry = millis();
    uint32_t lastMqttRetry = 0;

    // Unique client ID from MAC
    char clientId[40];
    uint32_t macTail = (uint32_t)(ESP.getEfuseMac() & 0xFFFFFFULL);
    snprintf(clientId, sizeof(clientId), "ESP32-ICMS-%d-%06X", NODE_ROLE, macTail);

    while (true) {
        uint32_t now = millis();

        // Keep Wi-Fi up
        if (WiFi.status() == WL_CONNECTED) {
            if ((xEventGroupGetBits(sysEvents) & EVT_WIFI_UP) == 0) {
                xEventGroupSetBits(sysEvents, EVT_WIFI_UP);
                Serial.print("[WIFI] Connected, IP: ");
                Serial.println(WiFi.localIP());
            }
        } else {
            xEventGroupClearBits(sysEvents, EVT_WIFI_UP | EVT_MQTT_UP);
            if (now - lastWifiRetry >= 5000) {
                lastWifiRetry = now;
                Serial.println("[WIFI] Reconnecting...");
                WiFi.disconnect();
                WiFi.begin(WIFI_SSID, WIFI_PASS);
            }
            vTaskDelay(pdMS_TO_TICKS(200));
            continue;
        }

#if (NODE_ROLE == ROLE_MONITOR_NODE)
        if (blynkEnabled) {
            if (!Blynk.connected()) {
                if (now - lastBlynkRetry >= 5000) {
                    lastBlynkRetry = now;
                    Serial.println("[BLYNK] Connecting to Blynk Cloud...");
                    Blynk.connect(1500);
                }
            } else {
                Blynk.run();
            }
        }
#endif

        // Keep MQTT up + sub topics
        if (!mqttClient.connected()) {
            xEventGroupClearBits(sysEvents, EVT_MQTT_UP);
            if (now - lastMqttRetry >= 3000) {
                lastMqttRetry = now;
                Serial.printf("[MQTT] Connecting to %s as %s...\n", MQTT_SERVER, clientId);
                if (mqttClient.connect(clientId)) {
                    xEventGroupSetBits(sysEvents, EVT_MQTT_UP);
#if (NODE_ROLE == ROLE_SENSOR_NODE)
                    mqttClient.subscribe(TOPIC_COMMAND);
#else
                    mqttClient.subscribe(TOPIC_TELEMETRY);
                    mqttClient.subscribe(TOPIC_ALERT);
#endif
                    Serial.println("[MQTT] Connected and subscribed!");
                } else {
                    Serial.printf("[MQTT] Failed (rc=%d), retrying in 3s\n", mqttClient.state());
                }
            }
        } else {
            mqttClient.loop();

#if (NODE_ROLE == ROLE_SENSOR_NODE)
            // Send queued telemetry & free pkt
            TelemetryPacket *pkt = NULL;
            while (xQueueReceive(mqttQueue, &pkt, 0) == pdPASS) {
                if (pkt == NULL) {
                    continue;
                }

                JsonDocument doc;
                doc["node"] = "sensor_node_1";
                doc["current_A"] = serialized(String(pkt->state.currentAmps, 3));
                doc["vibration_g"] = serialized(String(pkt->state.vibrationG, 3));
                doc["temp_C"] = serialized(String(pkt->state.tempC, 1));
                doc["motor_on"] = pkt->state.motorOn && !pkt->state.faultLatched;
                doc["fault_latched"] = pkt->state.faultLatched;
                doc["condition"] = conditionLabel(pkt->state.condition);
                doc["fault_reason"] = pkt->state.faultReason;
                doc["uptime_ms"] = pkt->state.updatedAt;

                JsonObject accel = doc["accel"].to<JsonObject>();
                accel["x"] = serialized(String(pkt->state.ax, 2));
                accel["y"] = serialized(String(pkt->state.ay, 2));
                accel["z"] = serialized(String(pkt->state.az, 2));

                char jsonOut[384];
                serializeJson(doc, jsonOut, sizeof(jsonOut));

                // Retain alert on fault, clear on reset
                static bool hadRetainedAlert = false;
                mqttClient.publish(TOPIC_TELEMETRY, jsonOut);
                if (pkt->urgentAlert) {
                    mqttClient.publish(TOPIC_ALERT, jsonOut, true);
                    hadRetainedAlert = true;
                } else if (hadRetainedAlert && !pkt->state.faultLatched) {
                    mqttClient.publish(TOPIC_ALERT, "", true);
                    hadRetainedAlert = false;
                }

                vPortFree(pkt);
            }
#endif
        }

        vTaskDelay(pdMS_TO_TICKS(50));
    }
}