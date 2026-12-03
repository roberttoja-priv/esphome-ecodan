import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import climate
from esphome.const import CONF_MAX_TEMPERATURE, CONF_MIN_TEMPERATURE

from . import CONF_ECODAN_ID, EcodanRO, ecodan_ns

EcodanClimate = ecodan_ns.class_("EcodanClimate", climate.Climate, cg.Parented.template(EcodanRO))

CONF_ROOM = "room"
CONF_DHW = "dhw"
CONF_STEP = "temperature_step"


def _schema(min_t, max_t, step):
    return climate.climate_schema(EcodanClimate).extend(
        {
            cv.Optional(CONF_MIN_TEMPERATURE, default=min_t): cv.float_range(min=5, max=70),
            cv.Optional(CONF_MAX_TEMPERATURE, default=max_t): cv.float_range(min=5, max=70),
            cv.Optional(CONF_STEP, default=step): cv.positive_float,
        }
    )


CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_ECODAN_ID): cv.use_id(EcodanRO),
        # termostat pokojowy strefy 1 (nastawa działa w trybie "Temperatura pokojowa")
        cv.Optional(CONF_ROOM): _schema(10.0, 30.0, 0.5),
        # termostat CWU (nastawa = "Nastawa CWU (w oknie)")
        cv.Optional(CONF_DHW): _schema(40.0, 60.0, 1.0),
    }
)


async def to_code(config):
    parent = await cg.get_variable(config[CONF_ECODAN_ID])
    for key, ctype, setter in ((CONF_ROOM, 0, "set_room_climate"), (CONF_DHW, 1, "set_dhw_climate")):
        if key in config:
            conf = config[key]
            var = await climate.new_climate(conf)
            await cg.register_parented(var, parent)
            cg.add(var.set_type(ctype))
            cg.add(var.set_limits(conf[CONF_MIN_TEMPERATURE], conf[CONF_MAX_TEMPERATURE], conf[CONF_STEP]))
            cg.add(getattr(parent, setter)(var))
