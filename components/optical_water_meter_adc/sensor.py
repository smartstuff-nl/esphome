import math
from esphome import pins
import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import binary_sensor, sensor, text_sensor
from esphome.components.esp32 import get_esp32_variant, VARIANT_ESP32C3, include_builtin_idf_component
from esphome.const import CONF_ID, CONF_NUMBER
from esphome.core import CORE
from . import OpticalWaterMeterADC

AUTO_LOAD = ["optical_meter_core", "text_sensor", "binary_sensor"]
DEPENDENCIES = ["esp32"]

RAW_KEYS = [f"raw_{phase}_{kind}" for phase in "abc" for kind in ("dark", "light", "difference")]
RANGE_KEYS = [f"learned_{phase}_{bound}" for phase in "abc" for bound in ("low", "high")]
COUNTERS = ["test_steps", "test_cycles", "rejected_transitions", "invalid_pairs", "adc_errors", "timing_gaps"]
STATES = ["measurement_valid", "sensor_connected", "interrupted", "storage_problem"]

def adc_pin(value):
    conf = pins.internal_gpio_input_pin_schema(value)
    if conf[CONF_NUMBER] not in (0, 1, 2, 3, 4):
        raise cv.Invalid("PUCK-LED requires an ADC1 pin (GPIO0..GPIO4)")
    if conf.get("inverted") or conf["mode"].get("pullup") or conf["mode"].get("pulldown"):
        raise cv.Invalid("ADC inputs must not be inverted or use pull resistors")
    return conf

def validate_config(config):
    if CORE.target_framework != "esp-idf":
        raise cv.Invalid("PUCK-LED requires the ESP-IDF framework")
    if get_esp32_variant() != VARIANT_ESP32C3:
        raise cv.Invalid("PUCK-LED currently supports only ESP32-C3")
    numbers = [config[key][CONF_NUMBER] for key in ("sensor_a_pin", "sensor_b_pin", "sensor_c_pin", "led_pin")]
    if len(set(numbers)) != 4:
        raise cv.Invalid("All three ADC inputs and the measuring LED must use different pins")
    if not all(math.isfinite(config[key]) for key in ("liters_per_cycle", "calibration_min_span", "phase_hysteresis")):
        raise cv.Invalid("Meter settings must be finite")
    return config

diagnostic = sensor.sensor_schema(accuracy_decimals=0, state_class="measurement", entity_category="diagnostic")
CONFIG_SCHEMA = cv.All(cv.Schema({
    cv.GenerateID(): cv.declare_id(OpticalWaterMeterADC),
    cv.Optional("sensor_a_pin", default="GPIO3"): adc_pin,
    cv.Optional("sensor_b_pin", default="GPIO0"): adc_pin,
    cv.Optional("sensor_c_pin", default="GPIO1"): adc_pin,
    cv.Optional("led_pin", default="GPIO10"): pins.gpio_output_pin_schema,
    cv.Optional("light_increases", default=True): cv.boolean,
    cv.Optional("reverse_direction", default=False): cv.Any(cv.one_of("auto", lower=True), cv.boolean),
    cv.Optional("samples_per_channel", default=16): cv.int_range(min=1, max=64),
    cv.Optional("liters_per_cycle", default=1): cv.float_range(min=0.001, max=1000),
    cv.Optional("calibration_min_span", default=100): cv.float_range(min=1, max=4094),
    cv.Optional("phase_hysteresis", default=8): cv.float_range(min=1, max=20),
    cv.Optional("calibration_cycles", default=2): cv.int_range(min=2, max=8),
    cv.Optional("storage_id", default=0x504C4544): cv.hex_uint32_t,
    cv.Optional("meter_reading"): sensor.sensor_schema(unit_of_measurement="m³", accuracy_decimals=3,
        device_class="water", state_class="total"),
    cv.Optional("test_liters"): sensor.sensor_schema(unit_of_measurement="L", accuracy_decimals=3,
        device_class="water", state_class="measurement"),
    cv.Optional("flow_rate"): sensor.sensor_schema(unit_of_measurement="L/min", accuracy_decimals=2,
        device_class="volume_flow_rate", state_class="measurement"),
    cv.Optional("calibration_status"): text_sensor.text_sensor_schema(),
    **{cv.Optional(key): diagnostic for key in RAW_KEYS + RANGE_KEYS + COUNTERS},
    **{cv.Optional(key): binary_sensor.binary_sensor_schema(entity_category="diagnostic") for key in STATES},
}).extend(cv.polling_component_schema("1s")), validate_config)

async def to_code(config):
    include_builtin_idf_component("esp_adc")
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    for i, phase in enumerate("abc"):
        pin = await cg.gpio_pin_expression(config[f"sensor_{phase}_pin"])
        cg.add(var.set_sensor_pin(i, pin))
    led = await cg.gpio_pin_expression(config["led_pin"])
    cg.add(var.set_led_pin(led))
    direction = config["reverse_direction"]
    if direction == "auto":
        cg.add(var.set_auto_direction())
    else:
        cg.add(var.set_reverse_direction(direction))
    for key in ("light_increases", "samples_per_channel", "liters_per_cycle",
                "calibration_min_span", "phase_hysteresis", "calibration_cycles", "storage_id"):
        cg.add(getattr(var, f"set_{key}")(config[key]))
    # A changed wiring/polarity/sampling profile invalidates saved optical ranges.
    profile = 2166136261
    for value in [config[f"sensor_{p}_pin"][CONF_NUMBER] for p in "abc"] + [
        config["led_pin"][CONF_NUMBER], int(config["led_pin"]["inverted"]),
        int(config["light_increases"]), config["samples_per_channel"], 12, 50]:
        profile = ((profile ^ value) * 16777619) & 0xFFFFFFFF
    cg.add(var.set_input_profile(profile))
    for i, key in enumerate(RAW_KEYS):
        if key in config:
            cg.add(var.set_raw_sensor(i, await sensor.new_sensor(config[key])))
    for i, key in enumerate(RANGE_KEYS):
        if key in config:
            cg.add(var.set_range_sensor(i, await sensor.new_sensor(config[key])))
    for key in COUNTERS + ["meter_reading", "test_liters", "flow_rate"]:
        if key in config:
            cg.add(getattr(var, f"set_{key}_sensor")(await sensor.new_sensor(config[key])))
    for key in STATES:
        if key in config:
            cg.add(getattr(var, f"set_{key}_sensor")(await binary_sensor.new_binary_sensor(config[key])))
    if "calibration_status" in config:
        cg.add(var.set_calibration_status_sensor(await text_sensor.new_text_sensor(config["calibration_status"])))
