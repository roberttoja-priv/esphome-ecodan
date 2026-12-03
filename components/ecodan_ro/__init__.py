"""Ecodan (Mitsubishi ATW) CN105 – komponent ESPHome.

Odczyt wszystkich znanych danych z FTC przez CN105 + ograniczone sterowanie:
  * zasilanie (ON/standby)
  * tryb pracy: tryb grzania strefy 1, tryb CWU (normalny/eko)
  * nastawa CWU
  * wymuszenie grzania CWU
  * blokada CWU poza oknami harmonogramu (logika okien w YAML)
"""

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import uart
from esphome.const import CONF_ID

CODEOWNERS = ["@robcio"]
DEPENDENCIES = ["uart"]
AUTO_LOAD = ["sensor", "binary_sensor", "text_sensor", "switch", "select", "number", "climate"]

CONF_ECODAN_ID = "ecodan_ro_id"
CONF_READ_ONLY = "read_only"
CONF_POLL_INTERVAL = "poll_interval"

ecodan_ns = cg.esphome_ns.namespace("ecodan_ro")
EcodanRO = ecodan_ns.class_("EcodanRO", cg.Component, uart.UARTDevice)

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(EcodanRO),
            # True = żadne ramki SET nie są wysyłane (czysty podgląd)
            cv.Optional(CONF_READ_ONLY, default=False): cv.boolean,
            # co ile startuje pełny cykl odpytywania (ok. 21 zapytań)
            cv.Optional(
                CONF_POLL_INTERVAL, default="10s"
            ): cv.positive_time_period_milliseconds,
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(uart.UART_DEVICE_SCHEMA)
)

FINAL_VALIDATE_SCHEMA = uart.final_validate_device_schema(
    "ecodan_ro",
    baud_rate=2400,
    require_tx=True,
    require_rx=True,
    parity="EVEN",
    stop_bits=1,
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await uart.register_uart_device(var, config)
    cg.add(var.set_read_only(config[CONF_READ_ONLY]))
    cg.add(var.set_poll_interval(config[CONF_POLL_INTERVAL]))
