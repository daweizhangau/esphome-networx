import esphome.codegen as cg
from esphome.components import text_sensor
import esphome.config_validation as cv
from esphome.const import CONF_ENTITY_CATEGORY, CONF_TYPE

from . import CONF_NETWORX_ID, NETWORX_CHILD_SCHEMA

DEPENDENCIES = ["networx"]

TYPES = {
    "panel_time": 1,
    "event": 2,
    "open_zones": 3,
    "troubles": 4,
    "zone_setup": 8,
}

def _validate(config):
    # Home Assistant marks a sensor with entity_category config as unavailable.
    if config.get(CONF_ENTITY_CATEGORY) == "config":
        raise cv.Invalid("Home Assistant does not show sensors in the config category; use diagnostic")
    return config


CONFIG_SCHEMA = cv.All(
    text_sensor.text_sensor_schema()
    .extend(NETWORX_CHILD_SCHEMA)
    .extend({cv.Required(CONF_TYPE): cv.one_of(*TYPES, lower=True)}),
    _validate,
)


async def to_code(config):
    var = await text_sensor.new_text_sensor(config)
    hub = await cg.get_variable(config[CONF_NETWORX_ID])
    cg.add(hub.add_text_sensor(var, TYPES[config[CONF_TYPE]], 0))
