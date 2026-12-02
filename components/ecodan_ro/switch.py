import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import switch

from . import CONF_ECODAN_ID, EcodanRO, ecodan_ns

EcodanSwitch = ecodan_ns.class_("EcodanSwitch", switch.Switch, cg.Parented.template(EcodanRO))

CONF_POWER = "power"
CONF_FORCED_DHW = "forced_dhw"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_ECODAN_ID): cv.use_id(EcodanRO),
        cv.Optional(CONF_POWER): switch.switch_schema(EcodanSwitch, icon="mdi:power"),
        cv.Optional(CONF_FORCED_DHW): switch.switch_schema(
            EcodanSwitch, icon="mdi:water-boiler-alert"
        ),
    }
)


async def to_code(config):
    parent = await cg.get_variable(config[CONF_ECODAN_ID])
    for key, sw_type, setter in (
        (CONF_POWER, 0, "set_power_switch"),
        (CONF_FORCED_DHW, 1, "set_forced_dhw_switch"),
    ):
        if key in config:
            sw = await switch.new_switch(config[key])
            await cg.register_parented(sw, parent)
            cg.add(sw.set_type(sw_type))
            cg.add(getattr(parent, setter)(sw))
