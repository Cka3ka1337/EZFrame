# SPDX-License-Identifier: Unlicense
"""The clocks the settings panel offers are the ones the service accepts: a number of one side only is refused."""

import ast
import re
import unittest
from pathlib import Path

PHOENIX = Path(__file__).resolve().parents[1] / "phoenix"


class ClockListsTest(unittest.TestCase):
    """overpressure-settings.cpp (kClocks) against pico4-clocks.py (LISTS, STOCK)."""

    def test_the_panel_and_the_service_have_the_same_clocks(self) -> None:
        panel = (PHOENIX / "pico4-monado" / "overpressure-settings.cpp").read_text(encoding="utf-8")
        table = panel.split("kClocks[kClockCount] = {", 1)[1].split("};", 1)[0]
        rows = re.findall(r'\{"\w+", (\d+), \{([\d, ]+)\}\}', table)
        service = ast.parse((PHOENIX / "pico4-extras" / "pico4-clocks.py").read_text(encoding="utf-8"))
        names = {n.targets[0].id: n.value for n in service.body if isinstance(n, ast.Assign)}
        self.assertEqual(ast.literal_eval(names["STOCK"]), tuple(int(stock) for stock, _ in rows))
        self.assertEqual(
            ast.literal_eval(names["LISTS"]), tuple(tuple(int(n) for n in steps.split(",")) for _, steps in rows)
        )


if __name__ == "__main__":
    unittest.main()
