#!/usr/bin/env python3
"""Generuje components/ecodan_ro/ecodan_ids.h z kluczy w sensor.py / binary_sensor.py / text_sensor.py.
Uruchom po dodaniu nowej encji: python3 tools/gen_ids.py"""
import ast, pathlib
root = pathlib.Path(__file__).resolve().parent.parent / "components" / "ecodan_ro"
def keys(fname, var):
    tree = ast.parse((root / fname).read_text())
    for node in tree.body:
        if isinstance(node, ast.Assign) and node.targets[0].id == var:
            return [k.value for k in node.value.keys]
    raise SystemExit(f"{var} not found in {fname}")
out = ["// PLIK GENEROWANY przez tools/gen_ids.py – nie edytuj ręcznie", "#pragma once", "#include <cstdint>", "",
       "namespace esphome {", "namespace ecodan_ro {", ""]
for enum, fname, var in (("SensorId", "sensor.py", "SENSORS"),
                         ("BinarySensorId", "binary_sensor.py", "BINARY_SENSORS"),
                         ("TextSensorId", "text_sensor.py", "TEXT_SENSORS")):
    out.append(f"enum class {enum} : uint8_t {{")
    out += [f"  {k.upper()}," for k in keys(fname, var)]
    out += ["  COUNT_,", "};", ""]
out += ["}  // namespace ecodan_ro", "}  // namespace esphome", ""]
(root / "ecodan_ids.h").write_text("\n".join(out))
print("ok")
