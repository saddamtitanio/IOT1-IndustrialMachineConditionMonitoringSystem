#ifndef ACTUATOR_DISPLAY_H
#define ACTUATOR_DISPLAY_H

#include <Arduino.h>

// Hardware output and user interface functions covering the motor PWM control
// pin, status LEDs, active buzzer, pushbutton interrupt, and 16x2 I2C LCD.

void initActuatorsAndLcd();
void setMotorDriver(bool enable);
void actuatorAlertTask(void *pvParameters);
void lcdDisplayTask(void *pvParameters);

#endif
