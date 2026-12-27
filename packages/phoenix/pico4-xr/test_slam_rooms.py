# SPDX-License-Identifier: Unlicense
"""The head tracker's maps of the rooms with a play area (for phoenix/pico4-xr)."""

from __future__ import annotations

import importlib.machinery
import importlib.util
import json
import math
import os
import struct
import tempfile
import unittest
from pathlib import Path
from typing import TYPE_CHECKING

if TYPE_CHECKING:
    from types import ModuleType

HERE = Path(__file__).resolve().parent


def load(name: str) -> ModuleType:
    """Load one of the package's programs, which have no suffix, as a module."""
    loader = importlib.machinery.SourceFileLoader(name.replace("-", "_"), str(HERE / name))
    spec = importlib.util.spec_from_loader(loader.name, loader)
    assert spec is not None
    module = importlib.util.module_from_spec(spec)
    loader.exec_module(module)
    return module


rooms = load("slam-rooms")


def shape(room: int, turn: tuple[float, float] = (1.0, 0.0), shift: tuple[float, float] = (0.0, 0.0)) -> list[tuple[float, ...]]:
    """Return room.h's room_shape of an id, turned and shifted as a tracker saves it."""
    l0, l1, l2 = (1.5 + (room >> bits & 0xFFF) * 0.0002 for bits in (24, 12, 0))
    flat = [(0.0, 0.0), (l0, 0.0), (l0, l1), (l0 - l2, l1)]
    c, s = turn
    return [(-1.5, c * y - s * z + shift[0], s * y + c * z + shift[1]) for y, z in flat]


def map_bytes(uuid: str, points: list[tuple[float, ...]], body: bytes = b"map") -> bytes:
    """Return a map file as PICO OS's tracker writes its head."""
    config = b"16ABDB77A14AAEE341449CD8614E9338"
    head = struct.pack("<4sIQ", b"OCIP", 507, 36) + uuid.encode() + struct.pack("<QIQ", 1798229079, 3, 32) + config
    return head + struct.pack("<BQ", 1, len(points)) + b"".join(struct.pack("<3d", *p) for p in points) + body


def name(n: int) -> str:
    """Return a map's name."""
    return f"{n:08x}-2db1-4919-ac22-a39533374672"


class Rooms(unittest.TestCase):
    """A state folder with maps, and SteamVR's play areas."""

    def setUp(self) -> None:
        """Start with an empty state."""
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.state = Path(folder.name)
        (self.state / "maps").mkdir()
        (self.state / "boundary").mkdir()
        self.time = 1_798_000_000
        self.areas: list[dict[str, object]] = []

    def save(self, number: int, room: int, body: bytes = b"map") -> None:
        """Do as the tracker when it stops in a room: its map gets the next number, and two files stay."""
        self.time += 100
        path = self.state / f"maps/{number}.finchz"
        path.write_bytes(map_bytes(name(room), shape(room, (0.6, 0.8), (3.0, -2.0)), body))
        os.utime(path, (self.time, self.time))
        for old in self.names():
            if self.uuid(old) == name(room) and old != number:
                (self.state / f"maps/{old}.finchz").unlink()
        for old in self.names()[:-2]:
            (self.state / f"maps/{old}.finchz").unlink()

    def names(self) -> list[int]:
        """Return the tracker's map numbers in order."""
        return sorted(int(path.stem) for path in (self.state / "maps").glob("*.finchz"))

    def uuid(self, number: int) -> str:
        """Return the map a number holds."""
        return (self.state / f"maps/{number}.finchz").read_bytes()[16:52].decode()

    def loaded(self) -> list[str]:
        """Return the maps the tracker loads: its two newest."""
        return [self.uuid(number) for number in self.names()[-2:]]

    def set_up(self, room: int, corners: int = 30, area: tuple[float, float] = (1.3, 2.3)) -> None:
        """Set a play area up in SteamVR."""
        universe = rooms.universe_of(f"room-{room:09x}")
        self.areas.append({"universeID": str(universe), "play_area": list(area), "collision_bounds": [[]] * corners})

    def start(self) -> list[str]:
        """Run the program as the tracker's unit does."""
        chaperone = self.state / "chaperone_info.vrchap"
        chaperone.write_text(json.dumps({"universes": self.areas}))
        return rooms.settle(self.state, rooms.set_up([chaperone, self.state / "none"]))

    def test_ids(self) -> None:
        """An id survives the turn and the shift of a session; other shapes have none."""
        for room in (0, 0x123456789, 0x2ABCDEF01, (1 << 36) - 1):
            self.assertEqual(rooms.room_id(shape(room, (0.28, -0.96), (12.0, 7.0))), room)
        # A map leans by half a degree or so over its sessions: the sides are as long as before only in space.
        c, d = math.cos(math.radians(0.7)), math.sin(math.radians(0.7))
        level = shape(0x123456789, (0.28, -0.96), (12.0, 7.0))
        tilted = [(c * x - d * y, d * x + c * y, z) for x, y, z in level]
        self.assertEqual(rooms.room_id(tilted), 0x123456789)
        self.assertIsNone(rooms.room_id(shape(5)[:3]))
        self.assertIsNone(rooms.room_id([(0.0, 0.0, 0.0), (0.0, 4.0, 0.0), (0.0, 4.0, 3.0), (0.0, 0.0, 3.0)]))
        self.assertIsNone(rooms.room_id([(0.0, float("nan"), 0.0)] * 4))
        # FNV-1a, computed apart from this program.
        self.assertEqual(rooms.universe_of("room-123456789"), 6848291029955057484)
        self.assertEqual(rooms.universe_of("room-2abcdef01"), 2013723476107823309)

    def test_dark_starts_forget_nothing(self) -> None:
        """Rooms with a play area outlive any number of sessions that did not know the room."""
        self.save(1, 0xA)
        self.save(2, 0xB)
        self.set_up(0xA)
        self.set_up(0xB, corners=4, area=(2.0, 1.5))
        for session in range(30):
            self.start()
            self.assertEqual(set(self.loaded()), {name(0xA), name(0xB)})
            self.save(self.names()[-1] + 1, 0x1000 + session, b"shelf")
        self.start()
        self.assertEqual(set(self.loaded()), {name(0xA), name(0xB)})
        self.assertEqual(len(list((self.state / "rooms").iterdir())), 2)

    def test_the_last_version_is_kept(self) -> None:
        """A room's map as its last session left it is what comes back, and the kept file is another name of it."""
        self.save(1, 0xA, b"first")
        self.save(2, 0xB)
        self.set_up(0xA)
        self.start()
        self.save(3, 0xA, b"second, after a long session")
        self.start()
        for session in range(3):
            self.save(self.names()[-1] + 1, 0x2000 + session, b"shelf")
        self.start()
        found = [self.state / f"maps/{n}.finchz" for n in self.names()[-2:] if self.uuid(n) == name(0xA)]
        self.assertEqual(len(found), 1)
        self.assertTrue(found[0].read_bytes().endswith(b"second, after a long session"))
        self.assertTrue(found[0].samefile(self.state / f"rooms/{name(0xA)}.finchz"))

    def test_nothing_set_up(self) -> None:
        """Without a play area the tracker's own choice stays: its two newest."""
        self.save(1, 0xA)
        self.save(2, 0xB)
        self.areas.append({"universeID": "7", "play_area": [1, 1], "collision_bounds": [[]] * 4})
        self.assertEqual(self.start(), [])
        self.assertEqual(self.names(), [1, 2])
        self.save(3, 0xC)
        self.assertEqual(self.start(), [])
        self.assertEqual(self.loaded(), [name(0xB), name(0xC)])

    def test_one_room_and_a_visit(self) -> None:
        """Beside one room with a play area the tracker keeps learning the last other room."""
        self.save(1, 0xA)
        self.set_up(0xA)
        for session in range(4):
            self.start()
            self.save(self.names()[-1] + 1, 0xC0 + session)
            self.start()
            self.assertEqual(set(self.loaded()), {name(0xA), name(0xC0 + session)})

    def test_a_quiet_start_changes_nothing(self) -> None:
        """With both rooms in place no file is touched."""
        self.save(1, 0xA)
        self.save(2, 0xB)
        self.set_up(0xA)
        self.set_up(0xB)
        self.start()
        before = {path.name: path.stat().st_ino for path in (self.state / "maps").iterdir()}
        self.assertEqual(self.start(), [])
        self.assertEqual({path.name: path.stat().st_ino for path in (self.state / "maps").iterdir()}, before)

    def test_many_rooms(self) -> None:
        """More rooms than the tracker holds: the two used last, and a limit to what is kept."""
        for room in range(1, 13):
            self.save(self.names()[-1] + 1 if self.names() else 1, room)
            self.set_up(room)
            self.start()
        self.assertEqual(set(self.loaded()), {name(11), name(12)})
        self.assertEqual(len(list((self.state / "rooms").iterdir())), rooms.KEPT_ROOMS)

    def test_strange_files(self) -> None:
        """Files that are no maps, and a play area file that is no JSON, break nothing."""
        self.save(1, 0xA)
        self.set_up(0xA)
        self.start()
        (self.state / "maps/9.finchz").write_bytes(b"OCIP")
        (self.state / "maps/notes.txt").write_text("x")
        (self.state / "maps/x9.finchz").write_bytes(b"")
        self.start()
        self.assertEqual(self.uuid(max(self.names_of_maps())), name(0xA))
        (self.state / "broken").write_bytes(b'{"universes": [{"universeID": 5}, 7]}')
        self.assertEqual(rooms.set_up([self.state / "broken"]), set())
        self.assertEqual(rooms.settle(self.state / "nowhere", {1}), [])
        self.assertEqual(rooms.main(["slam-rooms", str(self.state), str(self.state / "broken")]), 0)

    def names_of_maps(self) -> list[int]:
        """Return the numbers of the files that are the tracker's."""
        return [int(path.stem) for path in (self.state / "maps").glob("*.finchz") if path.stem.isdigit()]

    def test_rooms_from_before_the_ids(self) -> None:
        """A room whose universe came from its map's name keeps it through pico4-slamd's table."""
        self.save(1, 0xA)
        (self.state / "boundary/pico4_rooms.txt").write_text(f"{0xA:09x} old-map-name\nnonsense\n")
        universe = rooms.universe_of("old-map-name")
        self.areas.append({"universeID": str(universe), "play_area": [2, 2], "collision_bounds": [[]] * 9})
        self.start()
        self.assertTrue((self.state / f"rooms/{name(0xA)}.finchz").exists())


if __name__ == "__main__":
    unittest.main()
