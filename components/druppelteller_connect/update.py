import esphome.codegen as cg
from esphome.components import update
import esphome.config_validation as cv

from . import druppelteller_connect_ns

CONF_MANIFEST_ID = "manifest_id"
DruppeltellerFirmwareUpdate = druppelteller_connect_ns.class_(
    "DruppeltellerFirmwareUpdate", update.UpdateEntity, cg.Component
)

CONFIG_SCHEMA = (
    update.update_schema(DruppeltellerFirmwareUpdate)
    .extend({cv.Required(CONF_MANIFEST_ID): cv.use_id(update.UpdateEntity)})
    .extend(cv.COMPONENT_SCHEMA)
)


async def to_code(config):
    var = await update.new_update(config)
    await cg.register_component(var, config)
    await cg.add_variable(var.set_manifest, config[CONF_MANIFEST_ID])
