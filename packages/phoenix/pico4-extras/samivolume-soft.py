#!/usr/bin/python3
# SPDX-License-Identifier: Unlicense
"""samivolume образа, но подъём низов обработки Pico ограничен: в неё уходит громкость не тише -6 дБ (иначе на малой громкости +17 дБ на 200 Гц, «как в бочке»)."""
import importlib.machinery, importlib.util, sys
FLOOR = -6
loader = importlib.machinery.SourceFileLoader('samivolume', '/usr/libexec/pico4/samivolume')
spec = importlib.util.spec_from_loader('samivolume', loader); m = importlib.util.module_from_spec(spec); sys.modules['samivolume'] = m; loader.exec_module(m)
full = m.gain_db
m.gain_db = lambda volume: max(full(volume), FLOOR)
sys.exit(m.main(sys.argv[1:]))
