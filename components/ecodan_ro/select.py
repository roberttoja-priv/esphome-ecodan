import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import select

from . import CONF_ECODAN_ID, EcodanRO, ecodan_ns

EcodanSelect = ecodan_ns.class_("EcodanSelect", select.Select, cg.Parented.template(EcodanRO))

CONF_ZONE1_HEATING_MODE = "zone1_heating_mode"
CONF_DHW_MODE = "dhw_mode"

# MUSZĄ odpowiadać tablicom Z1_MODE_OPTIONS / DHW_MODE_OPTIONS w ecodan_ro.cpp
# (indeks = wartość wysyłana do FTC). Tylko tryby grzania – bez chłodzenia.
Z1_MODE_OPTIONS = ["Temperatura pokojowa", "Temperatura zasilania", "Krzywa grzewcza"]
DHW_MODE_OPTIONS = ["Normalny", "Eko"]

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_ECODAN_ID): cv.use_id(EcodanRO),
        cv.Optional(CONF_ZONE1_HEATING_MODE): select.select_schema(
            EcodanSelect, icon="mdi:radiator"
        ),
        cv.Optional(CONF_DHW_MODE): select.select_schema(EcodanSelect, icon="mdi:water-boiler"),
    }
)


async def to_code(config):
    parent = await cg.get_variable(config[CONF_ECODAN_ID])
    for key, sel_type, options, setter in (
        (CONF_ZONE1_HEATING_MODE, 0, Z1_MODE_OPTIONS, "set_zone1_mode_select"),
        (CONF_DHW_MODE, 1, DHW_MODE_OPTIONS, "set_dhw_mode_select"),
    ):
        if key in config:
            sel = await select.new_select(config[key], options=options)
            await cg.register_parented(sel, parent)
            cg.add(sel.set_type(sel_type))
            cg.add(getattr(parent, setter)(sel))
