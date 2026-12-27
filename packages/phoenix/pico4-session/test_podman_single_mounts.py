# SPDX-License-Identifier: Unlicense
"""podman-single-mounts: what reaches the real podman."""

import os
import pathlib
import subprocess
import tempfile
import unittest

WRAPPER = pathlib.Path(__file__).with_name("podman-single-mounts")
VR = "type=bind,source=/opt/steamvr,destination=/opt/steamvr,rw"


class PodmanSingleMounts(unittest.TestCase):
    def reaches(self, *args):
        with tempfile.TemporaryDirectory() as tmp:
            stub = pathlib.Path(tmp, "podman")
            stub.write_text('#!/bin/bash\nprintf "%s\\0" "$@"\n')
            stub.chmod(0o755)
            env = {**os.environ, "PODMAN_REAL": str(stub)}
            out = subprocess.run(["bash", WRAPPER, *args], env=env, check=True, capture_output=True).stdout
        return out.decode().split("\0")[:-1]

    def test_other_commands_pass(self):
        args = ["events", "--filter", "container=a b", "", "*", "$HOME", "a\nb"]
        self.assertEqual(self.reaches(*args), args)

    def test_different_destinations_stay(self):
        args = ["run", "--mount", VR, "--mount", VR.replace("destination=/opt/steamvr", "destination=/data"), "img", "x y"]
        self.assertEqual(self.reaches(*args), args)

    def test_last_of_equal_destinations_stays(self):
        config = "type=bind,source=/c,destination=/c,"
        got = self.reaches("run", "--mount", VR, "--mount", config + "rw", "-e", "A=1", "--mount", VR, "--mount", config + "ro", "img")
        self.assertEqual(got, ["run", "-e", "A=1", "--mount", VR, "--mount", config + "ro", "img"])

    def test_short_names_of_destination(self):
        got = self.reaches("run", "--mount", "type=bind,source=/a,destination=/a", "--mount", "type=bind,src=/a,dst=/a", "img")
        self.assertEqual(got, ["run", "--mount", "type=bind,src=/a,dst=/a", "img"])


if __name__ == "__main__":
    unittest.main()
