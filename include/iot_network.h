#ifndef IOT_NETWORK_H
#define IOT_NETWORK_H

#include <Arduino.h>
#include "types.h"

// Network communication module running on Core 0 to handle Wi-Fi connection,
// MQTT telemetry/command messaging between the two ESP32s, and Blynk sync.

void sendRemoteCommand(ControlCmd cmd);
void mqttCommTask(void *pvParameters);

#endif