import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import sensor

from . import CONF_ECODAN_ID, EcodanRO

T = ("°C", "temperature", "measurement", 1)
DIAG = "diagnostic"

# klucz YAML: (jednostka, device_class, state_class, miejsca po przecinku[, ikona[, entity_category]])
# KOLEJNOŚĆ = kolejność enuma SensorId w ecodan_ids.h (plik generowany: tools/gen_ids.py)
SENSORS = {
    # --- temperatury instalacji ---
    "outside_temperature": T,                      # 0x0B[11] /2-40
    "flow_temperature": T,                         # 0x0C[1-2]  zasilanie z PC
    "return_temperature": T,                       # 0x0C[4-5]  powrót do PC
    "flow_return_delta": ("K", None, "measurement", 1, "mdi:delta"),
    "dhw_temperature": T,                          # 0x0C[7-8]  THW5 (zasobnik)
    "dhw_temperature_2": T,                        # 0x0C[10-11] THW5A
    "zone1_room_temperature": T,                   # 0x0B[1-2]
    "zone2_room_temperature": T,                   # 0x0B[3-4]
    "zone1_flow_temperature": T,                   # 0x0D THW6
    "zone1_return_temperature": T,                 # 0x0D THW7
    "zone1_flow_return_delta": ("K", None, "measurement", 1, "mdi:delta"),  # THW6 - THW7
    "buffer_supply_loss": ("K", None, "measurement", 1, "mdi:thermometer-minus"),  # THW1 - THW6
    "zone1_estimated_flow_rate": ("L/min", "volume_flow_rate", "measurement", 0, "mdi:waves-arrow-right"),
    "zone2_flow_temperature": T,                   # 0x0D THW8
    "zone2_return_temperature": T,                 # 0x0D THW9
    "boiler_flow_temperature": T,                  # 0x0E THWB1
    "boiler_return_temperature": T,                # 0x0E THWB2
    "mixing_tank_temperature": T,                  # 0x0F THW10 (bufor / sprzęgło)
    # --- obieg chłodniczy ---
    "refrigerant_liquid_temperature": T,           # 0x0B[8-9] TH2
    "condensing_temperature": T,                   # 0x0F[4-5]
    "discharge_temperature": T,                    # 0x0F[7] TH4
    "liquid_pipe_temperature": T,                  # 0x0F[8] TH3
    "two_phase_pipe_temperature": T,               # 0x0F[9] TH6
    "suction_temperature": T,                      # 0x0F[10] TH32
    "heat_sink_temperature": T,                    # 0x0F[11] TH8
    "compressor_surface_temperature": T,           # 0x0F[12] TH33
    "superheat": ("K", None, "measurement", 1, "mdi:thermometer-chevron-up"),
    "subcool": ("K", None, "measurement", 1, "mdi:thermometer-chevron-down"),
    "compressor_frequency": ("Hz", "frequency", "measurement", 0, "mdi:sine-wave"),
    "flow_rate": ("L/min", "volume_flow_rate", "measurement", 0, "mdi:waves-arrow-right"),
    "output_power": ("kW", "power", "measurement", 0),          # 0x07[6]
    "input_power_band": ("kW", "power", "measurement", 0),      # 0x07[4] (dolna granica przedziału)
    # --- nastawy (tylko odczyt) ---
    "zone1_room_setpoint": T,                      # 0x09[1-2]
    "zone2_room_setpoint": T,                      # 0x09[3-4]
    "zone1_flow_setpoint": T,                      # 0x09[5-6]
    "zone2_flow_setpoint": T,                      # 0x09[7-8]
    "legionella_setpoint": T,                      # 0x09[9-10]
    "dhw_max_temp_drop": ("K", None, "measurement", 1, "mdi:thermometer-minus"),
    "flow_temperature_max": T,                     # 0x09[12]
    "flow_temperature_min": T,                     # 0x09[13]
    "dhw_setpoint": T,                             # 0x26[8-9] – nastawa CWU zgłaszana przez FTC
    "heating_flow_setpoint": T,                    # 0x26[10-11]
    # --- liczniki / diagnostyka ---
    "compressor_run_hours": ("h", "duration", "total_increasing", 0, "mdi:timer-outline"),
    "refrigerant_fault_code": (None, None, None, 0, "mdi:alert-circle-outline", DIAG),
    "fault_code_number": (None, None, None, 0, "mdi:alert-circle-outline", DIAG),
    # --- energia za POPRZEDNIĄ dobę: FTC aktualizuje wartość raz dziennie, tuż przed północą ---
    # bez state_class: to nie jest licznik narastający (zmienia się w obie strony)
    "energy_consumed_heating": ("kWh", "energy", None, 2),
    "energy_consumed_cooling": ("kWh", "energy", None, 2),
    "energy_consumed_dhw": ("kWh", "energy", None, 2),
    "energy_delivered_heating": ("kWh", "energy", None, 2),
    "energy_delivered_cooling": ("kWh", "energy", None, 2),
    "energy_delivered_dhw": ("kWh", "energy", None, 2),
    "cop_heating": (None, None, "measurement", 2, "mdi:chart-line"),
    "cop_dhw": (None, None, "measurement", 2, "mdi:chart-line"),
    "cop_total": (None, None, "measurement", 2, "mdi:chart-line"),
    # --- diagnostyka łącza CN105 ---
    "rx_bytes": ("B", None, "total_increasing", 0, "mdi:download-network", DIAG),
    "rx_valid_frames": (None, None, "total_increasing", 0, "mdi:check-network", DIAG),
    "rx_checksum_errors": (None, None, "total_increasing", 0, "mdi:alert-network", DIAG),
}


def _schema(spec):
    unit, dc, sc, acc, *rest = spec
    kw = {"accuracy_decimals": acc}
    if unit:
        kw["unit_of_measurement"] = unit
    if dc:
        kw["device_class"] = dc
    if sc:
        kw["state_class"] = sc
    if len(rest) > 0 and rest[0]:
        kw["icon"] = rest[0]
    if len(rest) > 1 and rest[1]:
        kw["entity_category"] = rest[1]
    return sensor.sensor_schema(**kw)


CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_ECODAN_ID): cv.use_id(EcodanRO),
        **{cv.Optional(key): _schema(spec) for key, spec in SENSORS.items()},
    }
)


async def to_code(config):
    parent = await cg.get_variable(config[CONF_ECODAN_ID])
    for key in SENSORS:
        if key in config:
            sens = await sensor.new_sensor(config[key])
            cg.add(
                parent.set_sensor(
                    cg.RawExpression(f"esphome::ecodan_ro::SensorId::{key.upper()}"), sens
                )
            )
