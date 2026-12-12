// Sensor calibration and periodic sampling on ESP32 #1 (sensor_node).
// Reads motor current from the ACS712 over ADC1 and 3-axis acceleration from
// the MPU6050 over I2C, filters noise using an EMA filter,
// and pushes readings into sensorQueue every 50 ms.

#include "sensor_manager.h"

#include <Wire.h>
#include <math.h>

#include "config.h"
#include "rtos_shared.h"

#if (NODE_ROLE == ROLE_SENSOR_NODE)
static uint8_t mpuAddr = I2C_ADDR_MPU;
static bool mpuReady = false;
static float baseAx = 0.0f;
static float baseAy = 0.0f;
static float baseAz = 1.0f;
static float acsZeroVoltage = ACS712_ZERO_V;

// Write a single configuration byte to an MPU6050 register
static bool writeMpuReg(uint8_t addr, uint8_t reg, uint8_t val) {
    Wire.beginTransmission(addr);
    Wire.write(reg);
    Wire.write(val);
    return Wire.endTransmission() == 0;
}

// Reads 14 bytes starting at register 0x3B to get X/Y/Z acceleration and die temperature.
// Direct Wire register reads are used so clone GY-521 modules with different WHO_AM_I IDs work reliably.
static bool readMpuSample(float &ax_g, float &ay_g, float &az_g, float &tempC) {
    Wire.beginTransmission(mpuAddr);
    Wire.write(0x3B);
    if (Wire.endTransmission(false) != 0) {
        return false;
    }

    if (Wire.requestFrom((int)mpuAddr, 14) != 14) {
        return false;
    }

    int16_t rawAx = (Wire.read() << 8) | Wire.read();
    int16_t rawAy = (Wire.read() << 8) | Wire.read();
    int16_t rawAz = (Wire.read() << 8) | Wire.read();
    int16_t rawTemp = (Wire.read() << 8) | Wire.read();
    for (int i = 0; i < 6; i++) {
        Wire.read();
    }

    // At +/-4g range, sensitivity is 8192 LSB per g
    ax_g = (float)rawAx / 8192.0f;
    ay_g = (float)rawAy / 8192.0f;
    az_g = (float)rawAz / 8192.0f;
    tempC = ((float)rawTemp / 340.0f) + 36.53f;
    return true;
}

// Wakes the MPU6050 out of sleep mode, enables the 21 Hz low-pass filter, and sets +/-4g range
static bool configureMpu(uint8_t addr) {
    if (!writeMpuReg(addr, 0x6B, 0x00)) {
        return false;
    }
    writeMpuReg(addr, 0x1A, 0x04);
    writeMpuReg(addr, 0x1C, 0x08);
    return true;
}
#endif

void initSensors() {
#if (NODE_ROLE == ROLE_SENSOR_NODE)
    analogReadResolution(12);
    analogSetPinAttenuation(PIN_ACS712, ADC_11db);

    // Measure the resting ACS712 output voltage while the motor is still off to get our 0 A reference
    const int calCount = 32;
    float sumAdc = 0.0f;
    for (int i = 0; i < calCount; i++) {
        sumAdc += analogRead(PIN_ACS712);
        delay(5);
    }
    acsZeroVoltage = ((sumAdc / calCount) / ADC_MAX_VAL) * ADC_VREF;
    Serial.printf("[CAL] ACS712 zero=%.3fV\n", acsZeroVoltage);

    // Scan the I2C bus in case AD0 sets the MPU6050 to 0x69 instead of 0x68
    Serial.print("[I2C] Scanning SDA=21, SCL=22...");
    uint8_t foundCount = 0;
    for (uint8_t addr = 1; addr < 127; addr++) {
        Wire.beginTransmission(addr);
        if (Wire.endTransmission() == 0) {
            Serial.printf(" 0x%02X", addr);
            foundCount++;
            if (addr == 0x68 || addr == 0x69) {
                mpuAddr = addr;
            }
        }
    }

    if (foundCount == 0) {
        Serial.println(" NONE FOUND!");
    } else {
        Serial.println();
    }

    // Initialize the accelerometer and record its static gravity vector so tilt does not look like vibration
    if (configureMpu(mpuAddr)) {
        delay(20);
        mpuReady = true;
        Serial.printf("[INIT] MPU sensor initialized at 0x%02X\n", mpuAddr);

        float sumX = 0.0f;
        float sumY = 0.0f;
        float sumZ = 0.0f;
        int valid = 0;

        for (int i = 0; i < calCount; i++) {
            float ax, ay, az, tc;
            if (readMpuSample(ax, ay, az, tc)) {
                sumX += ax;
                sumY += ay;
                sumZ += az;
                valid++;
            }
            delay(5);
        }

        if (valid > 0) {
            baseAx = sumX / valid;
            baseAy = sumY / valid;
            baseAz = sumZ / valid;
        }
        Serial.printf("[CAL] Gravity=(%.2f, %.2f, %.2f)g\n", baseAx, baseAy, baseAz);
    } else {
        Serial.println("[WARN] Failed to communicate with MPU6050 at 0x68/0x69");
    }
#endif
}

// Samples the ACS712 at a fixed 50 ms period, averages 16 ADC reads, and smooths the current value
void currentSensorTask(void *) {
#if (NODE_ROLE == ROLE_SENSOR_NODE)
    TickType_t lastWakeTime = xTaskGetTickCount();
    float filteredCurrent = 0.0f;
    bool firstSample = true;

    while (true) {
        uint32_t adcTotal = 0;
        for (uint8_t i = 0; i < ADC_SAMPLES; i++) {
            adcTotal += analogRead(PIN_ACS712);
            delayMicroseconds(50);
        }

        float avgAdc = (float)adcTotal / (float)ADC_SAMPLES;
        float voltage = (avgAdc / ADC_MAX_VAL) * ADC_VREF;

        // Convert voltage offset from the zero-current point into Amps and ignore tiny ADC noise
        float amps = fabsf(voltage - acsZeroVoltage) / ACS712_SENSITIVITY;
        if (amps < 0.03f) {
            amps = 0.0f;
        }

        if (firstSample) {
            filteredCurrent = amps;
            firstSample = false;
        } else {
            filteredCurrent = (ALPHA_CURRENT * amps) + ((1.0f - ALPHA_CURRENT) * filteredCurrent);
        }

        EventBits_t flags = xEventGroupGetBits(sysEvents);
        bool motorActive = (flags & EVT_MOTOR_ON) != 0;
        if (!motorActive && filteredCurrent < 0.02f) {
            filteredCurrent = 0.0f;
        }

        SensorReading item = {
            SRC_CURRENT, filteredCurrent, 0.0f, 0.0f, 0.0f, 0.0f, millis()
        };
        xQueueSend(sensorQueue, &item, 0);

        vTaskDelayUntil(&lastWakeTime, pdMS_TO_TICKS(SENSOR_PERIOD_MS));
    }
#else
    vTaskDelete(NULL);
#endif
}

// Samples the MPU6050 every 50 ms under i2cMutex protection and calculates dynamic vibration magnitude
void vibrationSensorTask(void *) {
#if (NODE_ROLE == ROLE_SENSOR_NODE)
    TickType_t lastWakeTime = xTaskGetTickCount();
    float filteredVib = 0.0f;
    bool firstSample = true;
    uint8_t failCount = 0;
    uint8_t retryTicker = 0;

    while (true) {
        // If a breadboard jumper comes loose, try reconnecting once per second instead of staying stuck at 0 g
        if (!mpuReady) {
            retryTicker++;
            if (retryTicker >= 20) {
                retryTicker = 0;
                if (xSemaphoreTake(i2cMutex, pdMS_TO_TICKS(30)) == pdTRUE) {
                    const uint8_t candidates[2] = {0x68, 0x69};
                    for (int i = 0; i < 2; i++) {
                        if (configureMpu(candidates[i])) {
                            mpuAddr = candidates[i];
                            vTaskDelay(pdMS_TO_TICKS(30));
                            float ax, ay, az, tc;
                            if (readMpuSample(ax, ay, az, tc)) {
                                baseAx = ax;
                                baseAy = ay;
                                baseAz = az;
                            }
                            mpuReady = true;
                            firstSample = true;
                            failCount = 0;
                            Serial.printf("[I2C] MPU6050 connected live at 0x%02X!\n", mpuAddr);
                            break;
                        }
                    }
                    xSemaphoreGive(i2cMutex);
                }
            }
        } else {
            float ax = 0.0f;
            float ay = 0.0f;
            float az = 1.0f;
            float tempC = 24.0f;
            bool gotReading = false;

            if (xSemaphoreTake(i2cMutex, pdMS_TO_TICKS(30)) == pdTRUE) {
                gotReading = readMpuSample(ax, ay, az, tempC);
                xSemaphoreGive(i2cMutex);
            }

            if (gotReading) {
                failCount = 0;

                // Subtract static gravity baseline so vib represents actual motor shaking
                float dx = ax - baseAx;
                float dy = ay - baseAy;
                float dz = az - baseAz;
                float vib = sqrtf(dx * dx + dy * dy + dz * dz);

                if (firstSample) {
                    filteredVib = vib;
                    firstSample = false;
                } else {
                    filteredVib = (ALPHA_VIBRATION * vib) + ((1.0f - ALPHA_VIBRATION) * filteredVib);
                }

                SensorReading item = {
                    SRC_VIBRATION, filteredVib, ax, ay, az, tempC, millis()
                };
                xQueueSend(sensorQueue, &item, 0);
            } else {
                failCount++;
                if (failCount >= 10) {
                    mpuReady = false;
                    Serial.println("[WARN] MPU6050 wire loose - waiting to reconnect...");
                }
            }
        }

        vTaskDelayUntil(&lastWakeTime, pdMS_TO_TICKS(SENSOR_PERIOD_MS));
    }
#else
    vTaskDelete(NULL);
#endif
}