"""What locks a cover's motor (rain, security...) and for how long, read through home_io_control."""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import sensor, text_sensor
from esphome.components.home_io_control import IOHomeControlComponent
from esphome.const import CONF_ID, DEVICE_CLASS_DURATION, UNIT_SECOND
import voluptuous as vol

DEPENDENCIES = ["home_io_control"]
AUTO_LOAD = ["sensor", "text_sensor"]
MULTI_CONF = True

CONF_HOME_IO_CONTROL_ID = "home_io_control_id"
CONF_IO_DEVICE_ID = "io_device_id"
CONF_ORIGIN = "origin"
CONF_REMAINING_TIME = "remaining_time"

PriorityLock = cg.esphome_ns.namespace("home_io_priority_lock").class_("PriorityLock", cg.PollingComponent)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(PriorityLock),
        cv.GenerateID(CONF_HOME_IO_CONTROL_ID): cv.use_id(IOHomeControlComponent),
        cv.Required(CONF_IO_DEVICE_ID): cv.All(cv.string_strict, cv.Upper, vol.Match(r"^[0-9A-F]{6}$")),
        cv.Optional(CONF_REMAINING_TIME): sensor.sensor_schema(
            unit_of_measurement=UNIT_SECOND, accuracy_decimals=0, device_class=DEVICE_CLASS_DURATION
        ),
        cv.Optional(CONF_ORIGIN): text_sensor.text_sensor_schema(),
    }
).extend(cv.polling_component_schema("60s"))


async def to_code(config: dict) -> None:
    """Generate the lock reader."""
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_hub(await cg.get_variable(config[CONF_HOME_IO_CONTROL_ID])))
    cg.add(var.set_device_id(config[CONF_IO_DEVICE_ID]))
    if CONF_REMAINING_TIME in config:
        cg.add(var.set_remaining_time(await sensor.new_sensor(config[CONF_REMAINING_TIME])))
    if CONF_ORIGIN in config:
        cg.add(var.set_origin(await text_sensor.new_text_sensor(config[CONF_ORIGIN])))
