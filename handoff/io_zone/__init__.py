"""Composant ESPHome `io_zone` : entrées de la Zone Control Atlantic, lues et écrites par la radio io.

La lecture est libre ; l'écriture n'accepte que les entrées déclarées sous `writable:`.
"""

import esphome.codegen as cg
import esphome.config_validation as cv
import esphome.final_validate as fv
from esphome.components.home_io_control import IOHomeControlComponent
from esphome.const import CONF_DEVICE_ID, CONF_ID, CONF_LENGTH, CONF_MAX_VALUE, CONF_MIN_VALUE, CONF_OFFSET
import voluptuous as vol

DEPENDENCIES = ["home_io_control"]

CONF_HUB_ID = "home_io_control_id"
CONF_WRITABLE = "writable"
TAHOMA_NODE_ID = "AAAAAA"

IoZone = cg.esphome_ns.namespace("io_zone").class_("IoZone", cg.Component)


def _entry_range(entry: dict) -> dict:
    """Refuse des bornes inversées ou trop grandes pour la longueur de l'entrée."""
    if not entry[CONF_MIN_VALUE] <= entry[CONF_MAX_VALUE] < 1 << (8 * entry[CONF_LENGTH]):
        raise cv.Invalid("il faut min_value <= max_value, et max_value dans la longueur de l'entrée")
    return entry


ENTRY_SCHEMA = cv.All(
    {
        cv.Required(CONF_OFFSET): cv.hex_int_range(min=0, max=0x03FF),
        cv.Required(CONF_LENGTH): cv.int_range(min=1, max=4),
        cv.Required(CONF_MIN_VALUE): cv.hex_uint32_t,
        cv.Required(CONF_MAX_VALUE): cv.hex_uint32_t,
    },
    _entry_range,
)

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(IoZone),
        cv.GenerateID(CONF_HUB_ID): cv.use_id(IOHomeControlComponent),
        cv.Required(CONF_DEVICE_ID): cv.All(cv.string_strict, cv.Upper, vol.Match(r"^[0-9A-F]{6}$")),
        cv.Optional(CONF_WRITABLE, default=[]): cv.ensure_list(ENTRY_SCHEMA),
    }
).extend(cv.COMPONENT_SCHEMA)


def _own_node_id(config: dict) -> dict:
    """Refuse d'écrire sous l'identifiant de la TaHoma : la carte pourrait écrire dans sa session, donc ailleurs."""
    hub = fv.full_config.get()["home_io_control"]
    hubs = hub if isinstance(hub, list) else [hub]
    if config[CONF_WRITABLE] and any(str(entry["node_id"]).upper() == TAHOMA_NODE_ID for entry in hubs):
        raise cv.Invalid(f"`writable` interdit avec l'identifiant de la TaHoma ({TAHOMA_NODE_ID})")
    return config


FINAL_VALIDATE_SCHEMA = _own_node_id


async def to_code(config: dict) -> None:
    """Génère le composant."""
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_hub(await cg.get_variable(config[CONF_HUB_ID])))
    cg.add(var.set_device_id(config[CONF_DEVICE_ID]))
    for entry in config[CONF_WRITABLE]:
        cg.add(
            var.add_writable(
                entry[CONF_OFFSET], entry[CONF_LENGTH], entry[CONF_MIN_VALUE], entry[CONF_MAX_VALUE]
            )
        )
