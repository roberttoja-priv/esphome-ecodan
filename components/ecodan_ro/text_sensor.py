import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import text_sensor

from . import CONF_ECODAN_ID, EcodanRO

DIAG = "diagnostic"

# klucz YAML: (ikona, entity_category)
# KOLEJNOŚĆ = enum TextSensorId w ecodan_ids.h
TEXT_SENSORS = {
    "operation_mode": ("mdi:heat-pump-outline", None),     # 0x26[4]
    "dhw_mode": ("mdi:water-boiler", None),                # 0x26[5]
    "zone1_heating_mode": ("mdi:radiator", None),          # 0x26[6]
    "zone2_heating_mode": ("mdi:radiator", None),          # 0x26[7]
    "heat_source": ("mdi:fire", None),                     # 0x05[6]
    "dhw_phase": ("mdi:water-boiler", None),               # 0x05[7]
    "multi_zone_status": ("mdi:home-floor-1", DIAG),       # 0x03[8]
    "mixing_valve_status": ("mdi:valve", DIAG),            # 0x15[10]
    "fault_code": ("mdi:alert-circle-outline", None),      # 0x03
    "controller_time": ("mdi:clock-outline", DIAG),        # 0x01
    "firmware_version": ("mdi:chip", DIAG),                # 0x01[7-8]
    "ftc_version": ("mdi:chip", DIAG),                     # 0xC9[6]
    "dhw_schedule_status": ("mdi:calendar-clock", None),   # stan logiki harmonogramu
    "dip_sw1": ("mdi:dip-switch", DIAG),                 # 0x11 – pozycje 1→8 (1 = ON)
    "dip_sw2": ("mdi:dip-switch", DIAG),                 # 0x11 – pozycje 1→8 (1 = ON)
    "dip_sw3": ("mdi:dip-switch", DIAG),                 # 0x11 – pozycje 1→8 (1 = ON)
    "dip_sw4": ("mdi:dip-switch", DIAG),                 # 0x11 – pozycje 1→8 (1 = ON)
    "dip_sw5": ("mdi:dip-switch", DIAG),                 # 0x11 – pozycje 1→8 (1 = ON)
    "dip_sw6": ("mdi:dip-switch", DIAG),                 # 0x11 – pozycje 1→8 (1 = ON)
    "dip_sw7": ("mdi:dip-switch", DIAG),                 # 0x11 – pozycje 1→8 (1 = ON)
}


def _schema(spec):
    icon, cat = spec
    kw = {}
    if icon:
        kw["icon"] = icon
    if cat:
        kw["entity_category"] = cat
    return text_sensor.text_sensor_schema(**kw)


CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_ECODAN_ID): cv.use_id(EcodanRO),
        **{cv.Optional(k): _schema(v) for k, v in TEXT_SENSORS.items()},
    }
)


async def to_code(config):
    parent = await cg.get_variable(config[CONF_ECODAN_ID])
    for key in TEXT_SENSORS:
        if key in config:
            ts = await text_sensor.new_text_sensor(config[key])
            cg.add(
                parent.set_text_sensor(
                    cg.RawExpression(f"esphome::ecodan_ro::TextSensorId::{key.upper()}"), ts
                )
            )
