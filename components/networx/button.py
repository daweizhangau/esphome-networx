import esphome.codegen as cg
from esphome.components import button
import esphome.config_validation as cv

from . import CONF_HA_SIRENS, CONF_NETWORX_ID, CONF_PARTITION, NETWORX_CHILD_SCHEMA, networx_ns

DEPENDENCIES = ["networx"]

NetworXButton = networx_ns.class_("NetworXButton", button.Button, cg.Component)

CONF_ACTION = "action"

ACTIONS = {
    "sync_clock": -2,
    "siren_chime_test": -3,
    "silence_ha_sirens": -4,
    "apply_zone_setup": -5,
    # keypad functions
    "bypass_interiors": 0x03,
    "cancel": 0x04,
    "smoke_reset": 0x08,
}

CONFIG_SCHEMA = (
    button.button_schema(NetworXButton)
    .extend(NETWORX_CHILD_SCHEMA)
    .extend(
        {
            cv.Required(CONF_ACTION): cv.one_of(*ACTIONS, lower=True),
            cv.Optional(CONF_PARTITION, default=1): cv.int_range(min=1, max=8),
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
)


async def to_code(config):
    var = await button.new_button(config)
    await cg.register_component(var, config)
    cg.add(var.set_parent(await cg.get_variable(config[CONF_NETWORX_ID])))
    cg.add(var.set_action(ACTIONS[config[CONF_ACTION]]))
    cg.add(var.set_partition(config[CONF_PARTITION] - 1))
    if config[CONF_ACTION] in ("siren_chime_test", "silence_ha_sirens"):
        from esphome.core import CORE

        hub_conf = CORE.config["networx"]
        if CONF_HA_SIRENS not in hub_conf:
            raise cv.Invalid(f"action {config[CONF_ACTION]} needs ha_sirens: under networx:")
        cg.add(var.set_sirens(await cg.get_variable(hub_conf[CONF_HA_SIRENS]["id"])))
