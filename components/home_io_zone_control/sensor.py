"""Minutes since a room's battery thermostat was last heard talking to the Zone Control."""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import sensor
from esphome.const import (
    DEVICE_CLASS_DURATION,
    DEVICE_CLASS_SIGNAL_STRENGTH,
    ENTITY_CATEGORY_DIAGNOSTIC,
    STATE_CLASS_MEASUREMENT,
    UNIT_DECIBEL_MILLIWATT,
    UNIT_MINUTE,
)
import voluptuous as vol

from . import CONF_ZONE_CONTROL_ID, ZoneControl, home_io_zone_control_ns

CONF_RSSI = "rssi"
DEPENDENCIES = ["home_io_zone_control"]

CONF_THERMOSTAT_ID = "thermostat_id"

ThermostatSilence = home_io_zone_control_ns.class_("ThermostatSilence", sensor.Sensor, cg.PollingComponent)

RSSI_SCHEMA = sensor.sensor_schema(
    unit_of_measurement=UNIT_DECIBEL_MILLIWATT,
    accuracy_decimals=0,
    device_class=DEVICE_CLASS_SIGNAL_STRENGTH,
    state_class=STATE_CLASS_MEASUREMENT,
    entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
)

CONFIG_SCHEMA = (
    sensor.sensor_schema(
        ThermostatSilence,
        unit_of_measurement=UNIT_MINUTE,
        accuracy_decimals=0,
        device_class=DEVICE_CLASS_DURATION,
        state_class=STATE_CLASS_MEASUREMENT,
    )
    .extend(
        {
            cv.GenerateID(CONF_ZONE_CONTROL_ID): cv.use_id(ZoneControl),
            cv.Required(CONF_THERMOSTAT_ID): cv.All(cv.string_strict, cv.Upper, vol.Match(r"^[0-9A-F]{6}$")),
            cv.Optional(CONF_RSSI): RSSI_SCHEMA,
        }
    )
    .extend(cv.polling_component_schema("5min"))
)


async def to_code(config: dict) -> None:
    """Generate the sensor."""
    var = await sensor.new_sensor(config)
    await cg.register_component(var, config)
    cg.add(var.set_device_id(config[CONF_THERMOSTAT_ID]))
    if CONF_RSSI in config:
        cg.add(var.set_rssi(await sensor.new_sensor(config[CONF_RSSI])))
    parent = await cg.get_variable(config[CONF_ZONE_CONTROL_ID])
    cg.add(parent.add_silence(var))
