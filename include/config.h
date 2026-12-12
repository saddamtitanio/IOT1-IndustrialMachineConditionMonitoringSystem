#ifndef CONFIG_H
#define CONFIG_H

#include <Arduino.h>

// Central configuration file for pins, sensor constants, safety thresholds,
// network credentials, and FreeRTOS task settings shared by both ESP32 boards.

// Load private Wi-Fi and Blynk credentials locally if include/secrets.h exists
#if __has_include("secrets.h")
#include "secrets.h"
#endif

// Blynk template configuration (leave BLYNK_AUTH_TOKEN empty if running MQTT only)
#ifndef BLYNK_TEMPLATE_ID
#define BLYNK_TEMPLATE_ID "TMPL000000000"
#endif
#ifndef BLYNK_TEMPLATE_NAME
#define BLYNK_TEMPLATE_NAME "Industrial Motor Monitor"
#endif
#ifndef BLYNK_AUTH_TOKEN
#define BLYNK_AUTH_TOKEN ""
#endif

// Blynk virtual pins used on the dashboard
#define VPIN_CURRENT V0
#define VPIN_VIBRATION V1
#define VPIN_STATUS_TEXT V2
#define VPIN_MOTOR_SWITCH V3
#define VPIN_FAULT_RESET V4

// Selects which physical ESP32 board this build targets (set in platformio.ini)
#define ROLE_SENSOR_NODE 1
#define ROLE_MONITOR_NODE 2

#ifndef NODE_ROLE
#define NODE_ROLE ROLE_SENSOR_NODE
#endif

// GPIO pin mapping. GPIO 34 is on ADC1 so analogRead still works when Wi-Fi is active.
#define PIN_ACS712 34
#define PIN_I2C_SDA 21
#define PIN_I2C_SCL 22
#define PIN_MOTOR_DRV 25
#define PIN_LED_NORMAL 26
#define PIN_LED_WARN 27
#define PIN_LED_CRIT 14
#define PIN_BUZZER 13
#define PIN_BTN_CTRL 18

// I2C addresses and LCD dimensions
#define I2C_ADDR_MPU 0x68
#define I2C_ADDR_LCD 0x27
#define LCD_COLS 16
#define LCD_ROWS 2

// ADC conversion constants and EMA low-pass filter weights
#define ADC_MAX_VAL 4095.0f
#define ADC_VREF 3.3f
#define ADC_SAMPLES 16
#define ALPHA_CURRENT 0.30f
#define ALPHA_VIBRATION 0.35f
#define ACS712_ZERO_V 1.65f
#define ACS712_SENSITIVITY 0.081f

// Motor PWM duty cycle (0-255) for L298N on 7.4 V (2x18650) and fault thresholds
#ifndef MOTOR_PWM_DUTY
#define MOTOR_PWM_DUTY 200
#endif
#define CURRENT_WARN_THRES 1.30f
#define CURRENT_CRIT_THRES 1.75f
#define VIB_WARN_THRES 0.35f
#define VIB_CRIT_THRES 0.80f
#define CRIT_SAMPLE_COUNT 3

// Wi-Fi credentials and HiveMQ MQTT topics
#ifndef WIFI_SSID
#define WIFI_SSID "YOUR_WIFI_SSID"
#endif
#ifndef WIFI_PASS
#define WIFI_PASS "YOUR_WIFI_PASSWORD"
#endif
#define MQTT_SERVER "broker.hivemq.com"
#define MQTT_PORT 1883
#define TOPIC_TELEMETRY "industrial/icms/motor1/telemetry"
#define TOPIC_ALERT "industrial/icms/motor1/alert"
#define TOPIC_COMMAND "industrial/icms/motor1/command"

// Task loop periods in milliseconds
#define SENSOR_PERIOD_MS 50
#define ACTUATOR_PERIOD_MS 100
#define LCD_PERIOD_MS 250
#define HEARTBEAT_PERIOD_MS 1000
#define BTN_DEBOUNCE_MS 200

// FreeRTOS task priorities (higher number means higher priority)
#define PRIO_SAFETY_PROC 4
#define PRIO_SENSORS 3
#define PRIO_ACTUATORS 3
#define PRIO_DISPLAY 2
#define PRIO_NETWORK 2

#endif
