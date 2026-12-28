# duren (*work in progress*)

A low-power, low-maintenance **presence sensor for the home**. Each sensor is a
small battery-powered PIR node that reports "occupied" / "clear" to a gateway
over ESP-NOW. The gateway publishes everything to MQTT with Home Assistant
auto-discovery, so each sensor appears in Home Assistant as a device on its own.

> The project started as a farm intruder detector. That version is kept on the
> [`farm`](https://github.com/aryadpram/duren/tree/farm) branch.

> **Status:** the firmware is new and has **not been tested on hardware yet**.

## How it works

```
 HC-SR501 PIR ──motion──▶ ESP-01 wakes ──ESP-NOW──▶ gateway (ESP8266) ──MQTT──▶ Home Assistant
```

- **The sensor node is fully unpowered while nothing moves.** The ESP's enable
  pin (CH_PD) is held low. Only the PIR and the regulator draw current, about
  70–100 µA in total.
- When the PIR sees motion, its output turns the ESP on through a diode. The
  firmware then holds itself on through GPIO0 (the "latch") and sends **MOTION**
  to the gateway.
- While the PIR output stays high, the ESP light-sleeps with its radio off.
  The PIR output stays high while there is movement, plus its hold time.
- When the PIR output falls, the ESP sends **CLEAR** and releases the latch,
  which cuts its own power.
- **No pairing:** the gateway uses a fixed MAC address (`firmware/include/protocol.h`).
  The node finds the gateway's Wi-Fi channel automatically and remembers it.
  New sensors appear in Home Assistant the first time they see motion.

## Sensor node

### Components
- 1x ESP-01 or ESP-01S (see the modifications below)
- 1x HC-SR501
- 1x Li-ion 18650 + holder
- 1x TP4056 USB-C module with protection (the 6-pin type with B+/B-/OUT+/OUT-)
- 1x SS14 Schottky diode
- 1x HT7333 (TO-92)
- 3x 10 µF capacitor (0805). Using 100 µF for C2 is recommended, see below.
- 2x 10 kΩ resistor (1206)
- 2x 1 kΩ resistor (1206)
- 1x toggle switch
- 1x PCB (`hardware/`) and an enclosure

The schematic, PCB and Gerber files in `hardware/` are unchanged from the farm
version (rev 1.2).

### Modifications and checks (important)
1. **CH_PD pull-up on ESP-01S modules.** Many ESP-01S boards have a pull-up of
   about 12 kΩ on CH_PD. Against the 10 kΩ pull-down R4, it leaves CH_PD
   floating around 1.5 V, so the ESP never turns off cleanly and the pair
   wastes about 150 µA. Measure CH_PD to VCC on the bare module. If you find a
   resistor, remove it, or use an original ESP-01.
2. **Remove the blue LED on ESP-01S modules** (on GPIO2). It is tied to the
   always-on 3.3 V rail and can leak current into the PIR / CH_PD path.
3. **HC-SR501 at 3.3 V.** The board feeds 3.3 V into the PIR's H/COM jumper
   pins to bypass its 5 V regulator. That hack depends on the board variant, so
   check on your modules that the H pin connects to the 3.3 V rail. The jumper
   ends up in **H (retrigger)** mode, which the firmware needs.
4. **Bigger C2.** Wi-Fi transmit bursts can exceed what the HT7333 delivers.
   Use 47–100 µF on the 3.3 V rail.
5. **Flash the ESP-01 before soldering it** (or use a socket). TX/RX are not
   broken out on the PCB.

### HC-SR501 settings
- **Jumper:** H (retrigger). This is already done by the PCB wiring.
- **Time pot:** sets how long the PIR stays high after the last motion, which
  is how long the room stays "occupied" after you leave. Fully counter-clockwise
  gives about 3 s; turning it up gives fewer, longer events. 30 s – 2 min is a
  good start for a room.
- **Sensitivity pot:** range, up to about 7 m.

### Battery life (estimate, to be measured)
| | Current | Per day |
|---|---|---|
| Idle (PIR + regulator + protection IC) | ~80 µA | ~2 mAh |
| Occupied (ESP light-sleeping) | ~0.5–1 mA | ~1 mAh per hour of presence |
| Each MOTION/CLEAR transmission | ~0.01 mAh | small |

With about 2000 mAh usable from an 18650:
- **Hallway, toilet or entrance** (a few minutes of presence a day): more than
  1 year per charge.
- **Living room** (several hours of presence a day): about 6–9 months.

**For truly zero maintenance**, leave the TP4056's USB-C plugged into any phone
charger. The cell then works as a backup battery.

### Flashing
Use an ESP-01 USB programmer with GPIO0 pulled to GND when it powers up, then:

```bash
cd firmware && pio run -e sensor -t upload
```

The build assumes 1 MB of flash (ESP-01S and newer ESP-01). For older 512 KB
ESP-01 modules, set `board = esp01` under `[env:sensor]` in `platformio.ini`.

## Gateway

Any ESP8266 board that stays powered works. The build is set up for a
**Wemos D1 mini**; change `board` under `[env:gateway]` in `platformio.ini`
for other boards.

1. Copy `firmware/include/duren_config.example.h` to `firmware/include/duren_config.h` and
   fill in your 2.4 GHz Wi-Fi and MQTT broker. The Mosquitto add-on of Home
   Assistant works.
2. Flash it:

   ```bash
   cd firmware && pio run -e gateway -t upload
   ```

3. Watch the serial monitor (`pio device monitor -e gateway`). It shows the
   Wi-Fi channel and every message received.

Keep the gateway within ESP-NOW range of the sensors. Indoors that is usually
the whole house, but thick concrete walls can limit it.

## Home Assistant

Every sensor appears automatically as a device **"duren &lt;chip id&gt;"**, with:
- **Occupancy** (binary sensor)
- **Battery low** (diagnostic)
- **Supply voltage** (diagnostic). Behind the 3.3 V regulator it only starts
  to drop once the cell is nearly empty.
- **Send attempts** (diagnostic). Higher numbers mean a weaker link to the gateway.

A sensor shows as unavailable if it hasn't reported for 7 days (configurable
in `duren_config.h`), or while the gateway is offline.

MQTT topics: `duren/<chip id>/{occupancy,voltage,battery_low,attempts,availability}`
and `duren/gateway/status`.

## Limitations
- **PIR detects motion, not stillness.** Someone sitting very still for longer
  than the PIR hold time will read as "clear". A longer hold time helps.
  Detecting people who sit still needs a mmWave radar (for example an LD2410),
  which draws about 80 mA and therefore needs mains power. That goes against
  this project's low-power goal.
- **PIR sensors also react** to pets and to fast temperature changes, such as
  sun on a surface or an AC vent.
- **ESP-NOW messages are not encrypted or authenticated.**
