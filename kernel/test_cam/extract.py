# SPDX-License-Identifier: GPL-2.0-only
"""extract.py <дерево ядра | --git> <куда> : вынуть из camss настоящие функции (vfe_buf_timestamp, vfe_buf_done, vfe_wm_look, vfe_wm_done или старый вызов из vfe_isr) для модели test_cam.c"""

import re, sys, pathlib, subprocess

T, o = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
ref = sys.argv[3] if len(sys.argv) > 3 else None
C = "drivers/media/platform/qcom/camss/"
rd = lambda f: (
    subprocess.run(["git", "show", ref + ":" + C + f], cwd=T, capture_output=True, text=True, check=True).stdout
    if ref
    else (T / C / f).read_text()
)


def func(s, name):
    m = re.search(r"^(static )?[\w ]+[ *]" + name + r"\([^;{]*\)\n\{", s, re.M)
    assert m, name
    i = s.index("\n}\n", m.end())
    return s[m.start() : i + 3]


v = rd("camss-vfe.c")
w = rd("camss-vfe-480.c")
out = [func(v, "vfe_buf_timestamp"), func(v, "vfe_buf_done")]
if "vfe_wm_done" in w:
    m = re.search(r"(#define WM_UNMATCHED_\w+[^\n]*\n)+", w)
    out.append(m[0] if m else "")
    m = re.search(r"^struct vfe_wm_state \{.*?^\};\n", w, re.M | re.S)
    out.append(m[0] if m else "")
    if "vfe_wm_look" in w:
        out.append("#define V2 1\n" + func(w, "vfe_wm_look"))
    out.append(func(w, "vfe_wm_done"))
else:
    out.append(
        "static void vfe_wm_done(struct vfe_device *vfe, int i)\n{\n\tstruct camss_buf_done_info info = {0};\n\tvfe_buf_done(vfe, i, &info);\n}\n"
    )
s = "\n".join(out)
s = s if "sof_ticks; //" in rd("camss-csid.h") or True else s
o.write_text(s)
print(o, len(s))
