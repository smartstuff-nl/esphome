"""Direct ALS-PT19 acquisition for the ESP32-C3 PUCK-LED."""
import esphome.codegen as cg

DEPENDENCIES = ["esp32"]
AUTO_LOAD = ["sensor", "text_sensor", "binary_sensor", "optical_meter_core"]
ns = cg.esphome_ns.namespace("optical_water_meter_adc")
OpticalWaterMeterADC = ns.class_("OpticalWaterMeterADC", cg.PollingComponent)
