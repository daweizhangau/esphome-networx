import esphome.codegen as cg
from esphome.components import alarm_control_panel
import esphome.config_validation as cv

from . import CONF_NETWORX_ID, CONF_PARTITION, NETWORX_CHILD_SCHEMA, networx_ns

DEPENDENCIES = ["networx"]

CONF_REQUIRES_CODE_TO_ARM = "requires_code_to_arm"

NetworXAlarmPanel = networx_ns.class_(
    "NetworXAlarmPanel", alarm_control_panel.AlarmControlPanel, cg.Component
)

CONFIG_SCHEMA = (
    alarm_control_panel.alarm_control_panel_schema(NetworXAlarmPanel)
    .extend(NETWORX_CHILD_SCHEMA)
    .extend(
        {
            cv.Optional(CONF_PARTITION, default=1): cv.int_range(min=1, max=8),
            cv.Optional(CONF_REQUIRES_CODE_TO_ARM, default=False): cv.boolean,
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
)


async def to_code(config):
    var = await alarm_control_panel.new_alarm_control_panel(config)
    await cg.register_component(var, config)
    cg.add(var.set_parent(await cg.get_variable(config[CONF_NETWORX_ID])))
    cg.add(var.set_partition(config[CONF_PARTITION] - 1))
    cg.add(var.set_requires_code_to_arm(config[CONF_REQUIRES_CODE_TO_ARM]))
