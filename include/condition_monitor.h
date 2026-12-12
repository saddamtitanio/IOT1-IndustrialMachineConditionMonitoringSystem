#ifndef CONDITION_MONITOR_H
#define CONDITION_MONITOR_H

#include <Arduino.h>

// Main safety and state-machine task that evaluates sensor readings, trips the
// motor on critical faults, and processes local or remote control commands.

void conditionProcessorTask(void *pvParameters);

#endif
