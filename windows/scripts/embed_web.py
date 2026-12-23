#!/usr/bin/env python3
"""Embed the static web tree as native Win32 RCDATA, with exact-path lookups."""
import pathlib
import re
import sys

def main(root: pathlib.Path, rc: pathlib.Path, header: pathlib.Path) -> None:
    assets = []
    for path in sorted(root.rglob("*")):
        if path.is_symlink():
            raise ValueError(f"Refusing symlink in web assets: {path}")
        if not path.is_file():
            continue
        name = path.relative_to(root).as_posix()
        if not re.fullmatch(r"[A-Za-z0-9_./-]+", name) or ".." in name:
            raise ValueError(f"Unexpected web asset name: {name}")
        if path.stat().st_size > 4 * 1024 * 1024:
            raise ValueError(f"Web asset too large: {name}")
        assets.append((name, path.resolve().as_posix()))
    if not any(name == "index.html" for name, _ in assets):
        raise ValueError("Missing index.html")
    if len(assets) > 60000:
        raise ValueError("Too many embedded assets")
    # Resource compiler accepts forward slash paths; use octal-safe ASCII names
    # in the generated C++ manifest. RC paths may contain spaces.
    rc.write_text("#pragma code_page(65001)\n" +
                  "\n".join(f'{3000+i} RCDATA "{path}"' for i, (_, path) in enumerate(assets)) + "\n",
                  encoding="utf-8")
    header.write_text("/* Generated; do not edit. */\n" +
                      "\n".join(f'    {{"/{name}", {3000+i}}},' for i, (name, _) in enumerate(assets)) + "\n",
                      encoding="ascii")
if __name__ == "__main__":
    main(*(pathlib.Path(arg) for arg in sys.argv[1:4]))
