"""Embed the local dashboard in the hub sketch. Uses the Python standard library."""
from pathlib import Path

root = Path(__file__).resolve().parents[1]
html = (root / "web/dashboard.html").read_text(encoding="utf-8")
assert ')PLANTPAGE"' not in html
(root / "firmware/hub/Dashboard.h").write_text(
    '#pragma once\n#include <Arduino.h>\n'
    'static const char DASHBOARD[] PROGMEM = R"PLANTPAGE(' + html + ')PLANTPAGE";\n',
    encoding="utf-8",
)
