"""The light level an overheard Somfy outdoor light sensor reports."""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import sensor
from esphome.components.home_io_control import IOHomeControlComponent
from esphome.const import (
    DEVICE_CLASS_ILLUMINANCE,
    DEVICE_CLASS_SIGNAL_STRENGTH,
    DEVICE_CLASS_VOLTAGE,
    ENTITY_CATEGORY_DIAGNOSTIC,
    STATE_CLASS_MEASUREMENT,
    UNIT_DECIBEL_MILLIWATT,
    UNIT_LUX,
    UNIT_VOLT,
)
import voluptuous as vol

CONF_RSSI = "rssi"
CONF_BATTERY_VOLTAGE = "battery_voltage"
DEPENDENCIES = ["home_io_control"]

CONF_HOME_IO_CONTROL_ID = "home_io_control_id"
# Not `device_id`: on an entity, that is the ESPHome sub-device.
CONF_IO_DEVICE_ID = "io_device_id"

LightSensor = cg.esphome_ns.namespace("home_io_light_sensor").class_("LightSensor", sensor.Sensor, cg.Component)

RSSI_SCHEMA = sensor.sensor_schema(
    unit_of_measurement=UNIT_DECIBEL_MILLIWATT,
    accuracy_decimals=0,
    device_class=DEVICE_CLASS_SIGNAL_STRENGTH,
    state_class=STATE_CLASS_MEASUREMENT,
    entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
)
BATTERY_SCHEMA = sensor.sensor_schema(
    unit_of_measurement=UNIT_VOLT,
    accuracy_decimals=3,
    device_class=DEVICE_CLASS_VOLTAGE,
    state_class=STATE_CLASS_MEASUREMENT,
    entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
)

CONFIG_SCHEMA = (
    sensor.sensor_schema(
        LightSensor,
        unit_of_measurement=UNIT_LUX,
        accuracy_decimals=0,
        device_class=DEVICE_CLASS_ILLUMINANCE,
        state_class=STATE_CLASS_MEASUREMENT,
    )
    .extend(
        {
            cv.GenerateID(CONF_HOME_IO_CONTROL_ID): cv.use_id(IOHomeControlComponent),
            cv.Required(CONF_IO_DEVICE_ID): cv.All(cv.string_strict, cv.Upper, vol.Match(r"^[0-9A-F]{6}$")),
            cv.Optional(CONF_RSSI): RSSI_SCHEMA,
            cv.Optional(CONF_BATTERY_VOLTAGE): BATTERY_SCHEMA,
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
)


async def to_code(config: dict) -> None:
    """Generate the sensor."""
    var = await sensor.new_sensor(config)
    await cg.register_component(var, config)
    cg.add(var.set_hub(await cg.get_variable(config[CONF_HOME_IO_CONTROL_ID])))
    cg.add(var.set_device_id(config[CONF_IO_DEVICE_ID]))
    if CONF_RSSI in config:
        cg.add(var.set_rssi(await sensor.new_sensor(config[CONF_RSSI])))
    if CONF_BATTERY_VOLTAGE in config:
        cg.add(var.set_battery_voltage(await sensor.new_sensor(config[CONF_BATTERY_VOLTAGE])))
