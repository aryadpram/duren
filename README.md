# duren (*work in progress*)
The goal of this project is to build a cost-effective presence sensor for my house. It is designed to run on a battery for a long time, making low-power consumption and low maintenance a priority.

This project started as a thief detector for a farm, that version is in the [farm](https://github.com/aryadpram/duren/tree/farm) branch.

**Note:** the new firmware compiles but has not been tested on real hardware yet.

## Features
- Detects human movement using PIR sensors.
- Runs on a battery, the ESP is completely off when there is no motion.
- Shows up in Home Assistant by itself.
- Designed for easy maintenance with minimal intervention.
- and more as i continue to complete and refine this project

## Required Components
### Hardware:
- 1x ESP01S
- 1x HC-SR501
- 1x Li-Ion 18650
- 1x Battery Holder
- 1x TP4056 (USB-C, with OUT+ and OUT- pins)
- 1x Diode (SS14)
- 1x HT7333 (TO92)
- 3x 10 µF Capacitor (SMD 0805)
- 2x 10 kΩ Resistor (SMD 1206)
- 2x 1 kΩ Resistor (SMD 1206)
- 1x Slide Switch (MSK-12D19)
- 1x 2x4 Female Header (optional, so the ESP01S can be removed)
- 1x 3D Printed Case (file we be made avalaible soon)
- 1x PCB (file is avalaible in the hardware folder)
- 1x Long O-ring
- and more as i continue to complete and refine this project
### Backend
- 1x ESP8266 board for the receiver (I use the settings for a Wemos D1 Mini)
- 1x USB charger for the receiver
- MQTT broker (e.g., Mosquitto)
### Front End
- Home Assistant

## Installation & Setup
### Hardware:
All of the soldering is on the bottom side of the PCB. The battery holder covers everything, so it has to be the last one.

#### 1. Prepare the modules
- ESP01S: some of them have a pull-up resistor (around 12 kΩ) on CH_PD. Measure between CH_PD and VCC, if there is one then remove it. If not, the ESP might never turn off.
- ESP01S: remove the blue LED, it can leak current. If you use the older ESP01, remove the red power LED too because it is always on.
- HC-SR501: remove the jumper cap. The PCB powers it with 3.3V from the H pin, so check that the H pin is connected to the 3.3V output of the regulator on the module. If it is not, this PCB won't work with that module.
- Upload the sender code to the ESP01S now, the PCB has no pins for uploading (see Firmware).

#### 2. Solder the small components (bottom side)
| Part | Value | Note |
|---|---|---|
| R1 | 10 kΩ | |
| R2 | 1 kΩ | The one closer to the ESP01S pins |
| R3 | 1 kΩ | |
| R4 | 10 kΩ | The one right next to R2, further from the ESP01S pins |
| C1, C3 | 10 µF | |
| C2 | 10 µF | 47 µF is better if you have it, WiFi needs a lot of current for a short time |
| D1 | SS14 | The stripe faces away from the edge of the PCB |

The R2 and R4 labels overlap on the PCB, so be careful not to swap them.

#### 3. Solder the modules (top side)
- HT7333 (PS1): follow the shape on the PCB and keep it as low as possible, the ESP01S sits on top of it.
- Slide switch (SW1)
- TP4056 (CH1): the USB port faces the outside of the PCB.
- ESP01S (MCU1): the pins are next to the edge with the switch, the antenna points to the other edge.
- HC-SR501 (SENSOR2): the white dome faces up. Solder both the VCC/OUT/GND pins and the H/COM/L pins.

#### 4. Test before putting the battery
- Check with a multimeter that 3.3V and GND are not shorted.
- Plug in the USB and turn on the switch.
- Measure the output of the HT7333, it should be around 3.3V.
- Wait 1 minute for the PIR to warm up, then don't move in front of it.
- Measure CH_PD, it should be close to 0V without motion. If it is around 1.5V, there is still a pull-up resistor on the ESP01S.

#### 5. Solder the battery holder (bottom side)
- \+ is on the HC-SR501 side, - is on the TP4056 side.
- Cut the pins under the holder short so nothing touches it.
- Unplug the USB, then put in the battery. Don't put it in backwards!
- If it doesn't turn on, plug in the USB once to wake up the TP4056.

#### 6. Adjust the HC-SR501
- Time: how long it stays on after the last motion. 30 seconds to 2 minutes is good for a room.
- Sensitivity: how far it can detect, up to around 7 meters.

#### 7. Case
- Print the case
- Put o-ring on the edges
- Assemble

### Firmware
There is only one code for both, `#define SENDER` in `firmware/src/main.cpp` chooses which one to use.

Sender (ESP01S), connect GPIO0 to GND when uploading:
```bash
cd firmware && pio run -e esp01 -t upload
```
Receiver (Wemos D1 Mini), comment `#define SENDER` first:
```bash
cd firmware && pio run -e d1_mini -t upload
```
If you use an older ESP01 with 512 KB flash, change `esp01_1m` to `esp01` in `platformio.ini`.

### Backend
- Change the MQTT parameters in `firmware/src/main.cpp`, then upload the receiver code. Don't push your password to GitHub.
- Connect to the "Gateway Duren" WiFi from your phone and choose your home WiFi (2.4 GHz only).
- Done, the sender finds the receiver by itself.
### Front End
- Add the MQTT integration in Home Assistant.
- Move in front of the sensor, it will show up as "duren" followed by its ID.

## Battery Life
This is only an estimate, I haven't measured it yet.
- Hallway: around 1 year
- Living room: around 6-9 months
- If you leave the USB plugged in, there is no need to recharge.

## Limitations
- PIR only detects movement, if you sit still for too long it will think that nobody is there.
- Pets and sudden temperature changes can also trigger it.
