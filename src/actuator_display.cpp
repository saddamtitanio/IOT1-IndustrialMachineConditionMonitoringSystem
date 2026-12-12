// Controls the physical outputs and local operator interface.
// On ESP32 #1, this updates the PWM motor control signal on GPIO 25.
// On ESP32 #2, this drives the green/yellow/red status LEDs, active buzzer, and
// 16x2 I2C LCD. Both boards also handle the pushbutton via a hardware interrupt.

#include "actuator_display.h"

#include <string.h>
#include <LiquidCrystal_I2C.h>

#include "config.h"
#include "rtos_shared.h"

#define MOTOR_PWM_CHANNEL 0

#if (NODE_ROLE == ROLE_MONITOR_NODE)
static LiquidCrystal_I2C lcd(I2C_ADDR_LCD, LCD_COLS, LCD_ROWS);

// Avoids redundant digitalWrite calls if the buzzer state has not changed
static void setBuzzer(bool active) {
    static bool currentActive = false;
    if (active == currentActive) {
        return;
    }
    currentActive = active;
    digitalWrite(PIN_BUZZER, active ? HIGH : LOW);
}
#endif

// Hardware button ISR: keeps interrupt execution minimal by signaling btnSemaphore
// and letting actuatorAlertTask handle debouncing and queue writes.
void IRAM_ATTR onButtonPressISR() {
    BaseType_t higherPriorityTaskWoken = pdFALSE;
    if (btnSemaphore != NULL) {
        xSemaphoreGiveFromISR(btnSemaphore, &higherPriorityTaskWoken);
    }
    if (higherPriorityTaskWoken == pdTRUE) {
        portYIELD_FROM_ISR();
    }
}

void setMotorDriver(bool enable) {
#if (NODE_ROLE == ROLE_SENSOR_NODE)
    ledcWrite(MOTOR_PWM_CHANNEL, enable ? MOTOR_PWM_DUTY : 0);
#else
    (void)enable;
#endif
}

void initActuatorsAndLcd() {
#if (NODE_ROLE == ROLE_SENSOR_NODE)
    // Configure 1 kHz, 8-bit PWM on GPIO 25 for the L298N IN1 input and keep it low during setup
    ledcSetup(MOTOR_PWM_CHANNEL, 1000, 8);
    ledcAttachPin(PIN_MOTOR_DRV, MOTOR_PWM_CHANNEL);
    ledcWrite(MOTOR_PWM_CHANNEL, 0);
#else
    pinMode(PIN_LED_NORMAL, OUTPUT);
    pinMode(PIN_LED_WARN, OUTPUT);
    pinMode(PIN_LED_CRIT, OUTPUT);
    pinMode(PIN_BUZZER, OUTPUT);

    digitalWrite(PIN_LED_NORMAL, LOW);
    digitalWrite(PIN_LED_WARN, LOW);
    digitalWrite(PIN_LED_CRIT, LOW);
    digitalWrite(PIN_BUZZER, LOW);

    lcd.init();
    lcd.backlight();
    lcd.setCursor(0, 0);
    lcd.print("Ind. Motor Mon. ");
    lcd.setCursor(0, 1);
    lcd.print("Booting RTOS... ");
#endif

    pinMode(PIN_BTN_CTRL, INPUT_PULLUP);
    attachInterrupt(digitalPinToInterrupt(PIN_BTN_CTRL), onButtonPressISR, FALLING);
}

// Runs every 100 ms (or wakes immediately on task notification) to debounce the
// pushbutton, update the motor PWM output, and animate the LEDs and buzzer.
void actuatorAlertTask(void *) {
    uint32_t lastBtnPress = 0;
    uint8_t step = 0;

    while (true) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(ACTUATOR_PERIOD_MS));
        step++;

        // Debounce the button press in task context; if a critical fault is latched,
        // pressing the button resets the fault, otherwise it toggles START/STOP.
        if (xSemaphoreTake(btnSemaphore, 0) == pdTRUE) {
            uint32_t now = millis();
            if ((now - lastBtnPress >= BTN_DEBOUNCE_MS) && (digitalRead(PIN_BTN_CTRL) == LOW)) {
                lastBtnPress = now;
                EventBits_t flags = xEventGroupGetBits(sysEvents);
                ControlCmd cmd = (flags & EVT_CRIT_STATE) ? CMD_RESET : CMD_TOGGLE;
                xQueueSend(cmdQueue, &cmd, 0);
            }
        }

        SystemState st = {};
        readSystemState(st);
        setMotorDriver(st.motorOn && !st.faultLatched);

#if (NODE_ROLE == ROLE_MONITOR_NODE)
        switch (st.condition) {
            case COND_IDLE:
                // Slow green blink when stopped, buzzer off
                digitalWrite(PIN_LED_NORMAL, (step % 10 < 2) ? HIGH : LOW);
                digitalWrite(PIN_LED_WARN, LOW);
                digitalWrite(PIN_LED_CRIT, LOW);
                setBuzzer(false);
                break;

            case COND_NORMAL:
                // Solid green LED during healthy operation
                digitalWrite(PIN_LED_NORMAL, HIGH);
                digitalWrite(PIN_LED_WARN, LOW);
                digitalWrite(PIN_LED_CRIT, LOW);
                setBuzzer(false);
                break;

            case COND_WARNING:
                // Solid yellow LED with a short periodic beep
                digitalWrite(PIN_LED_NORMAL, LOW);
                digitalWrite(PIN_LED_WARN, HIGH);
                digitalWrite(PIN_LED_CRIT, LOW);
                setBuzzer(step % 10 == 0);
                break;

            case COND_CRITICAL:
                // Fast blinking red LED and continuous alarm buzzer
                digitalWrite(PIN_LED_NORMAL, LOW);
                digitalWrite(PIN_LED_WARN, LOW);
                digitalWrite(PIN_LED_CRIT, (step % 2 == 0) ? HIGH : LOW);
                setBuzzer(true);
                break;
        }
#endif
    }
}

// Refreshes the 16x2 LCD every 250 ms on ESP32 #2, only writing over I2C when text actually changes
void lcdDisplayTask(void *) {
#if (NODE_ROLE == ROLE_MONITOR_NODE)
    TickType_t lastWakeTime = xTaskGetTickCount();
    char lastTop[17] = "";
    char lastBottom[17] = "";
    uint8_t frameCount = 0;

    while (true) {
        // Copy shared state and release stateMutex before taking i2cMutex so we never hold two mutexes at once
        SystemState st = {};
        readSystemState(st);

        EventBits_t flags = xEventGroupGetBits(sysEvents);
        char netChar = (flags & EVT_MQTT_UP) ? '*' :
                       (flags & EVT_WIFI_UP) ? 'w' : '!';

        float shownCurrent = constrain(st.currentAmps, 0.0f, 9.99f);
        float shownVib = constrain(st.vibrationG, 0.0f, 9.99f);

        char topRow[17];
        char bottomRow[17];
        snprintf(topRow, sizeof(topRow), "I:%4.2fA V:%4.2fg%c", shownCurrent, shownVib, netChar);

        // Alternate the bottom line between motor/status summary and the specific fault reason
        frameCount++;
        bool showFaultText = (st.condition == COND_CRITICAL || st.condition == COND_WARNING) &&
                             ((frameCount / 4) % 2 == 1) &&
                             (strcmp(st.faultReason, "NONE") != 0);

        if (showFaultText) {
            snprintf(bottomRow, sizeof(bottomRow), "%-16.16s", st.faultReason);
        } else {
            const char *mText = st.faultLatched ? "TRIP" : (st.motorOn ? "RUN " : "STOP");
            const char *cText = (st.condition == COND_CRITICAL) ? "CRIT! " :
                                (st.condition == COND_WARNING)  ? "WARN! " :
                                (st.condition == COND_NORMAL)   ? "NORMAL" : "IDLE  ";
            snprintf(bottomRow, sizeof(bottomRow), "M:%s ST:%s", mText, cText);
        }

        if (strcmp(topRow, lastTop) != 0 || strcmp(bottomRow, lastBottom) != 0) {
            if (xSemaphoreTake(i2cMutex, pdMS_TO_TICKS(40)) == pdTRUE) {
                if (strcmp(topRow, lastTop) != 0) {
                    lcd.setCursor(0, 0);
                    lcd.print(topRow);
                    strncpy(lastTop, topRow, sizeof(lastTop));
                }
                if (strcmp(bottomRow, lastBottom) != 0) {
                    lcd.setCursor(0, 1);
                    lcd.print(bottomRow);
                    strncpy(lastBottom, bottomRow, sizeof(lastBottom));
                }
                xSemaphoreGive(i2cMutex);
            }
        }

        vTaskDelayUntil(&lastWakeTime, pdMS_TO_TICKS(LCD_PERIOD_MS));
    }
#else
    vTaskDelete(NULL);
#endif
}
