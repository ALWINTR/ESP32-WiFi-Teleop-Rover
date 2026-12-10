# Complete Wiring & Hardware Guide: ESP32 + L298N Robot Car

This guide details the complete pin mappings, contiguous pin bus layout from **D14 to D32**, power distribution, and continuous drive configuration for the **ESP32 Wi-Fi Robot Car**.

---

## 1. Physical Pin Layout: The D14-to-D32 Contiguous Bus

On standard 30-pin and 38-pin ESP32 DevKit boards, these 6 pins sit in an unbroken sequence along the edge:

```
        ESP32 DevKit Board Edge
 +-----------------------------------+
 |  [VIN]  [GND]  [13]  [12]         |
 |                                   |
 |  [D14]  -->  ENA  (Left Motor Speed PWM)
 |  [D27]  -->  IN1  (Left Motor Dir 1)
 |  [D26]  -->  IN2  (Left Motor Dir 2)
 |  [D25]  -->  IN3  (Right Motor Dir 1)
 |  [D33]  -->  IN4  (Right Motor Dir 2)
 |  [D32]  -->  ENB  (Right Motor Speed PWM)
 |                                   |
 |  [35]   [34]   [VN]  [VP]  [EN]   |
 +-----------------------------------+
```

### Complete Pin Connections Table

| L298N Driver Pin | Function | ESP32 Pin | Notes / Hardware Action |
| :--- | :--- | :--- | :--- |
| **ENA** | Motor A (Left) PWM Speed | **GPIO 14 (D14)** | **Remove black jumper cap** on L298N |
| **IN1** | Left Motor Direction 1 | **GPIO 27 (D27)** | Digital logic HIGH/LOW |
| **IN2** | Left Motor Direction 2 | **GPIO 26 (D26)** | Digital logic HIGH/LOW |
| **IN3** | Right Motor Direction 1 | **GPIO 25 (D25)** | Digital logic HIGH/LOW |
| **IN4** | Right Motor Direction 2 | **GPIO 33 (D33)** | Digital logic HIGH/LOW |
| **ENB** | Motor B (Right) PWM Speed | **GPIO 32 (D32)** | **Remove black jumper cap** on L298N |
| **GND** | Ground (Common) | **GND** | **Must connect to ESP32 GND and Battery (-)** |
| **+5V** | Regulated 5V Output | **VIN (or 5V)** | Powers ESP32 directly from 2x 18650 pack |

---

## 2. Power Distribution & The 5V Jumper Rule

```
               [ 5V Regulator Jumper ]
               [ * * ]  <-- KEEP THIS JUMPER PLACED ON!
        [+12V]  [GND]  [+5V]
          |       |      |
          |       |      +---> Powers ESP32 VIN (5V Input)
          |       +----------> Battery (-) Negative & ESP32 GND (Shared Ground)
          +------------------> Battery (+) Positive (7.4V - 8.4V from 2x 18650)
```

1. **Powering with 2x 18650 Li-ion Batteries (7.4V - 8.4V):**
   - **Keep the 5V jumper installed** on the L298N module.
   - The onboard 78M05 linear regulator converts the ~7.4V battery input down to a clean 5V output at the `+5V` terminal.
   - Run a wire from the `+5V` terminal directly to the ESP32 `VIN` pin.
2. **Common Ground:**
   - Connect the Battery Negative (`-`), the L298N `GND` terminal, and the ESP32 `GND` pin together. Without common ground, signal references float and motors will fail or stutter.

---

## 3. Continuous Mode Operation

- **Continuous Mode (Default)**:
  - Tap any direction (`▲ FWD`, `▼ REV`, `◀ LEFT`, `▶ RIGHT`, or diagonals).
  - The robot begins moving and **continues running autonomously**.
  - You do NOT need to keep your finger held on the screen.
  - Tap `⏹ STOP` (or press Space on keyboard) to halt the motors immediately.
- **Momentary Mode (Hold-to-run)**:
  - You can toggle to Momentary mode anytime using the top mode switch bar in the Web UI.


---

## 4. Hardware Anti-Reset Tip (Brownout Prevention)

If you are using low-cost or depleted batteries, sudden motor speed changes can pull battery voltage down for a few milliseconds:
1. **Decoupling Capacitor**: Solder or insert a **100µF – 470µF electrolytic capacitor** directly between the ESP32 `VIN` and `GND` pins (observing polarity: stripe to GND). This buffers the microsecond power dips.
2. **Firmware Fix (Included)**: The sketch automatically disables the internal ESP32 brownout detector and implements a soft-start PWM ramp so the battery never experiences inductive shock loads during speed adjustment!