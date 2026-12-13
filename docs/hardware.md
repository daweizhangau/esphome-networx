# Hardware and wiring

> ⚠️ Work on the panel with **mains and the backup battery disconnected**, and only if you are
> competent with low-voltage wiring. Opening the panel or adding a module may affect the
> installer's warranty or service agreement. Wiring mistakes can damage the panel or the ESP.
> Bench test the board before connecting it to a live system. You do this at your own risk.

The ESP32 joins the keypad bus through a small interface board with three parts: a receive
divider, an open-collector transmit stage and a power supply. Nothing on the panel is modified:
the board connects to the same POS, COM and DATA terminals as a keypad.

![Interface schematic](bus-interface-schematic-rev5-esp32.png)

([PDF](bus-interface-schematic-rev5-esp32.pdf))

## The bus

| Terminal | What it is |
|---|---|
| **POS** | about +13.8 V from the panel (backed by its battery) |
| **COM** | panel ground (0 V) |
| **DATA** | the keypad bus. It idles **high** (about 13 V, pulled up inside the panel); modules send by pulling it low |

About 3900 baud, 9 data bits. Every module shares these three wires, wired in parallel with the
keypads.

## Parts

| Ref | Part | Notes |
|---|---|---|
| U1 | ESP32 board (e.g. ESP32-WROOM-32U with external antenna) | any ESP32 with GPIO16 and GPIO17 free |
| R1 | 33 kΩ | receive divider, top |
| R2 | 10 kΩ | receive divider, bottom (13 V → about 3 V) |
| C1 | 1 nF | filters spikes on the receive line |
| D1, D2 | 1N4740 (10 V zener) used as plain clamp diodes | D1 stripe toward 3.3 V, D2 stripe toward the signal node. Do **not** use 3.3 V or 3.6 V zeners: they leak and distort the signal |
| R3 | 1 kΩ | series resistor into GPIO16 |
| Q1 | 2N3904 NPN | pulls DATA low to transmit |
| R4 | 4.7 kΩ | GPIO17 to Q1 base |
| R7 | 47 kΩ | Q1 base to ground: keeps the bus free while the ESP boots |
| R9 | 100 Ω | in series with Q1's collector, limits the current into DATA |
| F1 | 250–500 mA fuse (or polyfuse) | on POS |
| C2, C3 | 100 µF 25 V electrolytic, 100 nF ceramic | supply decoupling |
| — | buck converter to 5 V, then an AMS1117-3.3 regulator | or one buck module straight to 3.3 V |
| — | 3-way connector or screw terminal | to the panel's POS / COM / DATA |

## Wiring

1. **Receive (DATA → GPIO16).** DATA → R1 → node. Node → R2 → COM, node → C1 → COM. Clamp the node
   with D1 to 3.3 V and D2 to COM. Node → R3 → GPIO16.
2. **Transmit (GPIO17 → DATA).** GPIO17 → R4 → Q1 base, with R7 from the base to COM. Q1 emitter →
   COM. Q1 collector → R9 → DATA. GPIO17 high turns Q1 on and pulls DATA low, so the firmware uses
   `tx_pin: {number: GPIO17, inverted: true}`.
3. **Power.** POS → F1 → C2/C3 → buck converter → 3.3 V regulator → ESP32 3.3 V pin.
4. **Ground.** Panel COM, the converter grounds and the ESP32 GND are one common wire.

Never connect an ESP32 pin to DATA directly: the bus runs at about 13 V.

## Before connecting it to the panel

1. Power the board from a 12 V bench supply and check 3.3 V at the ESP32.
2. Flash the firmware once over USB, with `tx_pin` left out (receive only). Later updates go over Wi-Fi.
3. With DATA tied high through about 2 kΩ to 12 V, check that GPIO16 reads about 3 V, and that DATA stays high while the ESP boots and while GPIO17 is off.

## Connecting to the panel

1. Disconnect mains and the battery.
2. Connect POS, COM and DATA to the panel's keypad terminals, alongside the existing keypads.
3. Reconnect power. In the ESP log you should see packets and **Bus connected** turning on.
4. Add `tx_pin`, flash over Wi-Fi, then enrol the ESP as described in the README ([Enrol the ESP on the panel](../README.md#enrol-the-esp-on-the-panel)).

Mount the board inside the panel enclosure, so the bus wiring stays protected by the panel's own
box tamper.
