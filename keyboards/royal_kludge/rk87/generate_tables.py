# SPDX-License-Identifier: GPL-2.0-or-later
"""Build the RK87's immutable tables from the board layout."""
import json
from pathlib import Path

# Physical matrix column to the GRB triple in one PWM drive slot.
TRIPLES = (4, 5, 2, 3, 1, 0)


def pixels(board):
    rows, cols = board["matrix_size"]["rows"], board["matrix_size"]["cols"]
    if cols != len(TRIPLES) or rows * cols > 256:
        raise ValueError("Unexpected RK87 matrix dimensions")
    result = []
    for led in board["rgb_matrix"]["layout"]:
        row, col = led["matrix"]
        if not (0 <= row < rows and 0 <= col < cols):
            raise ValueError(f"Invalid LED position {row}, {col}")
        result.append(row * cols + TRIPLES[col])
    if len(set(result)) != len(result):
        raise ValueError("Multiple LEDs on the same RK87 PWM triple")
    return result


if __name__ == "__main__":
    layout = json.loads(Path(__file__).with_name("info.json").read_text(encoding="utf-8"))
    print("#pragma once")
    print("#define RK87_PIXELS {" + ", ".join(map(str, pixels(layout))) + "}")
