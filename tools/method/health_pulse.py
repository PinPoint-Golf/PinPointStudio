#!/usr/bin/env python3
"""health_pulse.py — quick 10-line repository health and governance drift pulse.

Reports live counts straight from the working tree:
  - HEAD commit & date
  - Approved exception counts in governance/allowlists/*.txt
  - A13 ownership lint cells locked vs. pending (src/Gui/tests/architecture_lint_test.cpp)
  - Remaining "not built yet" markers in governance/artefacts/information_model.md
  - WriteKey<Owner> friend count in src/DomainModel/write_keys.h

Usage:
  python3 tools/method/health_pulse.py
  python3 tools/method/health_pulse.py --self-test
"""

from __future__ import annotations

import pathlib
import re
import subprocess
import sys
from typing import Dict, Tuple


def repo_root() -> pathlib.Path:
    p = subprocess.run(
        ["git", "rev-parse", "--show-toplevel"],
        capture_output=True,
        text=True,
        check=True,
    )
    return pathlib.Path(p.stdout.strip()).resolve()


def head_summary(root: pathlib.Path) -> str:
    p = subprocess.run(
        ["git", "log", "-1", "--format=%h (%cs) %s"],
        cwd=root,
        capture_output=True,
        text=True,
        check=True,
    )
    return p.stdout.strip()


def count_allowlist(path: pathlib.Path) -> Tuple[int, int]:
    """Return (entries, total_findings) for a pipe-delimited allowlist file."""
    entries = 0
    findings = 0
    for raw in path.read_text(encoding="utf-8", errors="replace").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        parts = [p.strip() for p in line.split("|")]
        if len(parts) >= 3 and parts[2].isdigit():
            entries += 1
            findings += int(parts[2])
    return entries, findings


def count_a13_scopes(lint_cpp: pathlib.Path) -> Tuple[int, int, Dict[str, int]]:
    """Return (locked_cells, pending_cells, by_phase) from ownershipScopes()."""
    text = lint_cpp.read_text(encoding="utf-8", errors="replace")
    m = re.search(r"ownershipScopes\(\)\s*\{(.*?)\n\}", text, re.S)
    if not m:
        return 0, 0, {}
    block = m.group(1)
    locked = 0
    pending = 0
    by_phase: Dict[str, int] = {}
    for row in re.finditer(r'\{\s*"[^"]+"\s*,\s*\{([^}]+)\}\s*\}', block):
        for cell in row.group(1).split(","):
            tok = cell.strip()
            if tok == "LOCKED":
                locked += 1
            elif tok.startswith('"') and tok.endswith('"'):
                phase = tok.strip('"')
                pending += 1
                by_phase[phase] = by_phase.get(phase, 0) + 1
    return locked, pending, by_phase


def count_im_not_built(im_path: pathlib.Path) -> int:
    text = im_path.read_text(encoding="utf-8", errors="replace")
    return len(re.findall(r"\bnot built yet\b", text, re.IGNORECASE))


def count_write_key_friends(keys_path: pathlib.Path) -> int:
    if not keys_path.exists():
        return 0
    text = keys_path.read_text(encoding="utf-8", errors="replace")
    return len(re.findall(r"^\s*friend\b", text, re.M))


def print_pulse(root: pathlib.Path) -> int:
    al_dir = root / "governance" / "allowlists"
    arch_e, arch_f = count_allowlist(al_dir / "architecture_allowlist.txt")
    ds_e, ds_f = count_allowlist(al_dir / "design_system_allowlist.txt")
    qml_e, qml_f = count_allowlist(al_dir / "qml_rule_allowlist.txt")
    locked, pending, by_phase = count_a13_scopes(root / "src" / "Gui" / "tests" / "architecture_lint_test.cpp")
    not_built = count_im_not_built(root / "governance" / "artefacts" / "information_model.md")
    wk_friends = count_write_key_friends(root / "src" / "DomainModel" / "write_keys.h")

    phase_str = ", ".join(f"{k}:{v}" for k, v in sorted(by_phase.items())) or "none"
    total_cells = locked + pending
    pct = (100.0 * locked / total_cells) if total_cells else 0.0

    print("=== PinPoint Studio Health Pulse ===")
    print(f"HEAD:                 {head_summary(root)}")
    print(f"Architecture debt:    {arch_e} lines, {arch_f} findings (governance/allowlists/architecture_allowlist.txt)")
    print(f"Design-system debt:   {ds_e} lines, {ds_f} findings (governance/allowlists/design_system_allowlist.txt)")
    print(f"QML-rule debt (W12):  {qml_e} lines, {qml_f} findings (governance/allowlists/qml_rule_allowlist.txt)")
    print(f"A13 ownership scopes: {locked}/{total_cells} cells locked ({pct:.1f}%), {pending} pending ({phase_str})")
    print(f"IM 'not built yet':   {not_built} occurrence(s)")
    print(f"WriteKey friends:     {wk_friends} (expected: 3)")
    print("====================================")
    return 0


def run_self_test() -> int:
    root = repo_root()
    al_dir = root / "governance" / "allowlists"
    arch_e, arch_f = count_allowlist(al_dir / "architecture_allowlist.txt")
    locked, pending, _ = count_a13_scopes(root / "src" / "Gui" / "tests" / "architecture_lint_test.cpp")
    wk_friends = count_write_key_friends(root / "src" / "DomainModel" / "write_keys.h")
    assert arch_e > 0 and arch_f >= arch_e, (arch_e, arch_f)
    assert locked > 100 and (locked + pending) > 100, (locked, pending)
    assert wk_friends == 3, wk_friends
    print("health_pulse.py self-test: passed.")
    return 0


def main() -> int:
    if "--self-test" in sys.argv[1:]:
        return run_self_test()
    return print_pulse(repo_root())


if __name__ == "__main__":
    raise SystemExit(main())
