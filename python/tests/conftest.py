"""pytest setup: make python/ importable (nnue_train) and find the compiled modules.

The modules come from either an installed wheel (`pip install .`) or the CMake
build directory on PYTHONPATH (CTest sets it for `python_tests`).
"""
import sys
from pathlib import Path

PYTHON_DIR = Path(__file__).resolve().parent.parent
REPO = PYTHON_DIR.parent
if str(PYTHON_DIR) not in sys.path:
    sys.path.insert(0, str(PYTHON_DIR))
