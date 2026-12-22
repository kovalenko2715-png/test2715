# (c) Eduardo Doria and contributors
# SPDX-License-Identifier: MIT
"""A scene or prefab text from before scene format 13 / prefab version 12 with its rotations as the
current editor writes them: {x, y, z, w} by name instead of four numbers [w, x, y, z], inline or one
a line as older tools dumped them (#579). For
tests that compare a re-save with a file or golden captured before: the migration's only change to
a rotation. The keys are StreamMigrations.cpp's kStoredRotations; any other four numbers (a shader
uniform named rotation) are left alone."""
from __future__ import annotations

import re

# (component, [list,] key) below a GameObject's `components:`
ROTATION_PATHS = {
    ("transform", "rotation"), ("transform", "billboardRotation"),
    ("rigidbody", "inertiaTensorRotation"), ("rigidbody", "colliders", "rotation"),
    ("instancedmesh", "instances", "rotation"),
    ("bone", "bindRotation"),
    ("joint3d", "motorTargetRotation"), ("joint3d", "targetRotation"),
    ("rotationtween", "startRotation"), ("rotationtween", "endRotation"),
}
POSITIONAL = re.compile(r"^(\s*(?:- )?)(\w+): \[([^,\[\]]+), ([^,\]]+), ([^,\]]+), ([^,\]]+)\]$")
# the same four numbers as a block sequence, one `- n` a line
BLOCK_KEY = re.compile(r"^(\s*(?:- )?)(\w+):$")
BLOCK_ITEM = re.compile(r"^(\s*)- ([-+.\w]+)$")


def named(text: str) -> str:
    out: list[str] = []
    parents: list[tuple[int, str]] = []   # (indent of the key, key) of the mapping keys above the line
    lines = text.splitlines(keepends=True)
    i = 0
    while i < len(lines):
        line = lines[i]
        i += 1
        body = line.rstrip("\r\n")
        stripped = body.lstrip()
        if not stripped or stripped.startswith("#"):
            out.append(line)
            continue
        indent = len(body) - len(stripped)
        if stripped.startswith("- "):
            indent, stripped = indent + 2, stripped[2:]
        while parents and parents[-1][0] >= indent:
            parents.pop()
        keys = [key for _, key in parents]
        match = POSITIONAL.match(body) or BLOCK_KEY.match(body)
        if match and "components" in keys:
            below = tuple(keys[len(keys) - keys[::-1].index("components"):]) + (match.group(2),)
            numbers = list(match.groups()[2:]) if match.re is POSITIONAL else _block_numbers(lines, i)
            if below in ROTATION_PATHS and numbers:
                w, x, y, z = numbers
                line = f"{match.group(1)}{match.group(2)}: {{x: {x}, y: {y}, z: {z}, w: {w}}}" + line[len(body):]
                i += 0 if match.re is POSITIONAL else 4
                out.append(line)
                continue
        if stripped.endswith(":"):
            parents.append((indent, stripped[:-1]))
        out.append(line)
    return "".join(out)


def _block_numbers(lines: list[str], start: int) -> list[str]:
    """The four numbers of a block sequence `- n` starting at lines[start] (as a Python yaml dump
    writes one), none when it is not exactly four"""
    items = [BLOCK_ITEM.match(line.rstrip("\r\n")) for line in lines[start:start + 5]]
    if len(items) < 4 or not all(items[:4]) or len({m.group(1) for m in items[:4]}) != 1:
        return []
    if len(items) == 5 and items[4] and items[4].group(1) == items[0].group(1):
        return []
    return [m.group(2) for m in items[:4]]
