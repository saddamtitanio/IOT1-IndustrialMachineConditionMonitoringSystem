# IOT1 - Industrial Machine Condition Monitoring System

**Group 1 Members**
- Saddam Titanio Darmawan (2406450472)
- Mochammad Rafly Fatih Rabbani (2406369021)
- Abidzar Rabbani Khatib Harahap (2406369034)
- Derryl Liandryo (2406368920)
- Hafizh Akbar Ghifarie (2406450384)

---

## Introduction

Small DC motors are commonly used in machines such as conveyor belts, cooling fans, water pumps, and workshop equipment. During operation, these motors can experience problems that may lead to permanent damage if they are not detected early. Two of the most common problems are overcurrent and excessive vibration.

Overcurrent happens when a motor draws more electrical current than normal, usually because of a jammed shaft, mechanical overload, or worn windings. Excessive vibration can occur due to loose motor mounts, an unbalanced shaft, or worn bearings. Without continuous monitoring, the motor can overheat or burn out.

To address this, our group built an Industrial Machine Condition Monitoring System that monitors a 3–6 V DC gear motor in real time using two ESP32 DevKit V1 boards and FreeRTOS. Rather than relying on a mechanical relay or external motor driver board, the motor is powered directly in series through the ACS712 sensor's screw terminals while ESP32 #1 tracks current and vibration, latches critical protection trips (dropping its `GPIO 25` PWM control output to `0`), and broadcasts real-time alerts.

The system is divided into two physical ESP32 nodes:
- **Sensor & Motor Node (ESP32 #1):** Reads motor current using an ACS712 current sensor wired in series with the DC motor and measures 3-axis vibration using an MPU6050 accelerometer/gyroscope. It evaluates operating conditions in real time, outputs the motor PWM control signal on `GPIO 25`, and latches critical fault trips.
- **Monitoring & Alert Node (ESP32 #2):** Receives live sensor telemetry and fault alerts over Wi-Fi and MQTT, displays measurements and status on a 16x2 I2C LCD, drives status LEDs and an active buzzer, handles operator input from a single pushbutton, and syncs live data and remote controls (`START`, `STOP`, `RESET`) with a **Blynk IoT** dashboard.

---

## Implementation

### 1. System Architecture

The system uses two ESP32 boards that communicate over Wi-Fi through an MQTT broker (`broker.hivemq.com`), while the monitoring node also syncs motor status and remote controls with a **Blynk** dashboard.

ESP32 #1 handles real-time sensor sampling, fault detection, and motor state/PWM control (`GPIO 25`). ESP32 #2 subscribes to the telemetry and alert topics, updates the local LCD, LEDs, and buzzer, forwards pushbutton commands over MQTT, and keeps the Blynk dashboard updated.

![System Architecture](docs/architecture.png)

### 2. Hardware Design & Pin Mapping

The table below lists the physical hardware components used in our final breadboard circuit, their ESP32 pin assignments, and their roles in the system.

| Component | Quantity | ESP32 Pin | Purpose & Wiring Notes |
| :--- | :---: | :---: | :--- |
| ESP32 DevKit V1 | 2 | — | ESP32 #1 (`sensor_node`) handles sensors and fault logic; ESP32 #2 (`monitor_node`) handles LCD, alerts, pushbutton input, and Blynk sync. |
| DC Gear Motor (3–6 V) | 1 | `GPIO 25` (PWM control output, ESP32 #1) | Test load wired in series with the ACS712 `IP+`/`IP-` screw terminals on the 3.3 V DC rail (no relay or external motor driver module used on the breadboard; `GPIO 25` provides the 5 kHz LEDC PWM control signal if an external switch stage is attached). |
| ACS712 Current Sensor | 1 | `GPIO 34` (ESP32 #1) | Measures motor current in series with the load. Powered at 3.3 V and connected to ADC1 so analog readings work alongside Wi-Fi, with automatic 0 A baseline calibration at boot. |
| MPU6050 Accelerometer/Gyro (GY-521) | 1 | `GPIO 21` (SDA), `GPIO 22` (SCL) (ESP32 #1) | Measures 3-axis acceleration over I2C (`0x68`) and subtracts the static gravity baseline to compute dynamic vibration in `g`. |
| 16x2 LCD with I2C Backpack | 1 | `GPIO 21` (SDA), `GPIO 22` (SCL) (ESP32 #2) | Displays live motor current, vibration, connection state, and fault reasons over I2C (`0x27`). |
| Green, Yellow, Red LEDs + Resistors | 3 | `GPIO 26`, `27`, `14` (ESP32 #2) | Visual status indicators: green for `NORMAL`/`IDLE`, yellow for `WARNING`, and fast-blinking red for `CRITICAL`. |
| Active Buzzer | 1 | `GPIO 13` (ESP32 #2) | Produces periodic beeps during `WARNING` states and a continuous alarm during `CRITICAL` faults. |
| Pushbutton Module | 1 | `GPIO 18` (ESP32 #2) | Single operator button using `INPUT_PULLUP` and a hardware interrupt (`FALLING` edge) to toggle `START`/`STOP` (`IDLE` mode) or `RESET` a latched fault over MQTT. |

### 3. Software Modules Implemented

The firmware is written in C/C++ on the Arduino-ESP32 framework and uses FreeRTOS to run sensing, protection, user interface, and network tasks concurrently.

Our implementation covers seven Digilab laboratory modules:

#### 1. Task Management (Module 2)
- Uses `xTaskCreatePinnedToCore()` to split real-time tasks and network communication across both ESP32 cores.
- **Core 1** runs time-critical tasks: `conditionProcessorTask` (priority `4`), `currentSensorTask` and `vibrationSensorTask` (priority `3`, 50 ms period via `vTaskDelayUntil()`), `actuatorAlertTask` (priority `3`), and `lcdDisplayTask` (priority `2`, 250 ms period).
- **Core 0** runs `mqttCommTask` (priority `2`) so Wi-Fi, MQTT, and Blynk traffic never blocks sensor sampling or fault detection.
- Calls `vTaskDelete(NULL)` inside `loop()` to free the unused Arduino loop task stack.

#### 2. Memory Management & Queue (Module 3)
- Uses fixed-width integer types (`uint8_t`, `uint32_t`, `int16_t`) for predictable memory usage.
- Passes sensor samples and operator commands safely between tasks using `sensorQueue`, `cmdQueue`, and `remoteStateQueue`.
- Dynamically allocates outgoing `TelemetryPacket` objects using `pvPortMalloc()`, sends the pointer through `mqttQueue`, and frees each packet with `vPortFree()` right after publishing so the heap does not leak.

#### 3. Deadlock & Synchronization (Module 4)
- Protects the shared I2C bus with `i2cMutex` and the shared `SystemState` structure with `stateMutex` (using FreeRTOS priority inheritance).
- Prevents deadlocks by breaking Hold-and-Wait: `lcdDisplayTask` copies `SystemState` and releases `stateMutex` before acquiring `i2cMutex`, so two mutexes are never held at the same time.
- Uses a binary semaphore (`btnSemaphore`) to signal button presses from the ISR to `actuatorAlertTask`.

#### 4. Software Timer & Hardware Interrupts (Module 5)
- Uses a 1000 ms auto-reload FreeRTOS software timer (`heartbeatTimer`) to trigger periodic MQTT telemetry publishing and Serial status logs.
- Keeps the timer callback lightweight by only setting `EVT_HEARTBEAT_DUE` in `sysEvents`.
- Attaches `onButtonPressISR` (`IRAM_ATTR`) to the pushbutton pin on `GPIO 18`, calling `xSemaphoreGiveFromISR()` and `portYIELD_FROM_ISR()` while handling 200 ms software debouncing inside `actuatorAlertTask`.

#### 5. Wi-Fi & MQTT Communication (Module 7)
- Connects both ESP32 nodes to Wi-Fi in `WIFI_STA` mode with automatic reconnection.
- Exchanges JSON telemetry, retained alerts, and remote control commands through `PubSubClient` and `ArduinoJson` on `broker.hivemq.com:1883`:

| MQTT Topic | Function |
| :--- | :--- |
| `industrial/icms/motor1/telemetry` | Publishes live current, vibration, temperature, motor state, and condition every second. |
| `industrial/icms/motor1/alert` | Publishes retained fault messages on critical trips and clears the retained alert on reset. |
| `industrial/icms/motor1/command` | Sends remote `START`, `STOP`, `RESET`, and `TOGGLE` commands from ESP32 #2 or external clients to ESP32 #1. |

#### 6. Power Management (Module 8)
- Disables the unused Bluetooth controller at boot using `btStop()`.
- When the system is toggled into `IDLE` state (`STOP`), `setPowerSaveMode(true)` enables Wi-Fi Modem Sleep (`WiFi.setSleep(true)`) and scales the CPU clock down to `80 MHz`.
- When returning to active monitoring (`START`), the CPU clock is restored to `240 MHz` and Wi-Fi sleep is disabled for low-latency responsiveness.

#### 7. Blynk IoT Dashboard (Module 9)
- Runs `BlynkSimpleEsp32` non-blockingly on ESP32 #2 via `Blynk.config()` and `Blynk.run()` alongside MQTT over the same Wi-Fi connection.
- Maps five Virtual Pins for live monitoring and remote control:

| Blynk Virtual Pin | Data Type | Widget & Function |
| :---: | :---: | :--- |
| `V0` | Double | Gauge / Chart displaying live motor current (`A`) |
| `V1` | Double | Gauge / Chart displaying live motor vibration (`g`) |
| `V2` | String | Label showing current condition and fault reason (`NORMAL`, `WARNING`, `CRITICAL`) |
| `V3` | Integer (`0/1`) | Switch widget to remotely `START` (`1`) or `STOP` (`0`) monitoring/control state |
| `V4` | Integer (`0/1`) | Pushbutton widget to remotely `RESET` a latched critical fault |

### 4. Operating States & Protection Thresholds

The system classifies motor health into four operating states based on calibrated physical thresholds:

| State | Condition | Action Taken |
| :--- | :--- | :--- |
| `IDLE` | System is manually stopped via pushbutton or Blynk and no fault is latched. | `GPIO 25` PWM output is set to `0`, green LED blinks slowly, buzzer is OFF, and Modem Sleep (`80 MHz`) is enabled. |
| `NORMAL` | Current `< 1.30 A` and vibration `< 0.35 g`. | `GPIO 25` PWM control output is active, green LED stays solid ON, and buzzer stays OFF. |
| `WARNING` | Current `>= 1.30 A` (up to `1.75 A`) or vibration `>= 0.35 g` (up to `0.80 g`). | System remains in `RUN` state, yellow LED turns ON, LCD alternates fault warning text, and buzzer beeps periodically. |
| `CRITICAL` | Current `>= 1.75 A` or vibration `>= 0.80 g` for 3 consecutive samples (`150 ms`). | Fault latches (`Motor=TRIP`), `GPIO 25` PWM control output drops to `0`, red LED blinks rapidly, buzzer sounds continuously, and retained MQTT/Blynk alerts stay active until manually reset. |

### 5. Source Code Structure

```text
├── platformio.ini             # Build environments for sensor_node (ESP32 #1) and monitor_node (ESP32 #2)
├── docs/
│   ├── architecture.png       # Overall dual-ESP32 system architecture diagram
│   ├── test_normal.jpg        # Hardware test in NORMAL operating state
│   ├── test_warning.jpg       # Hardware test in WARNING state under moderate shaft load
│   └── test_critical.jpg      # Hardware test in CRITICAL state (OVERCURRENT trip on LCD)
├── include/
│   ├── config.h               # Pin assignments, calibrated thresholds, Wi-Fi/MQTT/Blynk settings
│   ├── types.h                # Data structures, enums, and FreeRTOS event bits
│   ├── rtos_shared.h          # Shared FreeRTOS handles and helper declarations
│   ├── sensor_manager.h       # Current and vibration sensor task declarations
│   ├── condition_monitor.h    # Safety evaluation and state-machine task declaration
│   ├── actuator_display.h     # PWM control output, LEDs, buzzer, button ISR, and LCD declarations
│   └── iot_network.h          # Wi-Fi, MQTT, and Blynk communication declarations
└── src/
    ├── main.cpp               # Hardware initialization and dual-core FreeRTOS task creation
    ├── rtos_shared.cpp        # Queue/mutex/timer setup, state helpers, and Modem Sleep control
    ├── sensor_manager.cpp     # ACS712 ADC sampling, MPU6050 I2C register reads, and EMA filtering
    ├── condition_monitor.cpp  # Threshold checking, 3-sample fault latching, and command handling
    ├── actuator_display.cpp   # Motor PWM output, LED/buzzer patterns, button debounce, and LCD updates
    └── iot_network.cpp        # HiveMQ MQTT pub/sub, JSON serialization, and Blynk virtual pin sync
```

---

## Testing and Evaluation

To verify that the system works reliably in real-world conditions, we assembled both ESP32 circuits on a breadboard and tested how the system responds as the motor goes from smooth operation, to moderate strain, to a complete mechanical jam.

1. **Startup Calibration & Normal Operation (`NORMAL`):**
   - When the system is powered on, ESP32 #1 first performs an initial calibration while the motor is still disconnected/off. During this process, it records the current sensor's zero-current reference voltage (`0 A`) and measures the resting angle of the `MPU6050` accelerometer. This allows the system to establish a baseline for both electrical current and vibration. By doing so, it can distinguish actual motor vibrations from slight tilts in the table or breadboard where the system is installed.
   - Once the motor starts running without any additional mechanical load, its current consumption remains below `1.30 A`, while its vibration level stays within the normal range of approximately `0.00–0.05 g`. ESP32 #1 continuously monitors these readings and sends them every second as JSON telemetry messages through Wi-Fi using the HiveMQ `MQTT` broker.
   - Meanwhile, ESP32 #2 receives the transmitted data, indicated by the `*` connection symbol on the LCD. As long as the readings remain within the safe operating limits, the **green LED** stays continuously ON, and the LCD displays `M:RUN  ST:NORMAL`. This indicates that the motor is operating normally and that no abnormal conditions have been detected.

   ![Normal Operating State](docs/test_normal.jpg)

2. **Moderate Mechanical Load & Early Warning (`WARNING`):**
   - To test the system's ability to detect early signs of mechanical problems, additional resistance was introduced by gently pressing against the spinning motor shaft. The motor mount was also lightly tapped to simulate increased vibration, representing conditions such as mechanical wear, loose mounting, or an unusually heavy workload.
   - As the motor experienced additional resistance, its electrical current increased into the warning range of `1.30–1.74 A`. Alternatively, the system could also trigger a warning if the measured vibration exceeded `0.35 g`.
   - At this stage, the system does not latch a critical trip because the detected condition has not yet reached a critical safety limit. Instead, it provides an early warning so that the operator can identify and address the problem before it develops into a more serious failure.
   - ESP32 #2 responds by turning off the green LED and activating the **yellow LED**. The active buzzer also produces short, periodic beeps to alert the operator. At the same time, the LCD alternates its bottom line between `M:RUN  ST:WARN!` and a message identifying the specific cause of the warning. This allows the operator to recognize both the operating condition and the reason the warning was triggered while the motor continues running.

   ![Warning State Under Load](docs/test_warning.jpg)

3. **Motor Stall Detection, Fault Latching, Remote Reset, and Power Saving (`CRITICAL` & `IDLE`):**
   - To test the system's emergency fault detection capability, the motor shaft was deliberately held completely still to simulate a mechanical jam or motor stall. This condition is particularly dangerous because a motor that continues receiving electrical power while its rotor is unable to turn draws excessive current and can quickly overheat.
   - During this test, the current increased beyond the system's critical safety threshold of `1.75 A`, reaching `1.77 A` as measured by the `ACS712` current sensor.
   - To prevent false trips caused by brief electrical fluctuations, `conditionProcessorTask` requires three consecutive critical readings before confirming an overcurrent fault. With a `50 ms` sampling interval, this represents a total confirmation period of `150 ms`. Once the condition is confirmed, the system latches an `OVERCURRENT` fault (`Motor=TRIP`) and drops the `GPIO 25` PWM control signal to `0` (ready to cut off an external driver stage when attached).
   - At the same time, ESP32 #1 publishes an urgent `retained MQTT alert` to notify ESP32 #2 of the emergency. Upon receiving the alert, ESP32 #2 activates the **red LED** with a fast flashing pattern, sounds a continuous buzzer alarm, and displays the measured current and vibration values on the LCD. During the test, the display showed `I:1.77A V:0.02g*`, followed by the `OVERCURRENT` fault message.
   - Importantly, the system keeps the `CRITICAL` fault state and alarm active even after the physical obstruction on the shaft is released. This latched fault mechanism ensures an operator cannot miss a transient stall event and must deliberately acknowledge and clear the fault. To restore normal operation, the operator manually resets the system using either the physical pushbutton connected to `GPIO 18` or the Blynk application. The pushbutton uses a hardware interrupt (`ISR`), while ESP32 #2 and Blynk send a `RESET` command through `MQTT`. Once the reset command is processed, the latched fault is cleared, the alarm turns off, and normal monitoring resumes.
   - In addition to fault protection, the system supports an `IDLE` mode when active operation is paused. When the operator presses the physical pushbutton during normal operation, the system transitions into `IDLE` mode (`STOP`), sets the `GPIO 25` PWM output to `0`, enables Wi-Fi `Modem Sleep`, and reduces the ESP32 CPU clock frequency to `80 MHz`. This keeps the nodes responsive to future commands while consuming less power during periods of inactivity.

   ![Critical Overcurrent Trip](docs/test_critical.jpg)

---

## Conclusion

*To be completed after testing and evaluation.*

---

## References

1. Espressif Systems, *ESP32 Technical Reference Manual & Arduino-ESP32 FreeRTOS Documentation*, https://docs.espressif.com/projects/arduino-esp32/
2. Allegro MicroSystems, *ACS712 Fully Integrated, Hall Effect-Based Linear Current Sensor IC Datasheet*.
3. InvenSense, *MPU-6000 and MPU-6050 Product Specification and Register Map*, Rev. 3.4.
4. HiveMQ, *Public MQTT Broker Documentation (`broker.hivemq.com`)*, https://www.hivemq.com/mqtt/public-mqtt-broker/
5. Blynk IoT Platform, *Blynk C++ Library & Virtual Pins Documentation*, https://docs.blynk.io/