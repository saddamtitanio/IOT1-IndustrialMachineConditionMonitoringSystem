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

To address this, our group built an Industrial Machine Condition Monitoring System that monitors and protects a 3–6 V DC gear motor in real time using two ESP32 DevKit V1 boards and FreeRTOS. Instead of using a mechanical relay, ESP32 #1 drives the motor through an **L298N H-bridge motor driver module** powered by an external **7.4 V (2 × 18650)** battery pack (with one motor lead wired in series through the ACS712 sensor's screw terminals), allowing motor speed to be regulated via `1 kHz` LEDC PWM on `GPIO 25` and physically cut off immediately when a critical fault occurs.

The system is divided into two physical ESP32 nodes:
- **Sensor & Motor Node (ESP32 #1):** Reads motor current using an ACS712 current sensor wired in series with the DC motor and measures 3-axis vibration using an MPU6050 accelerometer/gyroscope. It evaluates operating conditions in real time, drives the L298N `IN1` input via PWM on `GPIO 25`, and immediately shuts off motor power when a critical fault latches.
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
| ESP32 DevKit V1 | 2 | — | ESP32 #1 (`sensor_node`) handles sensors and L298N motor control; ESP32 #2 (`monitor_node`) handles LCD, alerts, pushbutton input, and Blynk sync. |
| L298N Motor Driver + 2×18650 Battery Pack (7.4 V) | 1 | `GPIO 25` (`IN1`, ESP32 #1) | Switches and regulates external 7.4 V motor power using 1 kHz LEDC PWM (`duty 200/255`), isolating stall currents from the ESP32 3.3 V rail and physically cutting off motor power on `STOP` or `CRITICAL` trips (`IN2` tied to `GND`, `ENA` enabled). |
| DC Gear Motor (3–6 V) | 1 | — (`L298N OUT1/OUT2`) | Driven by the L298N output terminals with one motor lead routed in series through the ACS712 `IP+`/`IP-` screw terminals. |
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

![Blynk Dashboard](docs/blynk_dashboard.png)

### 4. Operating States & Protection Thresholds

The system classifies motor health into four operating states based on calibrated physical thresholds:

| State | Condition | Action Taken |
| :--- | :--- | :--- |
| `IDLE` | System is manually stopped (`STOP`) via pushbutton or Blynk and no fault is latched. | `GPIO 25` PWM is set to `0` (L298N physically turns motor OFF), green LED blinks slowly, buzzer is OFF, and Modem Sleep (`80 MHz`) power-saving measures are enabled. |
| `NORMAL` | Current `< 1.30 A` and vibration `< 0.35 g` (unloaded bench baseline is typically `0.00–0.05 g`; `0.05–0.34 g` remains `NORMAL` headroom for minor table/mount vibration). | `GPIO 25` outputs 1 kHz PWM (`duty 200/255`) so the L298N drives the motor smoothly, green LED stays solid ON, and buzzer stays OFF. |
| `WARNING` | Current `>= 1.30 A` (up to `1.74 A`) or vibration `>= 0.35 g` (up to `0.79 g`). | Motor continues running, yellow LED turns ON, LCD alternates fault warning text, and buzzer beeps periodically. |
| `CRITICAL` | Current `>= 1.75 A` or vibration `>= 0.80 g` for 3 consecutive samples (`150 ms`). | Fault latches (`Motor=TRIP`), `GPIO 25` PWM drops to `0` so the L298N immediately shuts off motor power, red LED blinks rapidly, buzzer sounds continuously, and retained MQTT/Blynk alerts stay locked active until a manual `RESET` command is received. |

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

### 1. Startup Calibration & Normal Operation (`NORMAL`)

- When the system is powered on, ESP32 #1 performs an initial calibration while the motor is turned off. It records the current sensor's zero-current reference voltage (`0 A`) and measures the resting angle of the `MPU6050` accelerometer. These measurements establish baseline values for current consumption and vibration. This allows the system to distinguish actual motor vibrations from external movements, such as slight tilts of the table or breadboard where the system is installed.

- Once the motor starts running without any additional mechanical load, its current consumption remains below `1.30 A`, while its vibration level stays within the normal range of approximately `0.00–0.05 g` (with any value below `0.35 g` classified as `NORMAL` to allow safe headroom for minor surface vibrations). ESP32 #1 continuously monitors these values and sends them every second as JSON telemetry messages over Wi-Fi through the HiveMQ `MQTT` broker.

- ESP32 #2 receives the transmitted data, indicated by the `*` connection symbol on the LCD. As long as all measurements remain within their safe operating limits, the **green LED** stays ON, and the LCD displays `M:RUN ST:NORMAL`. This indicates that the motor is running normally and that the system has not detected any abnormal conditions.

![Normal Operating State](docs/test_normal.jpg)

### 2. Moderate Mechanical Load & Early Warning (`WARNING`)

- To test the system's ability to detect early signs of mechanical problems, additional resistance was introduced by gently pressing against the rotating motor shaft. The motor mount was also lightly tapped to simulate increased vibration. These tests represent potential real-world conditions such as mechanical wear, loose mounting, or excessive workloads.

- When additional resistance was applied, the motor's current consumption increased into the warning range of `1.30–1.74 A`. The system can also trigger a warning if the measured vibration exceeds `0.35 g`.

- At this stage, the system does not trigger a critical shutdown because the measurements have not yet exceeded the critical safety limits. Instead, it activates an early warning to notify the operator of potentially abnormal operating conditions before they develop into more serious problems. The motor is allowed to continue running while the warning is active.

- In response, ESP32 #2 turns OFF the green LED and activates the **yellow LED**. The active buzzer produces short, periodic beeps to alert the operator. Meanwhile, the LCD alternates its bottom line between `M:RUN ST:WARN!` and a message identifying the specific cause of the warning. This allows the operator to understand both the motor's current operating state and the condition that triggered the warning.

![Warning State Under Load](docs/test_warning.jpg)

### 3. Motor Stall Detection, Fault Latching, Remote Reset, and Power Saving (`CRITICAL` & `IDLE`)

- To test the system's emergency protection, the motor shaft was deliberately held stationary to simulate a mechanical jam or motor stall. This condition is potentially dangerous because a motor that continues receiving electrical power while its shaft is unable to rotate can draw excessive current and overheat.

- During this test, the current consumption exceeded the critical safety threshold of `1.75 A`, reaching `1.77 A` according to the `ACS712` current sensor.

- To prevent false alarms caused by temporary electrical fluctuations, `conditionProcessorTask` requires three consecutive critical readings before confirming an overcurrent fault. Since the sampling interval is `50 ms`, the system takes a total of `150 ms` to confirm the condition. Once confirmed, it latches an `OVERCURRENT` fault, changes the motor state to `TRIP`, and sets the `GPIO 25` PWM output to `0` so the L298N motor driver immediately cuts off electrical power to the motor.

- At the same time, ESP32 #1 publishes an urgent `retained MQTT alert` to notify ESP32 #2 of the fault. Upon receiving this alert, ESP32 #2 activates the **red LED** with a rapid flashing pattern and sounds a continuous buzzer alarm. The LCD also displays the measured current and vibration values. During testing, the readings appeared as `I:1.77A V:0.02g*`, followed by the `OVERCURRENT` fault message.

- The system keeps the `CRITICAL` state, motor cutoff, and alarm active even after the physical obstruction is removed. This mechanism, known as **fault latching**, ensures that the motor cannot restart unexpectedly and that the operator is aware of the incident even after the jam clears.

- To restore normal operation, the operator can reset the system using either the physical pushbutton connected to `GPIO 18` or the Blynk application. The physical pushbutton uses a hardware interrupt (`ISR`), while reset commands from ESP32 #2 and Blynk are transmitted through `MQTT`. Once the `RESET` command is processed, the system clears the latched fault, turns off the alarm, and restarts the motor.

- Besides emergency protection, the system also supports an `IDLE` mode for periods when the motor is not actively operating. When the operator presses the physical pushbutton during normal operation, the system transitions into `IDLE` mode (`STOP`) and sets the `GPIO 25` PWM output to `0` to turn off the motor via the L298N. It then enables Wi-Fi `Modem Sleep` and reduces the ESP32 CPU clock frequency to `80 MHz`. These power-saving measures reduce energy consumption while keeping the ESP32 nodes responsive to incoming commands.

![Critical Overcurrent Trip](docs/test_critical.jpg)

---

## Conclusion

The testing demonstrates that the developed motor monitoring and protection system can identify different operating conditions in real time and respond accordingly. During normal operation, the system continuously monitors motor current and vibration to ensure that both remain within acceptable limits. When moderate mechanical resistance or abnormal vibration is detected, it activates the `WARNING` state to inform the operator early without unnecessarily interrupting motor operation. However, when a critical condition such as a motor stall causes excessive current consumption, the system confirms the fault within `150 ms` and immediately cuts off motor power through the L298N driver to prevent potential overheating or damage.

The integration of dual-ESP32 FreeRTOS multitasking, `ACS712` current sensing, `MPU6050` vibration detection, and `MQTT` communication through the HiveMQ broker allows the system to perform both local supervision and remote cloud synchronization. Through ESP32 #2, operators receive real-time LCD status updates and visual or audible alerts, while the single interrupt-driven pushbutton and Blynk dashboard provide convenient ways to stop, start, and reset the machine remotely. Furthermore, the latched fault mechanism ensures that the motor remains safely locked off after a critical event until deliberate operator intervention occurs.

Overall, the system demonstrates a practical IoT-based machine condition monitoring and protection solution combining real-time condition classification, early fault warnings, automatic L298N emergency shutoff, wireless `MQTT`/Blynk integration, and `Modem Sleep` power-saving measures.

---

## References

1. Espressif Systems, *ESP32 Technical Reference Manual & Arduino-ESP32 FreeRTOS Documentation*, https://docs.espressif.com/projects/arduino-esp32/
2. Allegro MicroSystems, *ACS712 Fully Integrated, Hall Effect-Based Linear Current Sensor IC Datasheet*.
3. InvenSense, *MPU-6000 and MPU-6050 Product Specification and Register Map*, Rev. 3.4.
4. HiveMQ, *Public MQTT Broker Documentation (`broker.hivemq.com`)*, https://www.hivemq.com/mqtt/public-mqtt-broker/
5. Blynk IoT Platform, *Blynk C++ Library & Virtual Pins Documentation*, https://docs.blynk.io/