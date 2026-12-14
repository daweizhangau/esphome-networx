# esphome-networx

ESPHome component for **Caddx / Interlogix / GE NetworX** and **Hills Reliance** alarm panels
(NX-4, NX-6, NX-8, Hills Reliance R8 / R12 / R128).

An ESP32 joins the panel's keypad bus as one more module. Your panel, keypads, wired sensors,
sirens and backup battery keep working exactly as before. The ESP adds:

- **Your existing smart-home sensors become real alarm zones**: Zigbee, Z-Wave, Wi-Fi or any other Home Assistant sensor can feed a panel zone, so the panel arms, delays, alarms and sounds its sirens for it like a wired zone. No proprietary sensors to buy, and no extra wiring: zones are reported through the panel's own wireless receiver. **Voting** cuts false alarms: a zone trips only when at least N of its sensors fire within X seconds (for example the front door plus the hallway PIR), and an offline sensor shows up as trouble instead of silently leaving a gap. These sensors are less reliable than wired ones, so use them to add coverage, not to replace it (see [Safety first](#safety-first)).
- **Your alarm sensors work for the whole smart home**: every wired and wireless sensor on the panel shows up in Home Assistant as an ordinary sensor, armed or not, so the PIRs and door contacts you already paid for can drive lights, occupancy, heating or any automation. Add a motion helper to a zone and it stays on for a set time after the last movement, ready for "lights on while someone is here". It works both ways with the feature above: your smart-home sensors guard the house, and your alarm sensors run the house.
- **Panel setup in YAML, not keypad programming**: write each zone's type and area in your ESPHome config, type the installer code once in Home Assistant, press **Apply zone setup**, and the ESP programs the panel. It only writes what differs, and your config doubles as a record of how the panel is set up. Today this covers zone type and area for zones 1–16; see [Panel setup from YAML](#panel-setup-from-yaml).
- **Virtual keypad**: arm away, arm stay and disarm from Home Assistant. Codes are checked by the panel itself.
- **Live status**: every zone, tamper, low battery, bypass, troubles, mains power, panel battery and the panel's event log.
- **Automatic clock sync**: the panel clock is corrected only when it drifts (including daylight saving changes).
- **Home Assistant sirens follow the panel**: each siren's melody, volume and duration are set before it sounds, and put back afterwards. A separate chime profile plays when the panel chimes.
- **Bus device overview**: declare the modules already on your bus; the component avoids their addresses and shows whether each one answers.

> **Status:** works on a Hills Reliance R8 (enrol, status, arm/disarm, chime, bypass, clock sync, event log).
> Virtual zones are reported to the panel as wireless receiver zones with no extra wiring: shared
> with an enrolled receiver (tested with zones 1 and 4), or with the ESP acting as the receiver
> when there is none (enrolment tested, zone reports not yet). The panel's zone type and area can
> be set from Home Assistant with the installer code. See [Virtual zones](#virtual-zones).

> **Not affiliated with any panel maker.** This is an independent, unofficial project, worked out
> by observing the traffic on the panel's own keypad bus. It is not affiliated with, endorsed by or
> supported by Hills, Caddx, Interlogix, GE, UTC, Carrier or any other owner of the NetworX or
> Hills Reliance products. Those names and model names are trademarks of their respective owners
> and are used only to say which panels this works with. No manufacturer firmware, documents or
> logos are included.

## Safety first

Read this before relying on it.

- **This is not a certified alarm product** and not a replacement for professional monitoring. Everything here is provided **as is, without warranty of any kind**, and you use it **at your own risk** (see the [licence](LICENSE)). The authors accept no liability for break-ins, missed or false alarms, damage or other loss. Test every function on your own system.
- **Check your obligations first.** Adding a module to the panel or changing its programming may affect the installer's warranty or service agreement, a monitoring contract, or your home insurance, especially if the insurer requires a professionally installed or certified system. In some places, work on security systems or on mains wiring must be done by a licensed person. Check before you install.
- **The panel stays in charge.** Arming, entry/exit delays, sirens and the backup battery are handled by the panel, as before. If the ESP, Wi-Fi or Home Assistant fails, the wired system keeps working.
- **Anything that goes through Home Assistant depends on Wi-Fi, Home Assistant and the radio network.** Virtual zones and Home Assistant sirens stop working when any of those is down, during a power cut (unless they are on a UPS), or when a burglar jams or cuts them. Treat them as extras on top of the wired system, never as its only protection.
- **Wired vs wireless/Zigbee sensors.** Wired sensors on the panel are supervised by the panel and run from its backup battery. Zigbee, Wi-Fi and 433 MHz sensors run on batteries, can drop off the network, can be jammed, and report through more hops. For entry doors and main paths use wired sensors (or the panel's own supervised wireless). Use Home Assistant sensors to add coverage, and use voting (`min_sensors`) to cut false alarms.
- **Sirens through Home Assistant are best effort.** Zigbee sirens may take seconds to react, may miss a command, and their battery may be flat. Keep at least one wired siren on the panel.
- **Home Assistant needs permission to run actions for the ESP.** In Home Assistant go to *Settings → Devices & services → ESPHome → your device → Configure* and turn on **"Allow the device to perform Home Assistant actions"**. Without it, Home Assistant sirens silently do nothing.
- **Your codes.** Codes typed into the Home Assistant alarm panel are sent to the panel for checking and are never stored. The installer code is never compiled into the firmware. For zone setup you type it into the **Installer code** password field; it is held in memory for one run only, used only while disarmed, and wiped after use, after 10 minutes or on reboot. It is never logged (the packet log masks codes).
- **Treat the ESP as part of the alarm.** The keypad bus has no security of its own, and the ESP is trusted by the panel like a keypad. Protect it with an API encryption key and an OTA password, mount it inside the panel enclosure, and treat Home Assistant admin access as alarm access.
- **Panic functions are not offered**, because the function numbers are not confirmed and a panic sends a real alarm.
- **Monitored panels**: every clock change and every command is logged and, if the panel is monitored, reported to the monitoring company. Tell them before connecting, and raise `max_drift`.
- **Programming changes are yours.** Zone setup writes to the panel only after you type the installer code, and only the zone settings in your YAML. Note the panel's current settings (the ESP logs them) before the first Apply, so you can restore them.
- **Work safely on the panel**: disconnect mains and the battery before wiring, and have the installer code at hand. The bus interface must pull the DATA line low through a transistor; never connect an ESP pin to the bus directly.

## Hardware

The ESP32 needs a small interface board: a voltage divider from DATA to an input pin, a transistor
that pulls DATA low from an output pin, and a 13.8 V → 3.3 V supply from the bus POS/COM. No changes
to the panel itself. Parts list, schematic, wiring and bench test: [docs/hardware.md](docs/hardware.md).

Bus facts this component relies on: about 3900 baud, 9 data bits (the 9th marks the first byte of
a packet), the bus idles high and modules transmit by pulling it low, and packets end in a
Fletcher-16 checksum.

## Install

```yaml
external_components:
  - source: github://daweizhangau/esphome-networx
    components: [networx]
```

Two example configurations:

- [examples/minimal.yaml](examples/minimal.yaml): alarm panel, zones and status. Start here.
- [examples/full.yaml](examples/full.yaml): every feature, including virtual zones with voting, Home Assistant sirens, clock sync and panel setup from YAML.

### Enrol the ESP on the panel

1. Pick a free `address` for the ESP. The R8 only enrols addresses 8–35 and 192–255, and **in the 8–35 range it enrols only the first module that answers** (lowest address first). If you already have a wireless receiver or expander there, the ESP must not use that range: it would push the existing module off the panel. The default, **193**, is in the keypad range, where the scan enrols every module: on the author's R8 it enrolled alongside the touchscreen (192) and the wireless receiver (35).
2. Flash the ESP and wire it to the bus.
3. Enter installer programming, then exit. On NetworX LED keypads that is `*8` + installer code (default 9713); on a Hills Reliance touchscreen use its settings/programming menu with the installer code. The panel scans the bus on exit and enrols the ESP. **Enrolled on panel** turns on.
4. **Check that your other modules survived the scan.** On the author's R8 the wireless receiver dropped off the panel after the ESP was enrolled, so wireless sensors silently stopped reporting. Declare your modules under `bus_devices`: the component warns when one stops answering. If one did, enter and exit programming again.
5. From then on the panel supervises the ESP. If it is offline for long, the keypad shows an expander trouble.

To remove it: unplug the ESP, then enter and exit installer programming again.

## Configuration

```yaml
networx:
  rx_pin: GPIO16
  tx_pin: { number: GPIO17, inverted: true }
  address: 193
```

| Option | Default | Meaning |
|---|---|---|
| `rx_pin` | required | Input from the DATA divider |
| `tx_pin` | none | Output to the transistor that pulls DATA low. Without it the ESP only listens |
| `address` | 193 | The ESP's own module address |
| `transmit` | true with `tx_pin` | Set false to listen only |
| `zone_count` | highest zone used, at least 8 | Zones shown in "Open zones" and "Troubles" |
| `zones` | | Zone sensors, see below |
| `user_names` | | Names for user numbers in events |
| `bus_devices` | | Modules already on the bus, see below |
| `clock_sync` | | See below |
| `virtual_zones` | | See below |
| `ha_sirens` | | See below |
| `read_event_log` | true | Read new entries from the panel's event log |
| `log_packets` | false | Log every bus packet (PINs masked); for troubleshooting |

### Zones and motion helpers (alarm sensors for automations)

```yaml
  zones:
    - zone: 1
      name: Lounge
      device_class: motion
      motion:                 # optional second sensor for lights
        name: Lounge motion (lights)
        off_delay: 2min       # stays on 2 min after the last movement; each movement restarts it
```

Every entry under `zones` and `virtual_zones` also gets a **bypass switch** ("Lounge bypass"), so
you don't have to add one. Rename it with `bypass: {name: ...}` or leave it out with `bypass: false`.

`zones` entries accept every ESPHome binary sensor option. The panel reports zones whether or not
it is armed, so the motion helper works all the time. Any `binary_sensor: platform: networx`
also accepts `off_delay:`.

### Bus devices

```yaml
  bus_devices:
    - { address: 192, name: Touchscreen keypad, type: keypad }
    - { address: 35, name: Wireless receiver, type: wireless_receiver }
```

Types: `keypad`, `wireless_receiver`, `zone_expander`, `output_expander`, `communicator`, `other`.
The configuration is refused if the ESP's `address` clashes with a declared device. At run time
the component watches the panel's polls: a declared device that stops answering is logged, and an
undeclared device that answers is logged with its address so you can add it. A `bus_device:`
binary sensor shows whether a device answers.

Tip: DIP switch tables found online do not always match. On the author's R8 the 433 MHz receiver
(DIP 1 on) answers at 35, not at the 33 that some sources give. The log tells you the real address.

### Clock sync

```yaml
time:
  - platform: homeassistant
    id: ha_time

networx:
  clock_sync:
    time_id: ha_time
    max_drift: 10s      # default 10 s (at least 30 s on panels without settable seconds)
    min_interval: 1h    # at most one sync per hour for slow drift
    # timezone: Australia/Melbourne   # default: the time zone of the computer that builds the firmware
```

The panel clock follows the `timezone` fixed at build time, not the ESP's runtime time zone.
Home Assistant and other API clients can push a time zone to the ESP while it runs (one pushed
UTC during testing); ignoring that keeps the panel on local time, including daylight saving.

Every 10 seconds the component compares the panel clock with the time source. It syncs only after
three checks in a row are more than `max_drift` off. A jump of 10 minutes or more (daylight saving,
power loss) is fixed straight away; slow drift is fixed at most once per `min_interval`. Nothing
is written while the clock is right, so the event log only gets a "clock set" entry when needed.

On the Hills Reliance R8 the seconds are set too, so after a sync the panel is within about a
second of real time. Other NX v2 panels only accept hours and minutes over the bus and keep
counting their own seconds, so a sync there lands within 30 seconds, and `max_drift` is treated
as at least 30 s. The `clock_drift` sensor shows the current difference. The **Sync panel clock** button syncs at once.
Clock writes are only sent to NX v2 family panels (panel id 10–14), which includes the R8.

### Virtual zones

```yaml
  virtual_zones:
    - zone: 9
      name: Hallway (Zigbee)
      device_class: motion
      entities:                    # Home Assistant entities
        - binary_sensor.hallway_motion_1
        - binary_sensor.hallway_motion_2
      sensors: [some_esphome_binary_sensor]   # optional ESPHome binary sensors
      min_sensors: 2               # how many must agree
      window: 30s                  # ... within this time
      unavailable: trouble         # trouble | fault | ignore
      relay: spare_zone_relay      # optional: an ESPHome switch that closes a spare zone input
```

The zone faults when at least `min_sensors` different sensors were active within `window` of each
other. A sensor counts as active while it is on and for `window` after it turns off.

Each virtual zone creates a binary sensor with the voted result and a **trouble** sensor. Trouble
turns on when any listed sensor is unavailable (flat battery, dropped off Zigbee, Home Assistant
disconnected), so you can fix it before it matters. What happens to the zone when too few sensors
are left to reach `min_sensors` is set by `unavailable`:

- `trouble` (default): keep voting with the sensors that are left and report trouble.
- `fault`: fail secure and fault the zone. Safer, but a Home Assistant restart while armed sets off the alarm.
- `ignore`: no trouble reporting.

There is a 60 second grace period after boot while Home Assistant sends the states.

**Getting the zone into the panel.** Two ways:

- **As wireless receiver zones (no wiring, recommended).** Add a `receiver:` block under `networx:`. The panel thinks the zones come from a wireless receiver. Pick the mode that matches your bus:

  ```yaml
    # You have an enrolled wireless receiver (e.g. at 35): the ESP shares it.
    receiver:
      address: 35
      mode: shared

    # You have no receiver or expander in the 8-35 range: the ESP becomes the receiver.
    receiver:
      address: 35
      mode: emulate
  ```

  - **`shared`**: the ESP listens to the real receiver's reports and, only when a virtual zone changes, sends the receiver's latest state with the virtual zone added, in the receiver's own time slot. The real receiver keeps working, and the ESP is silent while no virtual zone changes. Tested on a Hills Reliance R8 with zones 1 and 4, including a zone held open across the receiver's 33 s check-ins.
  - **`emulate`**: the ESP answers the panel's polls at `address` the way a receiver does, and checks in every 30 s. Enter and exit programming once so the panel enrols it (the log shows the panel polling the receiver address). An R8 enrols only one module in 8–35, so this mode needs that range free; the configuration is refused if `bus_devices` lists something there. Enrolment and acknowledged reports were seen on an R8; opening a zone this way has not been tested on a panel without a receiver yet.

  In both modes the ESP itself stays at its own `address` (default 193, outside 8–35). Each virtual zone uses the receiver zone with its own number (`receiver_slot` overrides it). Zones 1–8 are supported.
- **Through a relay** (`relay:`): a relay or optocoupler on the ESP, wired with the right end-of-line resistor to a spare zone input.

The zone must also be set up on the panel (zone type and area): on the keypad, or from YAML as
described next.

### Panel setup from YAML

Instead of programming zones on the keypad, give each zone (wired or virtual) a `zone_type` and
`areas` in your config:

```yaml
networx:
  zones:
    - { zone: 1, name: Lounge, zone_type: 16 }            # Instant: Partial
    - { zone: 2, name: Garage, zone_type: 3, areas: [1] } # Entry/Exit Delay 1, Partial, Chime
  virtual_zones:
    - zone: 4
      name: Front entrance
      entities: [binary_sensor.front_door, binary_sensor.hallway_motion]
      min_sensors: 2
      zone_type: 3
      areas: [1]

text:
  - { platform: networx, name: Installer code }
button:
  - { platform: networx, action: apply_zone_setup, name: Apply zone setup, entity_category: config }
text_sensor:
  - { platform: networx, type: zone_setup, name: Zone setup status, entity_category: diagnostic }
```

Then, with the panel disarmed, type the installer code into **Installer code** and press
**Apply zone setup**:

1. The ESP reads the panel's zone types and areas. If they already match, it stops and writes nothing.
2. Otherwise it asks the panel to check your code (as a keypad does), and only if the panel accepts it enters programming, writes only the changed settings and leaves programming. A wrong code is refused before programming is entered, and nothing is written.
3. **Zone setup status** shows each step and the result. Leaving programming makes the panel re-enrol its modules, as after a keypad session.

Zone type numbers on a Hills Reliance (from its manual): 1–5 entry/exit delay (3 = delay 1,
active in partial, chime), 6–14 handover (interior follower), 15 instant, 16 instant and active in
partial, 26/27 24-hour, 28 fire, 29 day. Check your panel's manual. Zones without `zone_type` are
left alone. Today this covers zone type and area for zones 1–16; other panel settings still need
the keypad.

### Home Assistant sirens

```yaml
  ha_sirens:
    partitions: [1]          # follow these partitions
    chime_zones: [1, 2]      # optional, see below
    step_delay: 300ms        # pause between commands
    sirens:
      - switch: switch.siren_bedroom_master_alarm
        alarm:               # set in this order, then switch on
          select.siren_bedroom_master_melody: "6"
          number.siren_bedroom_master_duration: 3600
          select.siren_bedroom_master_volume: high
        chime:               # optional chime/test profile
          select.siren_bedroom_master_melody: "1"
          number.siren_bedroom_master_duration: 2
          select.siren_bedroom_master_volume: low
        chime_duration: 3s
        restore: true        # put the settings back afterwards (default)
```

- When a watched partition goes into alarm (siren, steady siren or fire), each siren gets its `alarm` settings one by one, then its `switch` is turned on.
- When the alarm ends (disarm or siren timeout), the switch is turned off and every setting returns to the value it had before.
- The `chime` profile plays for `chime_duration` when the panel chimes: on the panel's chime flag, and when a zone in `chime_zones` opens while chime mode is on and the partition is disarmed. A chime never interrupts an alarm.
- Settings support `select`, `input_select`, `number`, `input_number`, `text`, `input_text`; anything else is turned on or off. The `switch` can be a `switch`, `siren`, `light` or similar entity.
- Entities: switch `type: ha_sirens` turns following on or off (restored after reboot); buttons `siren_chime_test` and `silence_ha_sirens`.
- Remember the Home Assistant permission (see [Safety first](#safety-first)).

### Entities

| Platform | Options |
|---|---|
| `alarm_control_panel` | `partition`, `requires_code_to_arm` |
| `binary_sensor` | `zone` + `zone_type` (fault, tamper, trouble, bypass, alarm_memory, inhibit, low_battery, lost, bypass_memory); `partition_flag` (armed, ready, stay_mode, chime_mode, siren, fire, entry_delay, exit_delay, ...); `system` (ac_power, low_battery, box_tamper, siren_tamper, fuse_fault, phone_fault, ...); `bus` (bus_ok, enrolled); `bus_device` (address); optional `off_delay` |
| `sensor` | `type`: last_user, clock_drift |
| `text_sensor` | `type`: event, open_zones, troubles, panel_time, zone_setup |
| `text` | the installer code field (password, RAM only) |
| `switch` | `type`: chime, ha_sirens, bypass (+ `zone`; zones get one automatically) |
| `button` | `action`: sync_clock, siren_chime_test, silence_ha_sirens, smoke_reset, cancel, bypass_interiors, apply_zone_setup |

## Credits

The code is an independent implementation written for this project; no code from other projects
is included. Protocol knowledge comes from the author's own bus captures on a Hills Reliance R8
and from public community reverse-engineering of the NetworX bus. Zone type numbers and feature
meanings are summarised from the panel's installation manual; the manual itself is not included.

## Licence

MIT, see [LICENSE](LICENSE). Provided as is, without warranty. Hills, Reliance, Caddx,
Interlogix, GE and NetworX are trademarks of their respective owners; this project is not
affiliated with or endorsed by any of them.
