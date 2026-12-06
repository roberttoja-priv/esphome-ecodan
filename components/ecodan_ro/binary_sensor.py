import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import binary_sensor

from . import CONF_ECODAN_ID, EcodanRO

DIAG = "diagnostic"

# klucz YAML: (device_class, ikona, entity_category)
# KOLEJNOŚĆ = enum BinarySensorId w ecodan_ids.h
BINARY_SENSORS = {
    "connected": ("connectivity", None, DIAG),
    "power": ("power", None, None),                       # 0x26[3]
    "defrost": (None, "mdi:snowflake-melt", None),        # 0x02[3]
    "forced_dhw_active": (None, "mdi:water-boiler-alert", None),   # 0x28[3]
    "holiday_mode": (None, "mdi:palm-tree", None),        # 0x28[4]
    "dhw_prohibited": (None, "mdi:water-off", None),      # 0x28[5]
    "zone1_heating_prohibited": (None, "mdi:radiator-off", None),  # 0x28[6]
    "zone1_cooling_prohibited": (None, "mdi:snowflake-off", None), # 0x28[7]
    "zone2_heating_prohibited": (None, "mdi:radiator-off", None),  # 0x28[8]
    "zone2_cooling_prohibited": (None, "mdi:snowflake-off", None), # 0x28[9]
    "server_control_mode": (None, "mdi:server-network", DIAG),     # 0x28[10]
    "dhw_temp_drop_mode": (None, "mdi:thermometer-minus", None),   # 0x05[5]==7
    "booster_heater_1": ("heat", None, None),             # 0x14[2]
    "booster_heater_2": ("heat", None, None),             # 0x14[3]
    "immersion_heater": ("heat", None, None),             # 0x14[5]
    "water_pump_1": ("running", "mdi:pump", None),        # 0x15[1]
    "water_pump_2": ("running", "mdi:pump", None),        # 0x15[4]
    "water_pump_3": ("running", "mdi:pump", None),        # 0x15[5]
    "water_pump_4": ("running", "mdi:pump", None),        # 0x16[1]
    "three_way_valve_1": (None, "mdi:valve", None),       # 0x15[6]  (ON = CWU)
    "three_way_valve_2": (None, "mdi:valve", None),       # 0x15[7]
    "thermostat_in1": (None, "mdi:thermostat", None),     # 0x10[1]
    "thermostat_in6": (None, "mdi:thermostat", None),     # 0x10[2]
    "thermostat_in5_outdoor": (None, "mdi:thermostat", None),  # 0x10[3]
    "dhw_schedule_block_active": (None, "mdi:calendar-lock", None),  # stan logiki harmonogramu
}


def _schema(spec):
    dc, icon, cat = spec
    kw = {}
    if dc:
        kw["device_class"] = dc
    if icon:
        kw["icon"] = icon
    if cat:
        kw["entity_category"] = cat
    return binary_sensor.binary_sensor_schema(**kw)


# pojedyncze przełączniki DIP: dip_sw<blok>_<pozycja>, np. dip_sw2_6 (ON = włączony)
DIP_KEYS = {f"dip_sw{blk}_{pos}": (blk, pos) for blk in range(1, 8) for pos in range(1, 9)}

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_ECODAN_ID): cv.use_id(EcodanRO),
        **{cv.Optional(k): _schema(v) for k, v in BINARY_SENSORS.items()},
        **{cv.Optional(k): _schema((None, "mdi:dip-switch", DIAG)) for k in DIP_KEYS},
    }
)


async def to_code(config):
    parent = await cg.get_variable(config[CONF_ECODAN_ID])
    for key, (blk, pos) in DIP_KEYS.items():
        if key in config:
            bs = await binary_sensor.new_binary_sensor(config[key])
            cg.add(parent.set_dip_binary_sensor(blk, pos, bs))
    for key in BINARY_SENSORS:
        if key in config:
            bs = await binary_sensor.new_binary_sensor(config[key])
            cg.add(
                parent.set_binary_sensor(
                    cg.RawExpression(f"esphome::ecodan_ro::BinarySensorId::{key.upper()}"), bs
                )
            )
