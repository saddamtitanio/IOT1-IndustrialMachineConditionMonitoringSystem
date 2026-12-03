# IOT1 - Industrial Machine Condition Monitoring System

**Group 1 Members**
- Saddam Titanio Darmawan (2406450472)
- Mochammad Rafly Fatih Rabbani (2406369021)
- Abidzar Rabbani Khatib Harahap (2406369034)
- Derryl Liandryo (2406368920)
- Hafizh Akbar Ghifarie (2406450384)

---

## Introduction

Small DC motors are commonly used in machines such as conveyor belts, cooling fans, water pumps, and other workshop equipment. During operation, these motors can experience problems that may lead to damage if they are not detected early. Two common problems are overcurrent and excessive vibration.

Overcurrent happens when a motor uses more electrical current than it normally needs. This can be caused by a jammed motor, a blocked rotor, or damaged motor windings. Meanwhile, excessive vibration can happen because of loose motor mounts, an unbalanced shaft, or worn-out bearings. If these problems are not monitored, the motor may overheat or eventually stop working.

To help prevent this, our group developed an Industrial Machine Condition Monitoring System. This system monitors the condition of a 130-size brushed DC motor (3-6 V) in real time using two ESP32 DevKit V1 boards and FreeRTOS.

The system is divided into two main parts:
- **Sensor & Motor Node (ESP32 #1):** This board reads the motor current using an ACS712 current sensor and measures vibration using an MPU6050 accelerometer and gyroscope. It also controls the motor through a logic-level MOSFET. If a critical problem is detected, the system automatically cuts off the motor power.
- **Monitoring & Alert Node (ESP32 #2):** This board receives sensor data through Wi-Fi and MQTT, displays readings and motor status on a 16x2 I2C LCD, and triggers LEDs and a buzzer when the motor has a problem. It also syncs live readings and remote controls (`START`, `STOP`, `RESET`) with a **Blynk IoT** web and mobile dashboard.

---

## Implementation

### 1. System Architecture

The system uses two ESP32 boards that communicate with each other through Wi-Fi using the MQTT protocol, while also syncing live motor status and remote controls to a **Blynk** dashboard.

The first ESP32 is responsible for reading sensor data and controlling the motor. The second ESP32 receives the data, displays the motor condition locally on the LCD/LEDs/buzzer, and updates the Blynk dashboard.

For the Wokwi simulation, the system can also run using a single ESP32 configuration. This makes it easier to test the system without needing two physical boards.

![System Architecture](docs/architecture.png)

### 2. Hardware Design & Pin Mapping

The table below shows the hardware components used in the project, their connections to the ESP32, and their main functions.

| Component | Quantity | ESP32 Pin | Purpose & Wiring Notes |
| :--- | :---: | :---: | :--- |
| ESP32 DevKit V1 (DOIT CP2102) | 2 | — | One board handles the sensors and motor, while the other handles monitoring, alerts, and Blynk sync. |
| ACS712-05B Current Sensor | 1 | `GPIO 34` | Measures the electrical current used by the motor. Uses ADC1 so Wi-Fi can work at the same time. A 1k/2k voltage divider is used to keep the signal within 3.3 V. |
| MPU6050 Accelerometer/Gyro | 1 | `GPIO 21` (SDA), `GPIO 22` (SCL) | Measures motor vibration in three axes using the I2C communication protocol. Its I2C address is `0x68`. |
| 16x2 LCD with I2C Adapter | 1 | `GPIO 21` (SDA), `GPIO 22` (SCL) | Displays motor current, vibration, motor status, and detected problems. Its I2C address is `0x27`. |
| Logic-Level MOSFET + 130 DC Motor | 1 | `GPIO 25` | Controls the motor by switching its external 3–6 V power supply. A 1N4007 diode is placed across the motor to protect the circuit from voltage spikes. |
| Green, Yellow, Red LEDs + 220 Ohm Resistors | 3 | `GPIO 26`, `27`, `14` | Shows the motor condition: green for `NORMAL`, yellow for `WARNING`, and red for `CRITICAL`. |
| Active Buzzer | 1 | `GPIO 13` | Produces sound alerts when the system detects abnormal motor conditions. |
| Pushbuttons | 2 | `GPIO 18` | Used for starting, stopping, and resetting the motor. The buttons use `INPUT_PULLUP` and hardware interrupts. |

### 3. Software Modules Implemented

The program is written in C/C++ using the Arduino-ESP32 framework. It also uses FreeRTOS to manage different tasks so that several operations can run at the same time.

Our project implements seven main laboratory modules:

#### 1. Task Management (Module 2)
- Uses `xTaskCreatePinnedToCore()` to create and assign tasks to the two ESP32 processor cores.
- Core 1 handles the main system operations, including reading current and vibration sensors, checking motor conditions, controlling the motor, activating alerts, and updating the LCD.
- Sensor readings are collected every 50 ms using `vTaskDelayUntil()`, while the LCD is updated every 250 ms.
- The condition checking task has the highest priority (`4`) so that important motor problems can be detected quickly.
- Core 0 handles Wi-Fi, MQTT, and Blynk communication.
- The unused Arduino `loop()` task is removed using `vTaskDelete(NULL)` to save memory.

#### 2. Memory Management & Queue (Module 3)
- Uses fixed-size data types such as `uint8_t`, `uint16_t`, and `uint32_t` to organize data efficiently.
- Uses FreeRTOS queues (`sensorQueue` and `cmdQueue`) to transfer sensor readings and commands between tasks.
- Uses `pvPortMalloc()` to allocate memory for outgoing `TelemetryPacket` data before sending it through MQTT.
- After the data is sent, `vPortFree()` releases the allocated memory.
- This helps prevent memory leaks and keeps memory usage under control.

#### 3. Deadlock & Synchronization (Module 4)
- Uses mutexes to prevent different tasks from accessing shared resources at the same time.
- `i2cMutex` protects the I2C communication bus used by the MPU6050 and LCD.
- `stateMutex` protects shared motor and system information.
- FreeRTOS priority inheritance helps prevent tasks with higher priority from being delayed unnecessarily by lower-priority tasks.
- To prevent deadlocks, the program avoids holding two mutexes at the same time. The LCD task first copies the system data and releases `stateMutex` before accessing `i2cMutex`.
- A binary semaphore (`btnSemaphore`) is used to notify a task when a button is pressed.

#### 4. Software Timer & Hardware Interrupts (Module 5)
- Uses a FreeRTOS software timer called `heartbeatTimer` that runs every 1000 ms (1 second).
- The timer triggers an event used for sending sensor data through MQTT/Blynk and printing information to the Serial Monitor.
- The timer callback does not perform long operations. It only sets an event bit so another task can handle the work.
- Pushbuttons use a hardware interrupt through the `onButtonPressISR` function.
- `xSemaphoreGiveFromISR()` sends a signal from the interrupt to a FreeRTOS task, while `portYIELD_FROM_ISR()` allows the scheduler to switch tasks when needed.

#### 5. Wi-Fi & MQTT Communication (Module 7)
- Connects the ESP32 to Wi-Fi using `WIFI_STA` mode.
- Uses the MQTT protocol to exchange information between the two ESP32 boards.
- Uses `PubSubClient` for MQTT communication and `ArduinoJson` to format sensor data into JSON.
- The system uses three MQTT topics:

| MQTT Topic | Function |
| :--- | :--- |
| `industrial/icms/motor1/telemetry` | Sends motor current, vibration, temperature, motor status, and condition data every second. |
| `industrial/icms/motor1/alert` | Sends an alert message when a critical problem causes the motor to shut down. The message is retained by the MQTT broker. |
| `industrial/icms/motor1/command` | Receives commands such as `START`, `STOP`, `RESET`, and `TOGGLE`. |

The MQTT broker used in this project is `broker.hivemq.com` on port `1883`.

#### 6. Power Management (Module 8)
- Disables Bluetooth at startup using `btStop()` because the project does not need Bluetooth communication.
- Uses Modem Sleep to reduce power consumption when the motor is stopped and the system is in `IDLE` mode.
- Enables Wi-Fi sleep using `WiFi.setSleep(true)`.
- Reduces the CPU frequency to 80 MHz when the motor is idle.
- When the motor starts again, the CPU frequency returns to 240 MHz to support normal system operations.

#### 7. Blynk IoT Dashboard (Module 9)
- Uses `BlynkSimpleEsp32` on the monitoring node (and combined simulation build) to sync live motor readings and remote controls with the Blynk web and mobile app.
- Runs non-blockingly over the shared Wi-Fi connection alongside MQTT using `Blynk.config()` and `Blynk.run()`.
- Maps five Virtual Pins for monitoring and control:

| Blynk Virtual Pin | Data Type | Widget & Function |
| :---: | :---: | :--- |
| `V0` | Double | Gauge / Chart displaying live motor current (`A`) |
| `V1` | Double | Gauge / Chart displaying live motor vibration (`g`) |
| `V2` | String | Label showing current condition and fault reason (`NORMAL`, `WARNING`, `CRITICAL`) |
| `V3` | Integer (`0/1`) | Switch widget to remotely `START` (`1`) or `STOP` (`0`) the motor |
| `V4` | Integer (`0/1`) | Push button widget to remotely `RESET` a latched critical fault |

### 4. Operating States & Protection Thresholds

The system has four main operating states. Each state represents a different motor condition and activates different outputs.

| State | Condition | Action Taken |
| :--- | :--- | :--- |
| `IDLE` | The motor is manually stopped and no fault is active. | MOSFET is OFF, green LED blinks slowly, and Modem Sleep is enabled to reduce power consumption. |
| `NORMAL` | Current is below 1.20 A and vibration is below 0.35 g. | MOSFET is ON, green LED stays ON, and buzzer remains OFF. |
| `WARNING` | Current is between 1.20 A and 2.00 A, or vibration is between 0.35 g and 0.80 g. | Motor continues running, yellow LED turns ON, and buzzer produces periodic sounds. |
| `CRITICAL` | Current reaches or exceeds 2.00 A, or vibration reaches or exceeds 0.80 g for 3 consecutive readings. | The fault is stored, MOSFET switches OFF to stop the motor, red LED blinks quickly, buzzer activates, and MQTT/Blynk alerts are updated. |

These thresholds help the system recognize abnormal motor conditions before they cause more serious damage.

### 5. Source Code Structure

The project files are organized into separate folders to make the program easier to understand, manage, and update.

```text
├── diagram.json               # Main breadboard circuit for Wokwi simulation
├── diagram_sensor_node.json   # Circuit for ESP32 #1 (sensor_node)
├── diagram_monitor_node.json  # Circuit for ESP32 #2 (monitor_node)
├── platformio.ini             # Build settings for different configurations
├── docs/
│   └── architecture.png       # Overall system architecture diagram
├── include/
│   ├── config.h               # Pin assignments, thresholds, Wi-Fi/MQTT/Blynk settings
│   ├── types.h                # Data types, system states, and event flags
│   ├── rtos_shared.h          # Shared FreeRTOS resources and system functions
│   ├── sensor_manager.h       # Sensor task declarations
│   ├── condition_monitor.h    # Motor condition checking task
│   ├── actuator_display.h     # Motor control, LEDs, buzzer, buttons, and LCD
│   └── iot_network.h          # Wi-Fi, MQTT, and Blynk communication
└── src/
    ├── main.cpp               # Initializes hardware and creates FreeRTOS tasks
    ├── rtos_shared.cpp        # Manages queues, mutexes, timers, and power saving
    ├── sensor_manager.cpp     # Reads and processes current and vibration data
    ├── condition_monitor.cpp  # Checks motor conditions and handles critical faults
    ├── actuator_display.cpp   # Controls motor, LEDs, buzzer, buttons, and LCD
    └── iot_network.cpp        # Handles MQTT pub/sub, JSON data, and Blynk sync
```

---

## Testing and Evaluation

*To be completed after the hardware assembly and testing process.*

The testing will focus on:
- Checking whether the ACS712 can measure motor current correctly.
- Checking whether the MPU6050 can detect motor vibration.
- Testing whether the system can recognize `NORMAL`, `WARNING`, and `CRITICAL` conditions.
- Checking whether the MOSFET can stop the motor when a critical fault occurs.
- Testing whether the LEDs and buzzer respond correctly.
- Checking whether sensor data and commands can be sent through Wi-Fi, MQTT, and the Blynk dashboard.
- Measuring how well the system responds to different motor conditions.

---

## Conclusion

*To be completed after testing and evaluation.*

---

## References

*To be added.*
