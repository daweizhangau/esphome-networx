import esphome.codegen as cg
from esphome.components import sensor
import esphome.config_validation as cv
from esphome.const import CONF_TYPE, ENTITY_CATEGORY_DIAGNOSTIC, STATE_CLASS_MEASUREMENT, UNIT_SECOND

from . import CONF_NETWORX_ID, CONF_PARTITION, NETWORX_CHILD_SCHEMA

DEPENDENCIES = ["networx"]

TYPES = {"last_user": 0, "clock_drift": 1}

CONFIG_SCHEMA = cv.typed_schema(
    {
        "last_user": sensor.sensor_schema(accuracy_decimals=0, icon="mdi:account")
        .extend(NETWORX_CHILD_SCHEMA)
        .extend({cv.Optional(CONF_PARTITION, default=1): cv.int_range(min=1, max=8)}),
        # panel clock minus real time, in seconds
        "clock_drift": sensor.sensor_schema(
            unit_of_measurement=UNIT_SECOND,
            accuracy_decimals=0,
            icon="mdi:clock-alert-outline",
            state_class=STATE_CLASS_MEASUREMENT,
            entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
        ).extend(NETWORX_CHILD_SCHEMA),
    },
    key=CONF_TYPE,
    lower=True,
)


async def to_code(config):
    var = await sensor.new_sensor(config)
    hub = await cg.get_variable(config[CONF_NETWORX_ID])
    cg.add(hub.add_sensor(var, TYPES[config[CONF_TYPE]], config.get(CONF_PARTITION, 1) - 1))
