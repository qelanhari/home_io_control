"""Atlantic Zone Control (ducted air conditioning with one thermostat per room), driven through home_io_control."""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components.home_io_control import IOHomeControlComponent
from esphome.const import CONF_DEVICE_ID, CONF_ID
import voluptuous as vol

DEPENDENCIES = ["home_io_control"]
AUTO_LOAD = ["binary_sensor", "climate", "select", "sensor"]
MULTI_CONF = True

CONF_HOME_IO_CONTROL_ID = "home_io_control_id"
CONF_REFRESH_INTERVAL = "refresh_interval"
CONF_ZONE_CONTROL_ID = "zone_control_id"

home_io_zone_control_ns = cg.esphome_ns.namespace("home_io_zone_control")
ZoneControl = home_io_zone_control_ns.class_("ZoneControl", cg.Component)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(ZoneControl),
        cv.GenerateID(CONF_HOME_IO_CONTROL_ID): cv.use_id(IOHomeControlComponent),
        cv.Required(CONF_DEVICE_ID): cv.All(cv.string_strict, cv.Upper, vol.Match(r"^[0-9A-F]{6}$")),
        cv.Optional(CONF_REFRESH_INTERVAL, default="30s"): cv.All(
            cv.positive_time_period_milliseconds,
            cv.Range(min=cv.TimePeriod(seconds=10), max=cv.TimePeriod(minutes=10)),
        ),
    }
).extend(cv.COMPONENT_SCHEMA)


async def to_code(config: dict) -> None:
    """Generate the Zone Control."""
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_hub(await cg.get_variable(config[CONF_HOME_IO_CONTROL_ID])))
    cg.add(var.set_device_id(config[CONF_DEVICE_ID]))
    cg.add(var.set_refresh_interval(config[CONF_REFRESH_INTERVAL]))
