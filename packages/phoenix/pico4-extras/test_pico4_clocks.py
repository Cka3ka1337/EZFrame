# SPDX-License-Identifier: Unlicense
"""The clocks service on a made-up /sys: what it may set, and when it goes back to stock by itself."""

import importlib.util
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
SPEC = importlib.util.spec_from_file_location("pico4_clocks", HERE / "pico4-clocks.py")
clocks = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(clocks)


class ClocksTest(unittest.TestCase):
    """The service's steps, one a second in real life."""

    def setUp(self) -> None:
        """A headset at stock, with the module loaded."""
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        root = Path(folder.name)
        big, prime = "1382400 1958400 2419200", "1401600 1977600 2841600"
        self.files = {
            "preset": "664 2419 2841 587",
            "req": "",
            "mhz": "0",
            "cpu/policy4/scaling_max_freq": "1958400",
            "cpu/policy4/scaling_available_frequencies": big,
            "cpu/policy7/scaling_max_freq": "1977600",
            "cpu/policy7/scaling_available_frequencies": prime,
            "gpu/max_freq": "587000000",
            "gpu/available_frequencies": "305000000 587000000",
            "thermal/thermal_zone0/type": "cpu4-thermal",
            "thermal/thermal_zone0/temp": "50000",
        }
        for name, text in self.files.items():
            (root / name).parent.mkdir(parents=True, exist_ok=True)
            (root / name).write_text(text, encoding="ascii")
        self.root = root
        clocks.PRESET, clocks.REQUEST, clocks.DECODER = root / "preset", root / "req", root / "mhz"
        clocks.CPUS, clocks.GPU, clocks.THERMAL = root / "cpu", root / "gpu", root / "thermal"
        self.service = clocks.Clocks()
        self.asked = 0

    def ask(self, word: str) -> str:
        """Write a request as the panel does and let the service take its next step."""
        self.asked += 1
        path = self.root / "req"
        path.write_text(word, encoding="ascii")
        clocks.os.utime(path, ns=(self.asked, self.asked))
        return self.service.step()

    def test_a_start_is_stock_until_asked(self) -> None:
        self.assertEqual(self.service.step(), "stock 444 1958 1977 587")
        self.assertEqual(self.ask("apply"), "on 664 2419 2841 587")
        self.assertEqual(self.ask("stock"), "stock 444 1958 1977 587")

    def test_only_listed_numbers_are_set(self) -> None:
        for bad in ("700 1958 1977 587", "664 2419 2841", "664 9999 2841 587", "x"):
            (self.root / "preset").write_text(bad, encoding="ascii")
            self.assertEqual(self.ask("apply"), "stock 444 1958 1977 587", bad)

    def test_too_hot_for_seconds_is_stock_again(self) -> None:
        self.ask("apply")
        (self.root / "thermal/thermal_zone0/temp").write_text("95000", encoding="ascii")
        steps = [self.service.step() for _ in range(clocks.HOT_SECONDS)]
        self.assertEqual(steps[-2:], ["on 664 2419 2841 587", "hot 444 1958 1977 587"])

    def test_a_busy_decoder_is_waited_for(self) -> None:
        (self.root / "mhz").unlink()
        (self.root / "mhz").mkdir()  # cannot be written, as the module refuses it during a stream
        self.assertEqual(self.ask("apply"), "wait 444 2419 2841 587")
        (self.root / "mhz").rmdir()
        (self.root / "mhz").write_text("0", encoding="ascii")
        self.assertEqual(self.service.step(), "on 664 2419 2841 587")

    def test_without_the_module_the_rest_still_works(self) -> None:
        (self.root / "mhz").unlink()
        self.assertEqual(self.ask("apply"), "on 444 2419 2841 587")


if __name__ == "__main__":
    unittest.main()
