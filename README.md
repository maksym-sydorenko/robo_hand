# Robo Hand

## Overview
**Robo Hand** is a project for controlling a robotic hand based on **ESP32** and servo motors.  
The goal is to build a modular system for precise finger and wrist movement control, using real-time protocols and sensor platforms.  
ESP32 provides processing power, and flexibility for integration with external devices.

![Robo Hand Prototype](img/robo_hand.jpg)

---

## Features
- Servo motor control via ESP32
- Support for real-time protocols
- Example applications for testing hand movements

---

## Repository Structure
- `HandServoCtrl/HandServoCtrl/` — PC application (WinForms)  
- `HandServoCtrl/HandLink/` — library: protocol and connection to the hand, without UI  
- `HandServoCtrl/HandLink.Tests/` — its tests  
- `hand_servo/` — low-level drivers and usage examples  
- `PROTOCOL.md` — protocol between the PC and the hand (v2)  
- `img/` — diagrams and illustrations  
- `LICENSE` — GPL-3.0 license  

---

## Installation
1. Clone the repository:
   git clone https://github.com/maksym-sydorenko/robo_hand.git

---

## Build FW
2. Open the project with ESP-IDF CMD
idf.py set-target esp32
idf.py build
idf.py flash

---

## Build SW
3. Open HandServoCtrl.sln in Visual Studio 2022 (17.8 or later, .NET 8) build and run.

Firmware and PC application must both be v2: older versions use another protocol.  

To calibrate a finger, right-click its slider and choose *Reset calibration*, then move the slider
and mark where the finger is open and where it is closed. The hand keeps this in flash.
Calibrate again if the string slips.

### Power
Five servos can draw several amperes, more than USB gives. If the application says that the supply
voltage dropped, the ESP32 is restarting: give the servos a 5 V supply of their own (3-5 A) with a
common ground. The speed limit of 90 °/s keeps the current low until then.

### Wi-Fi
1. Connect over USB and open *Wi-Fi setup*. Enter the network (2.4 GHz) and its password, press *Connect*
   and wait for "Connected".
2. Disconnect, choose *Wi-Fi* in *Config* and connect. The USB cable is not needed any more, if the
   ESP32 has another power supply.

Only the PC it was set up from can control the hand over Wi-Fi; setting it up again gives a new key.

### Phone or browser
The hand serves a web page for manual control, calibration and Wi-Fi. *Wi-Fi setup* shows its password.
- In your network: open the address that *Wi-Fi setup* shows.
- Without a network: join the hand's own one, `RoboHand-XXXX`, with the same password and open
  `http://192.168.4.1`. It opens 30 s after the network is lost, or at once with *Own network only*.

USB has priority over the PC on Wi-Fi, and that over the web page: disconnect the PC application first.
The page uses plain HTTP: do not make it reachable from the internet.

---

## Tests
- PC: `dotnet test HandServoCtrl/HandServoCtrl.sln`
- Firmware logic, on the PC: see the command at the top of `hand_servo/test/test_host.c`

![System Diagram](img/robo_hand_cntrl.jpg)
