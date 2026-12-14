"""Caddx / Interlogix NetworX and Hills Reliance alarm panels on the keypad bus.

The ESP joins the panel's keypad bus as its own module. It works as a virtual keypad,
keeps the panel clock right, turns Home Assistant sensors into voted zones and lets
Home Assistant sirens follow the panel.
"""

from esphome import pins
import esphome.codegen as cg
from esphome.components import binary_sensor as esp_binary_sensor, switch as esp_switch, time as time_
import esphome.config_validation as cv
from esphome.const import (
    CONF_ADDRESS,
    CONF_DEVICE_CLASS,
    CONF_ENTITY_CATEGORY,
    CONF_FILTERS,
    CONF_ID,
    CONF_NAME,
    CONF_RX_PIN,
    CONF_SENSORS,
    CONF_TIME_ID,
    CONF_TIMEZONE,
    CONF_TX_PIN,
    CONF_TYPE,
)
from esphome.core import CORE
import esphome.final_validate as fv
import logging

_LOGGER = logging.getLogger(__name__)

CODEOWNERS = ["@daweizhangau"]
DEPENDENCIES = ["esp32"]
AUTO_LOAD = ["binary_sensor", "switch"]
MULTI_CONF = False

CONF_NETWORX_ID = "networx_id"
CONF_TRANSMIT = "transmit"
CONF_ZONE_COUNT = "zone_count"
CONF_ZONES = "zones"
CONF_ZONE = "zone"
CONF_PARTITION = "partition"
CONF_PARTITIONS = "partitions"
CONF_USER_NAMES = "user_names"
CONF_READ_EVENT_LOG = "read_event_log"
CONF_LOG_PACKETS = "log_packets"
CONF_BUS_DEVICES = "bus_devices"
CONF_CLOCK_SYNC = "clock_sync"
CONF_AUTO = "auto"
CONF_MAX_DRIFT = "max_drift"
CONF_MIN_INTERVAL = "min_interval"
CONF_MOTION = "motion"
CONF_OFF_DELAY = "off_delay"
CONF_VIRTUAL_ZONES = "virtual_zones"
CONF_ENTITIES = "entities"
CONF_MIN_SENSORS = "min_sensors"
CONF_WINDOW = "window"
CONF_UNAVAILABLE = "unavailable"
CONF_RELAY = "relay"
CONF_TROUBLE = "trouble"
CONF_HA_SIRENS = "ha_sirens"
CONF_SIRENS = "sirens"
CONF_SWITCH = "switch"
CONF_ALARM = "alarm"
CONF_CHIME = "chime"
CONF_CHIME_DURATION = "chime_duration"
CONF_CHIME_ZONES = "chime_zones"
CONF_RESTORE = "restore"
CONF_STEP_DELAY = "step_delay"
CONF_RECEIVER = "receiver"
CONF_MODE = "mode"
CONF_RECEIVER_SLOT = "receiver_slot"

networx_ns = cg.esphome_ns.namespace("networx")
NetworXComponent = networx_ns.class_("NetworXComponent", cg.Component)
VirtualZone = networx_ns.class_("VirtualZone", esp_binary_sensor.BinarySensor, cg.Component)
NetworXSwitch = networx_ns.class_("NetworXSwitch", esp_switch.Switch, cg.Component)
CONF_BYPASS = "bypass"
SWITCH_BYPASS = 0
HaSirens = networx_ns.class_("HaSirens", cg.Component)
UnavailableMode = networx_ns.enum("UnavailableMode")
UNAVAILABLE_MODES = {
    "trouble": UnavailableMode.UNAVAILABLE_TROUBLE,
    "fault": UnavailableMode.UNAVAILABLE_FAULT,
    "ignore": UnavailableMode.UNAVAILABLE_IGNORE,
}

BUS_DEVICE_TYPES = [
    "keypad",
    "wireless_receiver",
    "zone_expander",
    "output_expander",
    "communicator",
    "other",
]

NETWORX_CHILD_SCHEMA = cv.Schema(
    {cv.GenerateID(CONF_NETWORX_ID): cv.use_id(NetworXComponent)}
)


def _ha_entity(value):
    value = cv.string_strict(value)
    if "." not in value:
        raise cv.Invalid(f"'{value}' is not a Home Assistant entity id (domain.name)")
    return value.strip()


# ---- zones: one block per physical zone, with an optional motion helper ----


def _fill_bypass(config, fallback):
    # Every zone gets a bypass switch unless `bypass: false`.
    bp = config.get(CONF_BYPASS, {})
    if bp is False:
        config.pop(CONF_BYPASS, None)
        return
    bp = dict(bp or {})
    bp.setdefault(CONF_NAME, f"{config.get(CONF_NAME, fallback)} bypass")
    bp.setdefault("icon", "mdi:shield-off-outline")
    config[CONF_BYPASS] = bp


BYPASS_SCHEMA = esp_switch.switch_schema(NetworXSwitch, default_restore_mode="DISABLED").extend(cv.COMPONENT_SCHEMA)


def _fill_zone_defaults(config):
    config = dict(config)
    motion = config.get(CONF_MOTION)
    if motion is not None:
        if motion is True or motion == {}:
            motion = {}
        if not isinstance(motion, dict):
            raise cv.Invalid("motion: use true, or a mapping with off_delay / name")
        motion = dict(motion)
        motion.setdefault(CONF_NAME, f"{config.get(CONF_NAME, 'Zone')} motion")
        off_delay = motion.pop(CONF_OFF_DELAY, "60s")
        motion[CONF_FILTERS] = [{"delayed_off": off_delay}] + list(
            motion.get(CONF_FILTERS, [])
        )
        config[CONF_MOTION] = motion
    _fill_bypass(config, "Zone")
    return config


ZONE_SCHEMA = cv.All(
    _fill_zone_defaults,
    esp_binary_sensor.binary_sensor_schema(esp_binary_sensor.BinarySensor).extend(
        {
            cv.Required(CONF_ZONE): cv.int_range(min=1, max=48),
            # A second sensor on the same zone that stays on for off_delay after the last
            # activity (re-triggered by each new activity): handy for lights.
            cv.Optional(CONF_MOTION): esp_binary_sensor.binary_sensor_schema(
                esp_binary_sensor.BinarySensor, device_class="motion"
            ),
            # A switch that bypasses the zone on the panel (created unless `bypass: false`).
            cv.Optional(CONF_BYPASS): BYPASS_SCHEMA,
            # Panel settings for this zone, applied by apply_zone_setup (see virtual zones).
            cv.Optional("zone_type"): cv.int_range(min=1, max=30),
            cv.Optional("areas", default=[1]): cv.ensure_list(cv.int_range(min=1, max=8)),
        }
    ),
)

BUS_DEVICE_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_ADDRESS): cv.int_range(min=8, max=255),
        cv.Required(CONF_NAME): cv.string,
        cv.Optional(CONF_TYPE, default="other"): cv.one_of(*BUS_DEVICE_TYPES, lower=True),
    }
)

CLOCK_SYNC_SCHEMA = cv.Schema(
    {
        cv.Required(CONF_TIME_ID): cv.use_id(time_.RealTimeClock),
        cv.Optional(CONF_AUTO, default=True): cv.boolean,
        # Panels whose seconds can be set (R8) sync to about a second. On others only hours and
        # minutes can be set, so the component never uses less than 30 s there.
        cv.Optional(CONF_MAX_DRIFT, default="10s"): cv.All(
            cv.positive_time_period_seconds,
            cv.Range(min=cv.TimePeriod(seconds=3)),
        ),
        cv.Optional(CONF_MIN_INTERVAL, default="1h"): cv.positive_time_period_milliseconds,
        # The panel's own time zone, fixed at compile time. Home Assistant (and any API
        # client such as `esphome logs`) can push a different zone to the ESP at runtime;
        # the panel clock must not follow that. Defaults to this computer's time zone.
        cv.Optional(CONF_TIMEZONE): time_.validate_tz,
    }
)


# ---- virtual zones: HA / ESPHome sensors combined by voting ----


def _fill_virtual_zone_defaults(config):
    config = dict(config)
    trouble = config.get(CONF_TROUBLE, {})
    if trouble is not False:
        trouble = dict(trouble or {})
        trouble.setdefault(CONF_NAME, f"{config.get(CONF_NAME, 'Virtual zone')} trouble")
        trouble.setdefault(CONF_DEVICE_CLASS, "problem")
        trouble.setdefault(CONF_ENTITY_CATEGORY, "diagnostic")
        config[CONF_TROUBLE] = trouble
    else:
        config.pop(CONF_TROUBLE)
    _fill_bypass(config, "Virtual zone")
    return config


def _validate_virtual_zone(config):
    n = len(config[CONF_ENTITIES]) + len(config[CONF_SENSORS])
    if n == 0:
        raise cv.Invalid("A virtual zone needs at least one entry under entities or sensors")
    if config[CONF_MIN_SENSORS] > n:
        raise cv.Invalid(f"min_sensors is {config[CONF_MIN_SENSORS]} but only {n} sensors are listed")
    return config


VIRTUAL_ZONE_SCHEMA = cv.All(
    _fill_virtual_zone_defaults,
    esp_binary_sensor.binary_sensor_schema(VirtualZone)
    .extend(
        {
            # The panel zone this virtual zone stands for (wired to `relay`, if set).
            cv.Required(CONF_ZONE): cv.int_range(min=1, max=48),
            cv.Optional(CONF_ENTITIES, default=[]): cv.ensure_list(_ha_entity),
            cv.Optional(CONF_SENSORS, default=[]): cv.ensure_list(
                cv.use_id(esp_binary_sensor.BinarySensor)
            ),
            cv.Optional(CONF_MIN_SENSORS, default=1): cv.int_range(min=1, max=16),
            cv.Optional(CONF_WINDOW, default="30s"): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_UNAVAILABLE, default="trouble"): cv.enum(
                UNAVAILABLE_MODES, lower=True
            ),
            cv.Optional(CONF_RELAY): cv.use_id(esp_switch.Switch),
            # With receiver: receiver zone slot to report this zone in (default: the zone number)
            # (experimental; slot 1 = the receiver's first zone).
            cv.Optional(CONF_RECEIVER_SLOT): cv.int_range(min=1, max=48),
            # Panel settings this zone needs; applied by the apply_zone_setup button with the
            # installer code entered at runtime. Type numbers as in the panel manual
            # (15 = Instant, alarms only when armed). Zones 1-16.
            cv.Optional("zone_type"): cv.int_range(min=1, max=30),
            cv.Optional("areas", default=[1]): cv.ensure_list(cv.int_range(min=1, max=8)),
            cv.Optional(CONF_TROUBLE): esp_binary_sensor.binary_sensor_schema(
                esp_binary_sensor.BinarySensor
            ),
            cv.Optional(CONF_BYPASS): BYPASS_SCHEMA,
        }
    )
    .extend(cv.COMPONENT_SCHEMA),
    _validate_virtual_zone,
)


# ---- Home Assistant sirens ----

SIREN_SETTINGS_SCHEMA = cv.Schema({_ha_entity: cv.string})


def _validate_siren(config):
    if CONF_CHIME in config and not config[CONF_CHIME]:
        config[CONF_CHIME] = {}
    return config


SIREN_SCHEMA = cv.All(
    cv.Schema(
        {
            # The entity that makes the siren sound (switch.*, siren.*, light.* ...).
            cv.Required(CONF_SWITCH): _ha_entity,
            # Settings to apply before switching on, in order: {entity: value}.
            cv.Optional(CONF_ALARM, default={}): SIREN_SETTINGS_SCHEMA,
            cv.Optional(CONF_CHIME): cv.Any(None, SIREN_SETTINGS_SCHEMA),
            cv.Optional(CONF_CHIME_DURATION, default="3s"): cv.positive_time_period_milliseconds,
            cv.Optional(CONF_RESTORE, default=True): cv.boolean,
        }
    ),
    _validate_siren,
)

HA_SIRENS_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(HaSirens),
        cv.Optional(CONF_PARTITIONS, default=[1]): cv.ensure_list(cv.int_range(min=1, max=8)),
        cv.Optional(CONF_STEP_DELAY, default="300ms"): cv.positive_time_period_milliseconds,
        cv.Optional(CONF_CHIME_ZONES, default=[]): cv.ensure_list(cv.int_range(min=1, max=48)),
        cv.Required(CONF_SIRENS): cv.ensure_list(SIREN_SCHEMA),
    }
)


RECEIVER_SCHEMA = cv.Schema(
    {
        # Virtual zones are reported to the panel as wireless receiver zones at this address.
        cv.Optional(CONF_ADDRESS, default=35): cv.int_range(min=8, max=35),
        # shared: a real wireless receiver is enrolled at `address`; the ESP adds its zones to
        #         the receiver's reports.
        # emulate: there is no receiver (or expander) in 8-35; the ESP acts as the receiver.
        cv.Required(CONF_MODE): cv.one_of("shared", "emulate", lower=True),
    }
)


def _validate_hub(config):
    if CONF_TX_PIN not in config:
        if config.get(CONF_TRANSMIT):
            raise cv.Invalid("transmit: true needs tx_pin")
        config[CONF_TRANSMIT] = False
    elif CONF_TRANSMIT not in config:
        config[CONF_TRANSMIT] = True
    for dev in config[CONF_BUS_DEVICES]:
        if dev[CONF_ADDRESS] == config[CONF_ADDRESS]:
            raise cv.Invalid(
                f"address {config[CONF_ADDRESS]} is already used by bus device '{dev[CONF_NAME]}'; "
                "pick a free address for the ESP"
            )
    if CONF_RECEIVER in config:
        rc = config[CONF_RECEIVER]
        if not config[CONF_TRANSMIT]:
            raise cv.Invalid("receiver needs transmit (tx_pin)")
        if rc[CONF_ADDRESS] == config[CONF_ADDRESS]:
            raise cv.Invalid("receiver: address is the ESP's own address")
        if 8 <= config[CONF_ADDRESS] <= 35:
            raise cv.Invalid(
                "receiver: the ESP's own address must be outside 8-35 (use the default, 193). "
                "A Hills Reliance R8 enrols only one module in 8-35."
            )
        low = [d for d in config[CONF_BUS_DEVICES] if 8 <= d[CONF_ADDRESS] <= 35]
        if rc[CONF_MODE] == "emulate" and low:
            raise cv.Invalid(
                f"receiver: mode emulate needs the 8-35 range free, but '{low[0][CONF_NAME]}' is at "
                f"{low[0][CONF_ADDRESS]}. If it is a wireless receiver, use mode: shared with its address."
            )
        if rc[CONF_MODE] == "shared" and not any(d[CONF_ADDRESS] == rc[CONF_ADDRESS] for d in low):
            _LOGGER.warning(
                "networx: receiver mode shared at address %s, but no bus_devices entry has that address. "
                "Declare the receiver under bus_devices so its presence is checked.",
                rc[CONF_ADDRESS],
            )
    for vz in config[CONF_VIRTUAL_ZONES]:
        if CONF_RECEIVER_SLOT in vz and CONF_RECEIVER not in config:
            raise cv.Invalid("receiver_slot needs receiver under networx:")
    low = [d for d in config[CONF_BUS_DEVICES] if 8 <= d[CONF_ADDRESS] <= 35]
    if low and config[CONF_TRANSMIT] and 8 <= config[CONF_ADDRESS] <= 35:
        _LOGGER.warning(
            "networx: the ESP (address %s) and '%s' (address %s) are both in the 8-35 range. "
            "A Hills Reliance R8 only enrols the first module that answers in that range, so "
            "one of them gets dropped when you leave programming. See the README.",
            config[CONF_ADDRESS], low[0][CONF_NAME], low[0][CONF_ADDRESS],
        )
    addrs = [d[CONF_ADDRESS] for d in config[CONF_BUS_DEVICES]]
    if len(addrs) != len(set(addrs)):
        raise cv.Invalid("Two bus_devices share an address")
    zones = [z[CONF_ZONE] for z in config[CONF_ZONES]]
    if len(zones) != len(set(zones)):
        raise cv.Invalid("A zone is listed twice under zones")
    vzones = [z[CONF_ZONE] for z in config[CONF_VIRTUAL_ZONES]]
    if len(vzones) != len(set(vzones)):
        raise cv.Invalid("Two virtual_zones use the same panel zone")
    if CONF_ZONE_COUNT not in config:
        config[CONF_ZONE_COUNT] = max(zones + vzones + [8])
    if (config[CONF_VIRTUAL_ZONES] or CONF_HA_SIRENS in config) and not config[CONF_TRANSMIT]:
        pass  # both work receive-only (sirens follow the panel; relays need no bus access)
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(NetworXComponent),
            cv.Required(CONF_RX_PIN): pins.internal_gpio_input_pin_schema,
            cv.Optional(CONF_TX_PIN): pins.internal_gpio_output_pin_schema,
            # The ESP's own module address. It must be free and inside the range the panel
            # scans when enrolling (8-35 and 192-255 on a Hills Reliance R8). 193 works next to a
            # keypad at 192 and a wireless receiver at 35.
            cv.Optional(CONF_ADDRESS, default=193): cv.int_range(min=8, max=255),
            cv.Optional(CONF_TRANSMIT): cv.boolean,
            cv.Optional(CONF_ZONE_COUNT): cv.int_range(min=1, max=48),
            cv.Optional(CONF_ZONES, default=[]): cv.ensure_list(ZONE_SCHEMA),
            cv.Optional(CONF_USER_NAMES, default={}): cv.Schema(
                {cv.int_range(min=1, max=255): cv.string}
            ),
            cv.Optional(CONF_BUS_DEVICES, default=[]): cv.ensure_list(BUS_DEVICE_SCHEMA),
            cv.Optional(CONF_CLOCK_SYNC): CLOCK_SYNC_SCHEMA,
            cv.Optional(CONF_VIRTUAL_ZONES, default=[]): cv.ensure_list(VIRTUAL_ZONE_SCHEMA),
            cv.Optional(CONF_HA_SIRENS): HA_SIRENS_SCHEMA,
            cv.Optional(CONF_RECEIVER): RECEIVER_SCHEMA,
            cv.Optional(CONF_READ_EVENT_LOG, default=True): cv.boolean,
            cv.Optional(CONF_LOG_PACKETS, default=False): cv.boolean,
        }
    ).extend(cv.COMPONENT_SCHEMA),
    _validate_hub,
)


def _final_validate(config):
    needs_api = config[CONF_VIRTUAL_ZONES] and any(
        z[CONF_ENTITIES] for z in config[CONF_VIRTUAL_ZONES]
    )
    if (needs_api or CONF_HA_SIRENS in config) and "api" not in fv.full_config.get():
        raise cv.Invalid("virtual_zones with entities and ha_sirens need the api: component")
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


def _zone_setup(hub, zconf):
    if "zone_type" not in zconf:
        return
    if zconf[CONF_ZONE] > 16:
        raise cv.Invalid("zone_type: automatic setup supports zones 1-16")
    mask = 0
    for a in zconf["areas"]:
        mask |= 1 << (a - 1)
    cg.add(hub.add_zone_setup(zconf[CONF_ZONE], zconf["zone_type"], mask))


async def _bypass_switch(hub, zconf, zone):
    if CONF_BYPASS not in zconf:
        return
    sw = await esp_switch.new_switch(zconf[CONF_BYPASS])
    await cg.register_component(sw, zconf[CONF_BYPASS])
    cg.add(sw.set_parent(hub))
    cg.add(sw.set_type(SWITCH_BYPASS))
    cg.add(sw.set_zone(zone))


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_rx_pin(await cg.gpio_pin_expression(config[CONF_RX_PIN])))
    if CONF_TX_PIN in config:
        cg.add(var.set_tx_pin(await cg.gpio_pin_expression(config[CONF_TX_PIN])))
    cg.add(var.set_address(config[CONF_ADDRESS]))
    cg.add(var.set_transmit(config[CONF_TRANSMIT]))
    cg.add(var.set_zone_count(config[CONF_ZONE_COUNT]))
    cg.add(var.set_read_event_log(config[CONF_READ_EVENT_LOG]))
    cg.add(var.set_log_packets(config[CONF_LOG_PACKETS]))
    for user, name in config[CONF_USER_NAMES].items():
        cg.add(var.set_user_name(user, name))
    if CONF_RECEIVER in config:
        rc = config[CONF_RECEIVER]
        cg.add(var.set_receiver(rc[CONF_ADDRESS], rc[CONF_MODE] == "emulate"))
    for dev in config[CONF_BUS_DEVICES]:
        cg.add(var.add_bus_device(dev[CONF_ADDRESS], dev[CONF_NAME], dev[CONF_TYPE]))

    for zconf in config[CONF_ZONES]:
        zone = zconf[CONF_ZONE]
        cg.add(var.set_zone_name(zone, zconf[CONF_NAME]))
        bs = await esp_binary_sensor.new_binary_sensor(zconf)
        cg.add(var.add_binary_sensor(bs, 0, 0, zone - 1))  # SRC_ZONE, fault bitmap
        if CONF_MOTION in zconf:
            ms = await esp_binary_sensor.new_binary_sensor(zconf[CONF_MOTION])
            cg.add(var.add_binary_sensor(ms, 0, 0, zone - 1))
        await _bypass_switch(var, zconf, zone)
        _zone_setup(var, zconf)

    if CONF_CLOCK_SYNC in config:
        cs = config[CONF_CLOCK_SYNC]
        cg.add(var.set_time(await cg.get_variable(cs[CONF_TIME_ID])))
        cg.add(var.set_auto_clock_sync(cs[CONF_AUTO]))
        cg.add(var.set_max_drift(cs[CONF_MAX_DRIFT].total_seconds))
        cg.add(var.set_min_sync_interval(cs[CONF_MIN_INTERVAL].total_milliseconds))
        tz = cs.get(CONF_TIMEZONE) or time_.detect_tz()
        if not tz:
            raise cv.Invalid("clock_sync: could not detect the time zone; set clock_sync timezone")
        from aioesphomeapi.posix_tz import parse_posix_tz

        pt = parse_posix_tz(tz)

        def rule(r):
            return [r.time_seconds, r.day, int(r.type), r.month, r.week, r.day_of_week]

        cg.add(var.set_clock_tz(pt.std_offset_seconds, pt.dst_offset_seconds, *rule(pt.dst_start), *rule(pt.dst_end)))

    uses_ha = False
    for vconf in config[CONF_VIRTUAL_ZONES]:
        vz = await esp_binary_sensor.new_binary_sensor(vconf)
        await cg.register_component(vz, vconf)
        cg.add(vz.set_parent(var))
        cg.add(vz.set_zone(vconf[CONF_ZONE]))
        cg.add(vz.set_min_sensors(vconf[CONF_MIN_SENSORS]))
        cg.add(vz.set_window(vconf[CONF_WINDOW].total_milliseconds))
        cg.add(vz.set_unavailable_mode(vconf[CONF_UNAVAILABLE]))
        for ent in vconf[CONF_ENTITIES]:
            cg.add(vz.add_entity(ent))
            uses_ha = True
        for sid in vconf[CONF_SENSORS]:
            cg.add(vz.add_sensor(await cg.get_variable(sid)))
        slot = vconf.get(CONF_RECEIVER_SLOT)
        if slot is None and CONF_RECEIVER in config:
            slot = vconf[CONF_ZONE]  # receiver slot N = panel zone N
        if slot is not None:
            cg.add(vz.set_receiver_slot(slot))
            cg.add(var.reserve_virtual_slot(slot))
        _zone_setup(var, vconf)
        if CONF_RELAY in vconf:
            cg.add(vz.set_relay(await cg.get_variable(vconf[CONF_RELAY])))
        if CONF_TROUBLE in vconf:
            tr = await esp_binary_sensor.new_binary_sensor(vconf[CONF_TROUBLE])
            cg.add(vz.set_trouble_sensor(tr))
        await _bypass_switch(var, vconf, vconf[CONF_ZONE])

    if CONF_HA_SIRENS in config:
        sconf = config[CONF_HA_SIRENS]
        sirens = cg.new_Pvariable(sconf[CONF_ID])
        await cg.register_component(sirens, sconf)
        cg.add(sirens.set_parent(var))
        mask = 0
        for p in sconf[CONF_PARTITIONS]:
            mask |= 1 << (p - 1)
        cg.add(sirens.set_partition_mask(mask))
        cg.add(sirens.set_step_delay(sconf[CONF_STEP_DELAY].total_milliseconds))
        for z in sconf[CONF_CHIME_ZONES]:
            cg.add(sirens.add_chime_zone(z))
        for s in sconf[CONF_SIRENS]:
            cg.add(sirens.new_siren(s[CONF_SWITCH], s[CONF_RESTORE]))
            for ent, val in s[CONF_ALARM].items():
                cg.add(sirens.add_alarm_setting(ent, val))
            if CONF_CHIME in s:
                for ent, val in s[CONF_CHIME].items():
                    cg.add(sirens.add_chime_setting(ent, val))
                cg.add(sirens.set_chime_duration(s[CONF_CHIME_DURATION].total_milliseconds))
        uses_ha = True
        cg.add_define("USE_API_HOMEASSISTANT_SERVICES")

    if uses_ha:
        cg.add_define("USE_API_HOMEASSISTANT_STATES")
