import esphome.codegen as cg
from esphome.components import switch
import esphome.config_validation as cv
from esphome.const import CONF_TYPE

from . import CONF_NETWORX_ID, CONF_PARTITION, CONF_ZONE, NETWORX_CHILD_SCHEMA, NetworXSwitch

DEPENDENCIES = ["networx"]

TYPES = {"bypass": 0, "chime": 1, "ha_sirens": 2}


def _validate(config):
    if config[CONF_TYPE] == "bypass" and CONF_ZONE not in config:
        raise cv.Invalid("type bypass needs zone")
    return config


CONFIG_SCHEMA = cv.All(
    switch.switch_schema(NetworXSwitch, default_restore_mode="RESTORE_DEFAULT_ON")
    .extend(NETWORX_CHILD_SCHEMA)
    .extend(
        {
            cv.Required(CONF_TYPE): cv.one_of(*TYPES, lower=True),
            cv.Optional(CONF_ZONE): cv.int_range(min=1, max=48),
            cv.Optional(CONF_PARTITION, default=1): cv.int_range(min=1, max=8),
        }
    )
    .extend(cv.COMPONENT_SCHEMA),
    _validate,
)


async def to_code(config):
    var = await switch.new_switch(config)
    await cg.register_component(var, config)
    hub = await cg.get_variable(config[CONF_NETWORX_ID])
    cg.add(var.set_parent(hub))
    cg.add(var.set_type(TYPES[config[CONF_TYPE]]))
    cg.add(var.set_zone(config.get(CONF_ZONE, 0)))
    cg.add(var.set_partition(config[CONF_PARTITION] - 1))
    if config[CONF_TYPE] == "ha_sirens":
        from esphome.core import CORE

        from . import CONF_HA_SIRENS

        hub_conf = CORE.config["networx"]
        if CONF_HA_SIRENS not in hub_conf:
            raise cv.Invalid("type ha_sirens needs ha_sirens: under networx:")
        cg.add(var.set_sirens(await cg.get_variable(hub_conf[CONF_HA_SIRENS]["id"])))
