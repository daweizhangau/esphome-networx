import esphome.codegen as cg
from esphome.components import text
import esphome.config_validation as cv
from esphome.const import ENTITY_CATEGORY_CONFIG

from . import CONF_NETWORX_ID, NETWORX_CHILD_SCHEMA, networx_ns

DEPENDENCIES = ["networx"]

NetworXInstallerCode = networx_ns.class_("NetworXInstallerCode", text.Text, cg.Component)

# The installer code entry field. The code is never stored in the firmware or in flash: it is
# kept in RAM, used for one zone setup run and forgotten after 10 minutes or a reboot.
CONFIG_SCHEMA = (
    text.text_schema(
        NetworXInstallerCode,
        mode="PASSWORD",
        icon="mdi:shield-key",
        entity_category=ENTITY_CATEGORY_CONFIG,
    )
    .extend(NETWORX_CHILD_SCHEMA)
    .extend(cv.COMPONENT_SCHEMA)
)


async def to_code(config):
    var = await text.new_text(config, min_length=0, max_length=6, pattern="[0-9]*")
    await cg.register_component(var, config)
    cg.add(var.set_parent(await cg.get_variable(config[CONF_NETWORX_ID])))
