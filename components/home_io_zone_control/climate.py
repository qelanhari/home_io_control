"""One room of an Atlantic Zone Control as a thermostat, or the mode of the whole unit when no `zone:` is given."""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import binary_sensor, climate
from esphome.const import CONF_ID, ENTITY_CATEGORY_DIAGNOSTIC

from . import CONF_ZONE_CONTROL_ID, ZoneControl, home_io_zone_control_ns

DEPENDENCIES = ["home_io_zone_control"]

CONF_WAITING = "waiting"
CONF_ZONE = "zone"

MasterClimate = home_io_zone_control_ns.class_("MasterClimate", climate.Climate, cg.Component)
ZoneClimate = home_io_zone_control_ns.class_("ZoneClimate", climate.Climate, cg.Component)

PARENT = {
    cv.GenerateID(CONF_ZONE_CONTROL_ID): cv.use_id(ZoneControl),
    # On while a request waits for the unit to take it.
    cv.Optional(CONF_WAITING): binary_sensor.binary_sensor_schema(
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC, icon="mdi:timer-sand"
    ),
}
ROOM_SCHEMA = (
    climate.climate_schema(ZoneClimate)
    .extend(PARENT)
    .extend({cv.Required(CONF_ZONE): cv.int_range(min=1, max=8)})
    .extend(cv.COMPONENT_SCHEMA)
)
MASTER_SCHEMA = climate.climate_schema(MasterClimate).extend(PARENT).extend(cv.COMPONENT_SCHEMA)


def CONFIG_SCHEMA(config: dict) -> dict:
    """Validate a room, or the whole unit."""
    return (ROOM_SCHEMA if CONF_ZONE in config else MASTER_SCHEMA)(config)


async def to_code(config: dict) -> None:
    """Generate the thermostat."""
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await climate.register_climate(var, config)
    parent = await cg.get_variable(config[CONF_ZONE_CONTROL_ID])
    cg.add(var.set_parent(parent))
    if CONF_WAITING in config:
        cg.add(var.set_waiting_sensor(await binary_sensor.new_binary_sensor(config[CONF_WAITING])))
    if CONF_ZONE not in config:
        cg.add(parent.set_master_climate(var))
        return
    cg.add(var.set_zone(config[CONF_ZONE]))
    cg.add(parent.add_climate(var))
