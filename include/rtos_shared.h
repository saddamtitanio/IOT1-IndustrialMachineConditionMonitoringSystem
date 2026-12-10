#ifndef RTOS_SHARED_H
#define RTOS_SHARED_H

#include <Arduino.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/event_groups.h"
#include "freertos/timers.h"

#include "config.h"
#include "types.h"

// Declares the global FreeRTOS queues, mutexes, semaphores, timers, and
// thread-safe helper functions used by all modules in the project.

extern QueueHandle_t sensorQueue;
extern QueueHandle_t cmdQueue;
extern QueueHandle_t mqttQueue;
#if (NODE_ROLE == ROLE_MONITOR_NODE)
extern QueueHandle_t remoteStateQueue;
#endif

extern SemaphoreHandle_t i2cMutex;
extern SemaphoreHandle_t stateMutex;
extern SemaphoreHandle_t btnSemaphore;
extern EventGroupHandle_t sysEvents;
extern TimerHandle_t heartbeatTimer;
extern TaskHandle_t actuatorTaskHandle;

bool initRtosResources();
void readSystemState(SystemState &dest);
void writeSystemState(const SystemState &src);
bool parseCommand(const char *str, ControlCmd &outCmd);
void setPowerSaveMode(bool idleMode);

#endif
