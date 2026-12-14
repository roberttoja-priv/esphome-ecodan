import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import number
from esphome.const import CONF_INITIAL_VALUE, CONF_MAX_VALUE, CONF_MIN_VALUE, CONF_STEP

from . import CONF_ECODAN_ID, EcodanRO, ecodan_ns

EcodanNumber = ecodan_ns.class_("EcodanNumber", number.Number, cg.Parented.template(EcodanRO))

CONF_DHW_SETPOINT = "dhw_setpoint"
CONF_ZONE1_FLOW_SETPOINT = "zone1_flow_setpoint"


def _validate_range(conf):
    if conf[CONF_MIN_VALUE] >= conf[CONF_MAX_VALUE]:
        raise cv.Invalid("min_value musi być mniejsze od max_value")
    return conf


CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_ECODAN_ID): cv.use_id(EcodanRO),
        cv.Optional(CONF_DHW_SETPOINT): cv.All(
            number.number_schema(
                EcodanNumber,
                unit_of_measurement="°C",
                device_class="temperature",
                icon="mdi:water-thermometer",
            ).extend(
                {
                    cv.Optional(CONF_MIN_VALUE, default=40.0): cv.float_range(min=30, max=70),
                    cv.Optional(CONF_MAX_VALUE, default=60.0): cv.float_range(min=30, max=70),
                    cv.Optional(CONF_STEP, default=1.0): cv.positive_float,
                    # nastawa użyta przy pierwszym starcie (potem pamiętana w flash)
                    cv.Optional(CONF_INITIAL_VALUE, default=45.0): cv.float_range(min=30, max=70),
                }
            ),
            _validate_range,
        ),
        # nastawa temperatury zasilania strefy 1 – działa tylko w trybie "Temperatura zasilania";
        # stan odczytywany z FTC (ramka 0x09), zapis ograniczony do zakresu min/max z FTC
        cv.Optional(CONF_ZONE1_FLOW_SETPOINT): cv.All(
            number.number_schema(
                EcodanNumber,
                unit_of_measurement="°C",
                device_class="temperature",
                icon="mdi:thermometer-water",
            ).extend(
                {
                    cv.Optional(CONF_MIN_VALUE, default=20.0): cv.float_range(min=15, max=60),
                    cv.Optional(CONF_MAX_VALUE, default=45.0): cv.float_range(min=15, max=60),
                    cv.Optional(CONF_STEP, default=0.5): cv.positive_float,
                }
            ),
            _validate_range,
        ),
    }
)


async def to_code(config):
    parent = await cg.get_variable(config[CONF_ECODAN_ID])
    if CONF_DHW_SETPOINT in config:
        conf = config[CONF_DHW_SETPOINT]
        num = await number.new_number(
            conf,
            min_value=conf[CONF_MIN_VALUE],
            max_value=conf[CONF_MAX_VALUE],
            step=conf[CONF_STEP],
        )
        await cg.register_parented(num, parent)
        cg.add(parent.set_dhw_setpoint_number(num))
        cg.add(num.set_type(0))
        cg.add(parent.set_default_dhw_setpoint(conf[CONF_INITIAL_VALUE]))
    if CONF_ZONE1_FLOW_SETPOINT in config:
        conf = config[CONF_ZONE1_FLOW_SETPOINT]
        num = await number.new_number(
            conf,
            min_value=conf[CONF_MIN_VALUE],
            max_value=conf[CONF_MAX_VALUE],
            step=conf[CONF_STEP],
        )
        await cg.register_parented(num, parent)
        cg.add(num.set_type(1))
        cg.add(parent.set_zone1_flow_setpoint_number(num))
