import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import CONF_ID

CONF_COUNTRY = "country"
COUNTRIES = (
    "01 AT AU BE BG BR CA CH CN CY CZ DE DK EE ES FI FR GB GR HK HR HU IE IN IS IT "
    "JP KR LI LT LU LV MT MX NL NO NZ PL PT RO SE SI SK TW US"
).split()

DEPENDENCIES = ["wifi"]

druppelteller_connect_ns = cg.esphome_ns.namespace("druppelteller_connect")
Connect = druppelteller_connect_ns.class_("Connect", cg.Component)
CONFIG_SCHEMA = cv.Schema({
    cv.GenerateID(): cv.declare_id(Connect),
    cv.Optional(CONF_COUNTRY, default="NL"): cv.one_of(*COUNTRIES, upper=True),
}).extend(cv.COMPONENT_SCHEMA)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_country(config[CONF_COUNTRY]))
