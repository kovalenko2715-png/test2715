# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""The eval's cases: one decision point each (README.md). Paraphrased from real sessions and
fixes, with no user data. Results are in the editor's real shapes: {"recorded": key} reuses a
result dump_surface.py recorded from a built editor; hand-written ones copy the server's text.
They live in case_areas/<area>_cases.py (README.md, "Add a case": which area, where in it).
"""

import importlib
import sys
import types
from pathlib import Path

# case_areas is the folder beside this file whatever the caller's sys.path or name for this module (no
# __init__.py: check-changed would select every MCP test that says "__init__" when it changes)
_AREAS_DIR = Path(__file__).resolve().parent / "case_areas"
if getattr(sys.modules.get("case_areas"), "__path__", None) != [str(_AREAS_DIR)]:
    for _name in [n for n in sys.modules if n == "case_areas" or n.startswith("case_areas.")]:
        del sys.modules[_name]
    sys.modules["case_areas"] = types.ModuleType("case_areas")
    sys.modules["case_areas"].__path__ = [str(_AREAS_DIR)]

# area -> its cases: every case_areas/<area>_cases.py, in file-name order, so a new area touches no shared file;
# one without a CASES list fails here
AREAS = {path.stem: importlib.import_module(f"case_areas.{path.stem}").CASES for path in sorted(_AREAS_DIR.glob("*_cases.py"))}
CASES = [case for cases in AREAS.values() for case in cases]
