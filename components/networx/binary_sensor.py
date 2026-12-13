import esphome.codegen as cg
from esphome.components import binary_sensor
import esphome.config_validation as cv
from esphome.const import CONF_ADDRESS, CONF_FILTERS

from . import CONF_NETWORX_ID, CONF_OFF_DELAY, CONF_PARTITION, CONF_ZONE, NETWORX_CHILD_SCHEMA

DEPENDENCIES = ["networx"]

# Zone bitmaps, messages 04h..0Ch
ZONE_KINDS = {
    "fault": 0, "open": 0, "tamper": 1, "trouble": 2, "bypass": 3, "alarm_memory": 4,
    "inhibit": 5, "low_battery": 6, "lost": 7, "bypass_memory": 8,
}

# System flags: 00h bytes 2..7 (bit = byte*8+bit), then 19h bytes 9..11 (from 48)
_SYS = [
    "line_seizure", "off_hook", "handshake_received", "download_in_progress", "dialer_delay",
    "using_backup_phone", "listen_in_active", "two_way_lockout",
    "ground_fault", "phone_fault", "fail_to_communicate", "fuse_fault", "box_tamper", "siren_tamper",
    "low_battery", "ac_fail",
    "expander_box_tamper", "expander_ac_fail", "expander_low_battery", "expander_supervision_loss",
    "expander_aux_overcurrent", "aux_comm_fail", "expander_bell_fault", None,
    "six_digit_pin", "programming_in_use", "pin_required_local_download", "global_pulsing_buzzer",
    "global_siren", "global_steady_siren", "bus_device_line_seized", "bus_device_sniff_request",
    "dynamic_battery_test", "ac_power", "low_battery_memory", "ground_fault_memory",
    "fire_verification_timing", "smoke_power_reset", "line_50hz", "high_voltage_battery_charge",
    "comm_since_autotest", "power_up_delay", "walk_test", "loss_of_system_time", "enroll_requested",
    "test_fixture_mode", "control_shutdown", "cancel_window",
]
SYSTEM_FLAGS = {n: i for i, n in enumerate(_SYS) if n}

# Partition flags: 18h bytes 3..9 (byte 7 = last user number)
_PART = [
    "bypass_code_required", "fire_trouble", "fire", "pulsing_buzzer", "tlm_fault_memory", None, "armed", "instant",
    "previous_alarm", "siren", "steady_siren", "alarm_memory", "tamper", "cancel_entered", "code_entered",
    "cancel_pending",
    None, "silent_exit", "stay_mode", "chime_mode", "entry_delay", "delay_expiration_warning", "exit_delay",
    "exit_delay_2",
    "led_extinguish", "cross_timing", "recent_closing", None, "exit_error", "auto_home_inhibited",
    "sensor_low_battery", "sensor_lost_supervision",
    None, None, None, None, None, None, None, None,
    "zone_bypassed", "force_armed_by_autoarm", "ready", "ready_to_force_arm", "valid_pin_accepted",
    "chime_sounding", "error_beep", "tone_on",
    "entry_1", "open_period", "alarm_sent_phone_1", "alarm_sent_phone_2", "alarm_sent_phone_3",
    "cancel_report_stacked", "keyswitch_armed", "delay_trip",
]
PARTITION_FLAGS = {n: i for i, n in enumerate(_PART) if n}

BUS_FLAGS = {"bus_ok": 0, "enrolled": 1}

CONF_SYSTEM = "system"
CONF_PARTITION_FLAG = "partition_flag"
CONF_ZONE_TYPE = "zone_type"
CONF_BUS = "bus"
CONF_BUS_DEVICE = "bus_device"


def _off_delay(config):
    # off_delay: shorthand for a re-triggerable delayed_off filter
    if isinstance(config, dict) and CONF_OFF_DELAY in config:
        config = dict(config)
        config[CONF_FILTERS] = [{"delayed_off": config.pop(CONF_OFF_DELAY)}] + list(
            config.get(CONF_FILTERS, [])
        )
    return config


def _validate(config):
    keys = [k for k in (CONF_ZONE, CONF_SYSTEM, CONF_PARTITION_FLAG, CONF_BUS, CONF_BUS_DEVICE) if k in config]
    if len(keys) != 1:
        raise cv.Invalid("Set exactly one of: zone, system, partition_flag, bus, bus_device")
    return config


CONFIG_SCHEMA = cv.All(
    _off_delay,
    binary_sensor.binary_sensor_schema()
    .extend(NETWORX_CHILD_SCHEMA)
    .extend(
        {
            cv.Optional(CONF_ZONE): cv.int_range(min=1, max=48),
            cv.Optional(CONF_ZONE_TYPE, default="fault"): cv.one_of(*ZONE_KINDS, lower=True),
            cv.Optional(CONF_SYSTEM): cv.one_of(*SYSTEM_FLAGS, lower=True),
            cv.Optional(CONF_PARTITION_FLAG): cv.one_of(*PARTITION_FLAGS, lower=True),
            cv.Optional(CONF_PARTITION, default=1): cv.int_range(min=1, max=8),
            cv.Optional(CONF_BUS): cv.one_of(*BUS_FLAGS, lower=True),
            # on while the bus device at this address answers the panel's polls
            cv.Optional(CONF_BUS_DEVICE): cv.int_range(min=8, max=255),
        }
    ),
    _validate,
)


async def to_code(config):
    var = await binary_sensor.new_binary_sensor(config)
    hub = await cg.get_variable(config[CONF_NETWORX_ID])
    part = config[CONF_PARTITION] - 1
    if CONF_ZONE in config:
        src, idx = 0, ZONE_KINDS[config[CONF_ZONE_TYPE]] * 48 + config[CONF_ZONE] - 1
    elif CONF_SYSTEM in config:
        src, idx = 1, SYSTEM_FLAGS[config[CONF_SYSTEM]]
    elif CONF_PARTITION_FLAG in config:
        src, idx = 2, PARTITION_FLAGS[config[CONF_PARTITION_FLAG]]
    elif CONF_BUS in config:
        src, idx = 3, BUS_FLAGS[config[CONF_BUS]]
    else:
        src, idx = 4, config[CONF_BUS_DEVICE]
    cg.add(hub.add_binary_sensor(var, src, part, idx))
