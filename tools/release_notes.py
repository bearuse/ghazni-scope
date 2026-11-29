#!/usr/bin/env python3
"""The release notes of one version: its section of CHANGELOG.md.
    tools/release_notes.py 0.12.1 [CHANGELOG.md]
Exits with 1 if the changelog has no section for that version (a release
without its notes is refused). Used by .github/workflows/release.yml.
MIT License - see LICENSE."""
import re, sys


def notes(version, text):
    out, inside = [], False
    for line in text.splitlines():
        m = re.match(r"^## +v?([0-9][^ ]*)", line)
        if m:
            if inside:
                break
            inside = m.group(1) == version
            continue
        if inside:
            out.append(line)
    if not inside and not out:
        return None
    return "\n".join(out).strip() + "\n"


if __name__ == "__main__":
    v = sys.argv[1].lstrip("v")
    path = sys.argv[2] if len(sys.argv) > 2 else "CHANGELOG.md"
    n = notes(v, open(path, encoding="utf-8").read())
    if n is None:
        sys.exit(f"{path}: no section '## {v}'")
    sys.stdout.write(n)
