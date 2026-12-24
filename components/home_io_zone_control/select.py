"""The mode of the whole Atlantic Zone Control: stop, heating or cooling."""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import select

from . import CONF_ZONE_CONTROL_ID, ZoneControl, home_io_zone_control_ns

DEPENDENCIES = ["home_io_zone_control"]

CONF_OPTIONS = "options"
MODE_COUNT = 3

MasterModeSelect = home_io_zone_control_ns.class_("MasterModeSelect", select.Select, cg.Component)

CONFIG_SCHEMA = (
    select.select_schema(MasterModeSelect)
    .extend(
        {
            cv.GenerateID(CONF_ZONE_CONTROL_ID): cv.use_id(ZoneControl),
            # The names of stop, heating and cooling, in that order.
            cv.Optional(CONF_OPTIONS, default=["Stop", "Heating", "Cooling"]): cv.All(
                cv.ensure_list(cv.string_strict), cv.Length(min=MODE_COUNT, max=MODE_COUNT)
            ),
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
)


async def to_code(config: dict) -> None:
    """Generate the select."""
    var = await select.new_select(config, options=config[CONF_OPTIONS])
    await cg.register_component(var, config)
    parent = await cg.get_variable(config[CONF_ZONE_CONTROL_ID])
    cg.add(var.set_parent(parent))
    cg.add(parent.set_mode_select(var))
