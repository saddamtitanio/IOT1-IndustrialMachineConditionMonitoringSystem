#ifndef SENSOR_MANAGER_H
#define SENSOR_MANAGER_H

#include <Arduino.h>

// Sensor initialization and periodic FreeRTOS tasks for
// motor current (ACS712) and 3-axis vibration (MPU6050). ESP32 #1 only.

void initSensors();
void currentSensorTask(void *pvParameters);
void vibrationSensorTask(void *pvParameters);

#endif