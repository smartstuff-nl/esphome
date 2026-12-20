import gzip
from pathlib import Path
import re

import esphome.codegen as cg
from esphome.components import web_server
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_JS_INCLUDE, CONF_JS_URL, CONF_LOCAL, CONF_VERSION
from esphome.core import CORE, CoroPriority, EsphomeError, coroutine_with_priority

CONF_COUNTRY = "country"
CONF_LOCAL_WEB_UI = "local_web_ui"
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
    cv.Optional(CONF_LOCAL_WEB_UI, default=False): cv.boolean,
}).extend(cv.COMPONENT_SCHEMA)


def embed_local_web_ui():
    web_config = CORE.config.get("web_server")
    if (
        not web_config
        or web_config[CONF_VERSION] != 3
        or web_config.get(CONF_LOCAL)
        or web_config[CONF_JS_URL]
        or CONF_JS_INCLUDE in web_config
    ):
        raise EsphomeError("DRIP local_web_ui requires web_server v3 with local: false and an empty js_url")

    # ESPHome's local mode serves a fixed index without css_include.
    # Serve its bundled v3 module via js_include so both assets stay on-device.
    header = Path(web_server.__file__).with_name("server_index_v3.h")
    payload = re.search(
        r"\bINDEX_GZ\[\][^{]*\{([^}]+)\}", header.read_text(encoding="utf-8")
    )
    if payload is None:
        raise EsphomeError("ESPHome's bundled v3 web page could not be located")
    compressed = bytes.fromhex("".join(re.findall(r"0x([\da-fA-F]{2})", payload[1])))
    html = gzip.decompress(compressed).decode("utf-8")
    script = re.search(r"<script\b[^>]*>(.*?)</script>", html, re.DOTALL)
    if script is None:
        raise EsphomeError("ESPHome's bundled v3 web module could not be located")

    # Remove the inline sensor charts and the click handler that expands those rows.
    module, charts = re.subn(
        r"\$\{\w+\.domain===`sensor`\?\w+`<esp-entity-chart\b[^<]*</esp-entity-chart>`:\w+\}",
        "",
        script[1],
    )
    module, chart_actions = re.subn(
        r' @click="\$\{this\._handleEntityRowClick\}"', "", module
    )
    if charts != 1 or chart_actions != 1:
        raise EsphomeError("ESPHome's v3 sensor chart template could not be located uniquely")

    # ESPHome uses the disabled-by-default flag in both its row filter and Show All.
    # Exempt the disconnect button only in the browser, keeping its HA flag intact.
    module, visibility_checks = re.subn(
        r"\b(\w+)\.is_disabled_by_default\b",
        r'(\1.is_disabled_by_default&&!(\1.domain==="button"&&\1.name==="Ontkoppel DSMR-API"))',
        module,
    )
    if visibility_checks != 2:
        raise EsphomeError("ESPHome's v3 web entity visibility checks could not be located")
    target = CORE.relative_build_path("druppelteller-web.js")
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_text(module, encoding="utf-8")
    web_config[CONF_JS_INCLUDE] = str(target)


@coroutine_with_priority(CoroPriority.WEB + 1)
async def to_code(config):
    if config[CONF_LOCAL_WEB_UI]:
        embed_local_web_ui()
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_country(config[CONF_COUNTRY]))
