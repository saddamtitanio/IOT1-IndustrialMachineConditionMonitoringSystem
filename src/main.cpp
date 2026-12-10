// This is where the system is initialized, including Serial communication,
// FreeRTOS resources, I2C, sensors and other hardware. It also creates
// the tasks and assigns them to the ESP32 cores.

#include <Arduino.h>
#include <Wire.h>

#include "config.h"
#include "rtos_shared.h"
#include "sensor_manager.h"
#include "condition_monitor.h"
#include "actuator_display.h"
#include "iot_network.h"

void setup() {
    Serial.begin(115200);
    delay(200);

    Serial.println("\n--- Industrial Machine Condition Monitoring System ---");
#if (NODE_ROLE == ROLE_SENSOR_NODE)
    Serial.println("Mode: ESP32 #1 (Sensor & Motor Node)");
#else
    Serial.println("Mode: ESP32 #2 (Remote Monitor & Alert Node)");
#endif

    // Create the FreeRTOS resources needed for communication between tasks.
    // If any of them fail to initialise, the system will stop here.
    if (!initRtosResources()) {
        Serial.println("[ERROR] Failed to allocate FreeRTOS resources!");
        while (true) {
            delay(1000);
        }
    }

    // Set up I2C communication at 100 kHz to keep communication stable.
    Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
    Wire.setClock(100000);

    initActuatorsAndLcd();
    initSensors();

    // These tasks run on Core 1 and handle the main system operations,
    // including condition monitoring, motor control and sensor readings.
    xTaskCreatePinnedToCore(conditionProcessorTask, "CondProc", 4096, NULL, PRIO_SAFETY_PROC, NULL, 1);
    xTaskCreatePinnedToCore(actuatorAlertTask, "ActAlert", 3072, NULL, PRIO_ACTUATORS, &actuatorTaskHandle, 1);

#if (NODE_ROLE == ROLE_SENSOR_NODE)
    // ESP32 #1 reads the current and vibration sensors.
    xTaskCreatePinnedToCore(currentSensorTask, "CurrSens", 3072, NULL, PRIO_SENSORS, NULL, 1);
    xTaskCreatePinnedToCore(vibrationSensorTask, "VibSens", 4096, NULL, PRIO_SENSORS, NULL, 1);
#else
    // ESP32 #2 updates the LCD with the latest monitoring information.
    xTaskCreatePinnedToCore(lcdDisplayTask, "LcdDisp", 3072, NULL, PRIO_DISPLAY, NULL, 1);
#endif

    // Network communication runs on Core 0 to keep it separate from
    // the main control tasks running on Core 1.
    xTaskCreatePinnedToCore(mqttCommTask, "MqttComm", 6144, NULL, PRIO_NETWORK, NULL, 0);

    Serial.println("[RTOS] Tasks started. Type HELP in Serial Monitor for commands.");
}

void loop() {
    // The Arduino loop is not needed because the system uses FreeRTOS tasks.
    vTaskDelete(NULL);
}
