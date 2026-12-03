#!/usr/bin/env python3
"""guardrails.py — mechanical commit and agent checks for this repository.

Enforces rules that prose cannot hold on its own:
  1. Allowlists only shrink (no added lines, no raised counts, no tag rewrites).
  2. Diff-scoped copy-paste detection over production code (no new clones,
     zero legacy allowlist).
  3. No commented-out test assertions, and verbatim listing of any removed
     test assertions.
  4. Protection of the guardrail scripts, git hooks, lint tests and model docs.
  5. Raw pre-commit facts sheet on every commit.

Usage:
  python3 tools/method/guardrails.py pre-commit
  python3 tools/method/guardrails.py commit-msg <msg-file>
  python3 tools/method/guardrails.py allowlist-check [--staged | --working]
  python3 tools/method/guardrails.py cpd-diff [--staged | --working | --base REV] [--min-tokens N]
  python3 tools/method/guardrails.py agent-hook          # reads PreToolUse JSON on stdin
  python3 tools/method/guardrails.py install-hook        # installs .git/hooks/{pre-commit,commit-msg}
  python3 tools/method/guardrails.py --self-test         # runs fixture tests in a temp dir
"""

from __future__ import annotations

import argparse
import collections
import csv
import io
import json
import os
import pathlib
import re
import shutil
import stat
import subprocess
import sys
import tempfile
from typing import Dict, Iterable, List, Optional, Sequence, Set, Tuple

# ── Repository paths & classification ────────────────────────────────────────

CAGE_FILES = {
    "tools/method/guardrails.py",
}

CAGE_PREFIXES = (
    ".git/hooks/",
    ".claude/",
)

REFEREE_FILES = {
    "governance/AGENTS.md",
    "governance/artefacts/information_model.md",
    "governance/artefacts/lifecycle_model.md",
}

REFEREE_GLOBS = (
    re.compile(r"^src/(Gui|Core)/tests/.*_lint_test\.cpp$"),
)

ALLOWLIST_RE = re.compile(r"(^|/)[^/]*allowlist[^/]*\.txt$", re.IGNORECASE)

PROD_ROOTS = ("src/", "tools/")
PROD_EXTS = {".cpp", ".cc", ".cxx", ".h", ".hpp", ".py"}

TEST_PATH_RE = re.compile(
    r"(^|/)(tests|capture_rig|cabin_run_samples)/"
    r"|(_test|_selftest)\.(cpp|cc|h|hpp|py)$"
    r"|(^|/)test_[^/]+\.(cpp|cc|h|hpp|py)$"
    r"|(^|/)(fake_|reanalysis_stubs|owner_rig|owner_harness|session_test_access)"
)

CPD_SKIP_FILES = {
    "src/Vocabulary/Metrics/gate_catalogue_body.h",
    "src/Vocabulary/Metrics/gate_catalogue_club.h",
    "src/Vocabulary/Metrics/metric_catalogue_manifest.cpp",
}

ASSERTION_RE = re.compile(
    r"\b(QVERIFY|QVERIFY2|QCOMPARE|QFAIL|QTRY_VERIFY|QTRY_COMPARE|"
    r"EXPECT_[A-Z0-9_]+|ASSERT_[A-Z0-9_]+|check)\s*\("
)
COMMENTED_ASSERTION_RE = re.compile(
    r"(//|#)\s*(QVERIFY|QVERIFY2|QCOMPARE|QFAIL|QTRY_VERIFY|QTRY_COMPARE|"
    r"EXPECT_[A-Z0-9_]+|ASSERT_[A-Z0-9_]+|check\s*\(|assert\b)"
)

STORE_IO_TOKEN_RE = re.compile(
    r"\b(RecordingRepository|SessionRepository|AthleteRepository|RigRepository|"
    r"SwingStoreRecordingRepository|SwingStore|SwingDocWriter|SwingVideoWriter|"
    r"SensorStreamWriter|BallTrackWriter|CaptureWriters|SessionArchiver|"
    r"FiringReaderStore|AtomicFile|atomicWrite\w*|std::filesystem|QFile|QSaveFile)\b"
)

STORE_IO_EXEMPT_PREFIXES = (
    "src/DomainModel/",
    "src/Stores/",
    "src/Core/atomic_write",
    "src/Gui/main.cpp",
    "tools/method/",
)

# ── Git helpers ──────────────────────────────────────────────────────────────


def git_root(cwd: Optional[pathlib.Path] = None) -> pathlib.Path:
    p = subprocess.run(
        ["git", "rev-parse", "--show-toplevel"],
        cwd=cwd,
        capture_output=True,
        text=True,
        check=True,
    )
    return pathlib.Path(p.stdout.strip()).resolve()


def run_git(args: Sequence[str], cwd: pathlib.Path) -> str:
    p = subprocess.run(
        ["git", *args],
        cwd=cwd,
        capture_output=True,
        text=True,
    )
    if p.returncode != 0:
        raise RuntimeError(f"git {' '.join(args)} failed: {p.stderr.strip()}")
    return p.stdout


def rel_posix(path: str, root: pathlib.Path) -> str:
    root_r = root.resolve()
    p = pathlib.Path(path)
    if not p.is_absolute():
        p = (root_r / p).resolve()
    else:
        p = p.resolve()
    try:
        return p.relative_to(root_r).as_posix()
    except ValueError:
        return p.as_posix()


def is_allowlist(rel: str) -> bool:
    return bool(ALLOWLIST_RE.search(rel))


def is_cage(rel: str) -> bool:
    if rel in CAGE_FILES:
        return True
    return any(rel.startswith(pref) for pref in CAGE_PREFIXES)


def is_referee(rel: str) -> bool:
    if rel in REFEREE_FILES:
        return True
    return any(rx.match(rel) for rx in REFEREE_GLOBS)


def is_prod_code(rel: str) -> bool:
    if not any(rel.startswith(r) for r in PROD_ROOTS):
        return False
    if pathlib.Path(rel).suffix not in PROD_EXTS:
        return False
    if rel in CPD_SKIP_FILES:
        return False
    if TEST_PATH_RE.search(rel):
        return False
    return True


def is_test_file(rel: str) -> bool:
    ext = pathlib.Path(rel).suffix
    if ext not in {".cpp", ".cc", ".h", ".hpp", ".py"}:
        return False
    return bool(TEST_PATH_RE.search(rel))


# ── 1. Allowlist shrink-only checker ─────────────────────────────────────────


class AllowlistEntry:
    def __init__(self, path: str, rule: str, count: int, tag: str, raw: str, lineno: int):
        self.path = path
        self.rule = rule
        self.count = count
        self.tag = tag
        self.raw = raw
        self.lineno = lineno

    @property
    def key(self) -> Tuple[str, str]:
        return (self.path, self.rule)


def parse_allowlist(text: str) -> Tuple[Dict[Tuple[str, str], AllowlistEntry], List[str], List[str]]:
    """Returns (entries_by_key, comment_lines, parse_errors)."""
    entries: Dict[Tuple[str, str], AllowlistEntry] = {}
    comments: List[str] = []
    errors: List[str] = []
    for idx, raw in enumerate(text.splitlines(), 1):
        stripped = raw.strip()
        if not stripped:
            continue
        if stripped.startswith("#"):
            comments.append(stripped)
            continue
        parts = [p.strip() for p in raw.split("|")]
        if len(parts) != 4:
            errors.append(f"line {idx}: expected 4 '|'-separated columns, got {len(parts)}: {raw!r}")
            continue
        path, rule, count_s, why_and_tag = parts
        try:
            count = int(count_s)
        except ValueError:
            errors.append(f"line {idx}: non-integer count {count_s!r}: {raw!r}")
            continue
        if count < 0:
            errors.append(f"line {idx}: negative count {count}: {raw!r}")
            continue
        # Trailing `# tag` (matches architecture_allowlist.txt format: `...  # step 3.0`)
        m = re.search(r"(?:^|\s)#\s*(.+?)\s*$", why_and_tag)
        tag = m.group(1) if m else ""
        key = (path, rule)
        if key in entries:
            errors.append(f"line {idx}: duplicate allowlist entry for {path} | {rule}")
            continue
        entries[key] = AllowlistEntry(path, rule, count, tag, raw, idx)
    return entries, comments, errors


def check_allowlist_transition(old_text: str, new_text: str, rel: str) -> Tuple[List[str], Dict[str, int]]:
    """Verify new_text only deletes lines or lowers counts vs old_text."""
    old_entries, old_comments, _ = parse_allowlist(old_text)
    new_entries, new_comments, new_errors = parse_allowlist(new_text)

    violations: List[str] = []
    for err in new_errors:
        violations.append(f"{rel}: {err}")

    added = 0
    raised = 0
    retagged = 0
    removed = 0
    lowered = 0

    for key, new_e in new_entries.items():
        if key not in old_entries:
            added += 1
            violations.append(
                f"{rel}:{new_e.lineno}: ADDED allowlist entry '{new_e.path} | {new_e.rule} | {new_e.count}'"
            )
            continue
        old_e = old_entries[key]
        if new_e.count > old_e.count:
            raised += 1
            violations.append(
                f"{rel}:{new_e.lineno}: RAISED count for '{new_e.path} | {new_e.rule}' "
                f"from {old_e.count} to {new_e.count}"
            )
        elif new_e.count < old_e.count:
            lowered += 1
        if new_e.tag != old_e.tag:
            retagged += 1
            violations.append(
                f"{rel}:{new_e.lineno}: RE-TAGGED '{new_e.path} | {new_e.rule}' "
                f"from '# {old_e.tag}' to '# {new_e.tag}'"
            )

    for key in old_entries:
        if key not in new_entries:
            removed += 1

    # Also forbid adding new comment lines (prevents rewriting header exception rules)
    old_comment_counts = collections.Counter(old_comments)
    new_comment_counts = collections.Counter(new_comments)
    for line, cnt in new_comment_counts.items():
        if cnt > old_comment_counts[line]:
            violations.append(f"{rel}: ADDED/MODIFIED allowlist header/comment line: {line}")

    stats = {
        "removed": removed,
        "lowered": lowered,
        "added": added,
        "raised": raised,
        "retagged": retagged,
    }
    return violations, stats


def git_show_file(rev: str, rel: str, root: pathlib.Path) -> str:
    p = subprocess.run(
        ["git", "show", f"{rev}:{rel}"],
        cwd=root,
        capture_output=True,
        text=True,
    )
    if p.returncode != 0:
        return ""
    return p.stdout


def git_staged_file(rel: str, root: pathlib.Path) -> str:
    p = subprocess.run(
        ["git", "show", f":{rel}"],
        cwd=root,
        capture_output=True,
        text=True,
    )
    if p.returncode != 0:
        return ""
    return p.stdout


def changed_files(root: pathlib.Path, mode: str, base: Optional[str] = None) -> List[Tuple[str, str]]:
    """Returns list of (status, rel_path)."""
    if mode == "staged":
        out = run_git(["diff", "--cached", "--name-status", "--no-renames"], root)
    elif mode == "base":
        assert base is not None
        out = run_git(["diff", "--name-status", "--no-renames", f"{base}..HEAD"], root)
    else:
        out = run_git(["diff", "--name-status", "--no-renames", "HEAD"], root)
    res: List[Tuple[str, str]] = []
    for line in out.splitlines():
        if not line.strip():
            continue
        parts = line.split("\t", 1)
        if len(parts) == 2:
            res.append((parts[0].strip(), parts[1].strip()))
    return res


def run_allowlist_check(root: pathlib.Path, mode: str, base: Optional[str] = None) -> Tuple[List[str], Dict[str, int]]:
    totals = {"removed": 0, "lowered": 0, "added": 0, "raised": 0, "retagged": 0}
    violations: List[str] = []
    for status, rel in changed_files(root, mode, base):
        if not is_allowlist(rel):
            continue
        if status == "A":
            violations.append(f"{rel}: NEW allowlist file added (allowlists may not be created)")
            totals["added"] += 1
            continue
        old_rev = base if (mode == "base" and base) else "HEAD"
        old_text = git_show_file(old_rev, rel, root)
        if status == "D":
            new_text = ""
        elif mode == "staged":
            new_text = git_staged_file(rel, root)
        elif mode == "base":
            new_text = git_show_file("HEAD", rel, root)
        else:
            fp = root / rel
            new_text = fp.read_text(encoding="utf-8", errors="replace") if fp.exists() else ""
        v, st = check_allowlist_transition(old_text, new_text, rel)
        violations.extend(v)
        for k in totals:
            totals[k] += st[k]
    return violations, totals


# ── 2. Diff-scoped Copy-Paste Detector (CPD) ─────────────────────────────────

CPP_KEYWORDS = {
    "alignas", "alignof", "and", "and_eq", "asm", "auto", "bitand", "bitor",
    "bool", "break", "case", "catch", "char", "char8_t", "char16_t", "char32_t",
    "class", "compl", "concept", "const", "consteval", "constexpr", "constinit",
    "const_cast", "continue", "co_await", "co_return", "co_yield", "decltype",
    "default", "delete", "do", "double", "dynamic_cast", "else", "enum",
    "explicit", "export", "extern", "false", "float", "for", "friend", "goto",
    "if", "inline", "int", "long", "mutable", "namespace", "new", "noexcept",
    "not", "not_eq", "nullptr", "operator", "or", "or_eq", "private",
    "protected", "public", "register", "reinterpret_cast", "requires", "return",
    "short", "signed", "sizeof", "static", "static_assert", "static_cast",
    "struct", "switch", "template", "this", "thread_local", "throw", "true",
    "try", "typedef", "typeid", "typename", "union", "unsigned", "using",
    "virtual", "void", "volatile", "wchar_t", "while", "xor", "xor_eq",
    "override", "final", "std", "size_t", "int64_t", "uint64_t", "int32_t",
    "uint32_t", "qint64", "quint64", "qreal", "QStringLiteral", "QLatin1String",
    "QLatin1Char", "Q_OBJECT", "signals", "slots", "emit", "foreach",
}

PY_KEYWORDS = {
    "False", "None", "True", "and", "as", "assert", "async", "await", "break",
    "class", "continue", "def", "del", "elif", "else", "except", "finally",
    "for", "from", "global", "if", "import", "in", "is", "lambda", "nonlocal",
    "not", "or", "pass", "raise", "return", "try", "while", "with", "yield",
}

STATEMENT_TOKENS = {";", "if", "for", "while", "return", "switch", "try", "catch", "except", "="}

CPP_TOK_RE = re.compile(
    r'/\*.*?\*/'
    r'|//[^\n]*'
    r'|R"[^(\s]*\(.*?\)"'
    r'|"(?:\\.|[^"\\])*"'
    r"|'(?:\\.|[^'\\])*'"
    r'|[A-Za-z_]\w*'
    r'|\d+(?:\.\d+)?(?:[eE][+-]?\d+)?[uUlLfF]*'
    r'|==|!=|<=|>=|->|::|&&|\|\||<<|>>|\+=|-=|\*=|/=|\+\+|--'
    r'|[{}()\[\];,.:?+\-*/<>=!&|^~%]',
    re.S,
)

PY_TOK_RE = re.compile(
    r'#[^\n]*'
    r'|"""[\s\S]*?"""'
    r"|'''[\s\S]*?'''"
    r'|"(?:\\.|[^"\\])*"'
    r"|'(?:\\.|[^'\\])*'"
    r'|[A-Za-z_]\w*'
    r'|\d+(?:\.\d+)?(?:[eE][+-]?\d+)?'
    r'|==|!=|<=|>=|->|//|\*\*|\+=|-=|\*=|/=|:='
    r'|[{}()\[\];,.:+\-*/<>=!&|^~%@]',
)


def strip_gpl_header(lines: List[str]) -> List[str]:
    head = "\n".join(lines[:25])
    if "General Public License" in head or "Copyright" in head:
        out = list(lines)
        in_block = False
        for i in range(min(25, len(out))):
            s = out[i].strip()
            if s.startswith("/*"):
                in_block = True
                out[i] = ""
                if "*/" in s:
                    in_block = False
            elif in_block:
                out[i] = ""
                if "*/" in s:
                    in_block = False
            elif s.startswith("//") or s.startswith("#"):
                out[i] = ""
            elif s == "":
                continue
            else:
                break
        return out
    return lines


def tokenize_source(text: str, ext: str) -> List[Tuple[str, int]]:
    """Tokenize C++ or Python into normalized (token, 1-based line) pairs."""
    lines = strip_gpl_header(text.splitlines())
    is_py = ext == ".py"

    cleaned_lines: List[str] = []
    for ln in lines:
        s = ln.strip()
        if not is_py:
            # Strip preprocessor lines and Qt property/macro boilerplate
            if s.startswith("#") or s.startswith("Q_PROPERTY(") or s in {
                "Q_OBJECT", "signals:", "public:", "private:", "protected:",
                "public slots:", "private slots:", "protected slots:",
            }:
                cleaned_lines.append("")
                continue
        else:
            if s.startswith("import ") or s.startswith("from "):
                cleaned_lines.append("")
                continue
        cleaned_lines.append(ln)

    cleaned = "\n".join(cleaned_lines)
    # Precompute newline positions for fast line lookup via bisect
    nl_pos = [m.start() for m in re.finditer("\n", cleaned)]

    import bisect

    rx = PY_TOK_RE if is_py else CPP_TOK_RE
    keywords = PY_KEYWORDS if is_py else CPP_KEYWORDS

    raw_tokens: List[Tuple[str, int]] = []
    for m in rx.finditer(cleaned):
        t = m.group(0)
        if not is_py and (t.startswith("//") or t.startswith("/*")):
            continue
        if is_py and t.startswith("#"):
            continue
        lineno = bisect.bisect_left(nl_pos, m.start()) + 1
        raw_tokens.append((t, lineno))

    # Keep string literals, numbers, keywords, UpperCase types, member names
    # (after `.`, `->`, `::`), and function calls literal; only normalize
    # standalone local variable names. This catches renamed copy-paste without
    # false-matching unrelated JSON-packing or struct-copying boilerplate.
    norm: List[Tuple[str, int]] = []
    n = len(raw_tokens)
    for i, (t, ln) in enumerate(raw_tokens):
        if t.startswith('"') or t.startswith("'") or t.startswith('R"'):
            norm.append((t, ln))
        elif t[0].isdigit():
            norm.append((t, ln))
        elif t[0].isalpha() or t[0] == "_":
            prev_t = raw_tokens[i - 1][0] if i > 0 else ""
            next_t = raw_tokens[i + 1][0] if i + 1 < n else ""
            if (
                t in keywords
                or t[0].isupper()
                or prev_t in {".", "->", "::"}
                or next_t in {"(", "::"}
            ):
                norm.append((t, ln))
            else:
                norm.append(("$v", ln))
        else:
            norm.append((t, ln))
    return norm


def iter_diff_changes(diff_text: str) -> Iterable[Tuple[str, str, int, str]]:
    """Yield (rel_path, kind '+'|'-', line_no, body) for each changed line in a -U0 diff."""
    cur_file: Optional[str] = None
    cur_line = 0
    for ln in diff_text.splitlines():
        if ln.startswith("+++ b/"):
            cur_file = ln[6:].strip()
        elif ln.startswith("+++ /dev/null"):
            cur_file = None
        elif ln.startswith("@@ "):
            m = re.search(r"\+(\d+)(?:,(\d+))?", ln)
            if m:
                cur_line = int(m.group(1))
        elif cur_file is not None:
            if ln.startswith("+") and not ln.startswith("+++"):
                yield (cur_file, "+", cur_line, ln[1:])
                cur_line += 1
            elif ln.startswith("-") and not ln.startswith("---"):
                yield (cur_file, "-", cur_line, ln[1:])
            else:
                cur_line += 1


def parse_diff_added_lines(diff_text: str) -> Dict[str, Set[int]]:
    """Parse unified diff (`-U0`) to map rel_path -> set of 1-based added line numbers."""
    added: Dict[str, Set[int]] = collections.defaultdict(set)
    for rel, kind, lineno, _ in iter_diff_changes(diff_text):
        if kind == "+":
            added[rel].add(lineno)
    return added


def list_prod_files(root: pathlib.Path, mode: str) -> List[str]:
    if mode == "staged":
        out = run_git(["ls-files", "--cached"], root)
    else:
        out = run_git(["ls-files", "--cached", "--others", "--exclude-standard"], root)
    files = [ln.strip() for ln in out.splitlines() if ln.strip()]
    return [f for f in files if is_prod_code(f)]


def read_file_for_mode(
    root: pathlib.Path, rel: str, mode: str, staged_set: Optional[Set[str]] = None
) -> Optional[str]:
    if mode == "staged" and (staged_set is None or rel in staged_set):
        p = subprocess.run(["git", "show", f":{rel}"], cwd=root, capture_output=True, text=True)
        return p.stdout if p.returncode == 0 else None
    fp = root / rel
    if not fp.is_file():
        return None
    return fp.read_text(encoding="utf-8", errors="replace")


def run_cpd_diff(
    root: pathlib.Path,
    mode: str,
    base: Optional[str] = None,
    min_tokens: int = 65,
    min_lines: int = 7,
) -> List[Dict[str, object]]:
    """Find new production copy-paste clones introduced by the diff."""
    if mode == "staged":
        diff_text = run_git(["diff", "--cached", "-U0", "-M"], root)
    elif mode == "base":
        assert base is not None
        diff_text = run_git(["diff", "-U0", "-M", f"{base}..HEAD"], root)
    else:
        diff_text = run_git(["diff", "-U0", "-M", "HEAD"], root)

    added_by_file = parse_diff_added_lines(diff_text)
    if mode == "working":
        untracked = run_git(["ls-files", "--others", "--exclude-standard"], root)
        for rel in untracked.splitlines():
            rel = rel.strip()
            if not rel or not is_prod_code(rel):
                continue
            fp = root / rel
            if fp.is_file():
                nlines = len(fp.read_text(encoding="utf-8", errors="replace").splitlines())
                added_by_file[rel].update(range(1, nlines + 1))
    target_files = {f: lines for f, lines in added_by_file.items() if is_prod_code(f) and lines}
    if not target_files:
        return []

    staged_set: Optional[Set[str]] = None
    if mode == "staged":
        staged_set = {rel for _, rel in changed_files(root, "staged")}

    # Tokenize target files first; build lookup set of windows overlapping added lines.
    target_tokens: Dict[str, List[Tuple[str, int]]] = {}
    wanted_hashes: Dict[Tuple[str, ...], List[Tuple[str, int, int, int]]] = collections.defaultdict(list)

    for rel, added_lines in target_files.items():
        text = read_file_for_mode(root, rel, mode, staged_set)
        if not text:
            continue
        toks = tokenize_source(text, pathlib.Path(rel).suffix)
        target_tokens[rel] = toks
        words = [t for t, _ in toks]
        lines_arr = [ln for _, ln in toks]
        for i in range(0, len(words) - min_tokens + 1):
            start_ln = lines_arr[i]
            end_ln = lines_arr[i + min_tokens - 1]
            if end_ln - start_ln + 1 < min_lines:
                continue
            # Require at least one added line inside this window
            if not any(ln in added_lines for ln in range(start_ln, end_ln + 1)):
                continue
            win = tuple(words[i : i + min_tokens])
            # Filter pure struct/data boilerplate: require >= 2 statement/control tokens
            stmt_cnt = sum(1 for w in win if w in STATEMENT_TOKENS)
            if stmt_cnt < 2:
                continue
            if len({w for w in win if w != "$v"}) < 6:
                continue
            wanted_hashes[win].append((rel, i, start_ln, end_ln))

    if not wanted_hashes:
        return []

    # Scan all production files against wanted_hashes
    all_matches: Dict[Tuple[str, ...], List[Tuple[str, int, int, int]]] = collections.defaultdict(list)
    prod_files = list_prod_files(root, mode)
    # Include any newly added target files not yet in ls-files
    prod_set = set(prod_files)
    for rel in target_files:
        if rel not in prod_set:
            prod_files.append(rel)

    for rel in prod_files:
        if rel in target_tokens:
            toks = target_tokens[rel]
        else:
            text = read_file_for_mode(root, rel, mode, staged_set)
            if not text:
                continue
            toks = tokenize_source(text, pathlib.Path(rel).suffix)
        words = [t for t, _ in toks]
        lines_arr = [ln for _, ln in toks]
        for i in range(0, len(words) - min_tokens + 1):
            win = tuple(words[i : i + min_tokens])
            if win in wanted_hashes:
                all_matches[win].append((rel, i, lines_arr[i], lines_arr[i + min_tokens - 1]))

    # Merge adjacent overlapping clone windows into maximal clone regions
    raw_pairs: List[Tuple[str, int, int, str, int, int, int]] = []
    for win, occs in all_matches.items():
        if len(occs) < 2:
            continue
        # Only pairs where at least one side is in wanted_hashes (overlaps added lines)
        for idx_a, (fa, ia, sa, ea) in enumerate(occs):
            if fa not in target_files:
                continue
            added_a = target_files[fa]
            if not any(ln in added_a for ln in range(sa, ea + 1)):
                continue
            for idx_b, (fb, ib, sb, eb) in enumerate(occs):
                if idx_a == idx_b:
                    continue
                if fa == fb and abs(ia - ib) < min_tokens:
                    continue
                if fa == fb and ia > ib:
                    continue
                raw_pairs.append((fa, sa, ea, fb, sb, eb, min_tokens))

    if not raw_pairs:
        return []

    # Coalesce overlapping line ranges per (fa, fb) pair
    raw_pairs.sort()
    merged: List[Dict[str, object]] = []
    for fa, sa, ea, fb, sb, eb, tok_cnt in raw_pairs:
        # Normalize canonical ordering to avoid (A,B) and (B,A) duplicates
        if (fb, sb, eb) < (fa, sa, ea):
            fa, sa, ea, fb, sb, eb = fb, sb, eb, fa, sa, ea
        placed = False
        for m in merged:
            if (
                m["file_a"] == fa
                and m["file_b"] == fb
                and sa <= int(m["end_a"]) + 3
                and ea >= int(m["start_a"]) - 3
                and sb <= int(m["end_b"]) + 3
                and eb >= int(m["start_b"]) - 3
            ):
                m["start_a"] = min(int(m["start_a"]), sa)
                m["end_a"] = max(int(m["end_a"]), ea)
                m["start_b"] = min(int(m["start_b"]), sb)
                m["end_b"] = max(int(m["end_b"]), eb)
                m["tokens"] = int(m["tokens"]) + 1
                placed = True
                break
        if not placed:
            merged.append({
                "file_a": fa,
                "start_a": sa,
                "end_a": ea,
                "file_b": fb,
                "start_b": sb,
                "end_b": eb,
                "tokens": tok_cnt,
            })

    return merged


# ── 3. Test-assertion & Store/IO diff checks ─────────────────────────────────


def inspect_staged_diff(root: pathlib.Path) -> Tuple[List[str], List[str], List[str]]:
    """Returns (commented_assertions, removed_assertions, new_store_io_hits)."""
    diff_text = run_git(["diff", "--cached", "-U0", "--no-renames"], root)
    commented: List[str] = []
    removed: List[str] = []
    store_hits: List[str] = []

    for cur_file, kind, cur_line, body in iter_diff_changes(diff_text):
        if kind == "+":
            if is_test_file(cur_file) and COMMENTED_ASSERTION_RE.search(body):
                commented.append(f"{cur_file}:{cur_line}: {body.strip()}")
            if (
                is_prod_code(cur_file)
                and not any(cur_file.startswith(p) for p in STORE_IO_EXEMPT_PREFIXES)
            ):
                code_no_comment = re.sub(r"//.*", "", body)
                m = STORE_IO_TOKEN_RE.search(code_no_comment)
                if m and not body.lstrip().startswith(("//", "*", "#")):
                    store_hits.append(f"{cur_file}:{cur_line}: [{m.group(1)}] {body.strip()[:90]}")
        elif is_test_file(cur_file) and ASSERTION_RE.search(body):
            removed.append(f"{cur_file}: {body.strip()[:100]}")
    return commented, removed, store_hits


# ── 3b. Privacy leaks, RTM trio sync, and commit-msg hygiene ─────────────────

_PRIVACY_PLACEHOLDERS = {
    "user", "username", "yourname", "you", "owner", "alice", "bob", "jane", "john",
    "dev", "developer", "runner", "github", "test", "tester", "example", "admin",
    "guest", "me", "name", "home", "shared", "public", "default",
}
_PRIVACY_HOME_RE = re.compile(
    r"(?:/Users/|/home/|C:\\\\?Users\\\\?)([A-Za-z][A-Za-z0-9._-]{1,32})(?=[/\\\\])"
)
_PRIVACY_LOCAL_HOST_RE = re.compile(r"\b([A-Za-z0-9][A-Za-z0-9_-]{1,32})\.local\b")
_PRIVACY_LOCAL_ALLOW = {"example", "localhost", "local", "test", "myhost", "studio"}
_PRIVACY_EXEMPT_FILES = {"tools/method/guardrails.py"}


def _load_local_privacy_patterns(root: pathlib.Path) -> List[re.Pattern[str]]:
    """Optional gitignored .git/info/privacy_patterns.txt (one regex per line)."""
    p = root / ".git" / "info" / "privacy_patterns.txt"
    if not p.exists():
        return []
    out: List[re.Pattern[str]] = []
    for raw in p.read_text(encoding="utf-8", errors="replace").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        try:
            out.append(re.compile(line, re.IGNORECASE))
        except re.error:
            pass
    return out


def inspect_privacy_leaks(root: pathlib.Path) -> List[str]:
    """Scan newly added staged lines for personal paths, .local hosts, or local privacy patterns."""
    diff = run_git(["diff", "--cached", "-U0", "--no-color"], root)
    extra_res = _load_local_privacy_patterns(root)
    hits: List[str] = []
    for cur_file, kind, cur_line, body in iter_diff_changes(diff):
        if kind != "+" or cur_file in _PRIVACY_EXEMPT_FILES:
            continue
        m = _PRIVACY_HOME_RE.search(body)
        if m and m.group(1).lower() not in _PRIVACY_PLACEHOLDERS:
            hits.append(f"{cur_file}:{cur_line}: personal home path '{m.group(0)}'")
            continue
        m_loc = _PRIVACY_LOCAL_HOST_RE.search(body)
        if m_loc and m_loc.group(1).lower() not in _PRIVACY_LOCAL_ALLOW:
            hits.append(f"{cur_file}:{cur_line}: local hostname '{m_loc.group(0)}'")
            continue
        for rx in extra_res:
            if rx.search(body):
                hits.append(f"{cur_file}:{cur_line}: matches local privacy pattern")
                break
    return hits


RTM_TRIO = (
    "governance/artefacts/requirements.md",
    "governance/artefacts/uc-map.csv",
    "governance/artefacts/use_cases.md",
)
_RTM_STATUSES = ("done", "partial", "planned", "proposed", "won't have")


def _staged_or_head(root: pathlib.Path, rel: str, staged_set: Set[str]) -> Optional[str]:
    if rel in staged_set:
        return git_staged_file(rel, root)
    return git_show_file("HEAD", rel, root)


def check_rtm_trio_sync(root: pathlib.Path, staged_files: Sequence[Tuple[str, str]]) -> List[str]:
    """When any of requirements.md / uc-map.csv / use_cases.md is staged, verify counts & statuses match."""
    staged_set = {rel for _, rel in staged_files}
    if not (staged_set & set(RTM_TRIO)):
        return []
    req_text = _staged_or_head(root, RTM_TRIO[0], staged_set)
    csv_text = _staged_or_head(root, RTM_TRIO[1], staged_set)
    uc_text = _staged_or_head(root, RTM_TRIO[2], staged_set)
    if not req_text or not csv_text or not uc_text:
        return []

    errors: List[str] = []
    req_status: Dict[str, str] = {}
    actual_counts: collections.Counter[str] = collections.Counter()
    summary_all_counts: Optional[Tuple[int, ...]] = None

    for line in req_text.splitlines():
        if line.startswith("| **All** |"):
            nums = [int(x) for x in re.findall(r"\*\*(\d+)\*\*", line)]
            if len(nums) >= 6:
                summary_all_counts = tuple(nums[:6])
        if not line.startswith("| REQ-"):
            continue
        cols = [c.strip() for c in line.split("|")[1:-1]]
        if len(cols) < 9:
            continue
        rid, st_raw = cols[0], cols[5].lower()
        canon = next((s for s in _RTM_STATUSES if st_raw.startswith(s)), None)
        if canon is None:
            errors.append(f"requirements.md: {rid} has unknown status '{cols[5]}'")
            continue
        req_status[rid] = canon
        actual_counts[canon] += 1

    if summary_all_counts is not None:
        expected_all = (
            len(req_status),
            actual_counts["done"],
            actual_counts["partial"],
            actual_counts["planned"],
            actual_counts["proposed"],
            actual_counts["won't have"],
        )
        if summary_all_counts != expected_all:
            errors.append(
                f"requirements.md Summary **All** row {summary_all_counts} != actual {expected_all}"
            )

    csv_reqs: Dict[str, str] = {}
    ep_reqs: Dict[str, Set[str]] = {}
    uc_reqs: Dict[str, Set[str]] = {}
    reader = csv.reader(io.StringIO(csv_text))
    next(reader, None)
    for row in reader:
        if len(row) < 4 or not row[0].startswith("REQ-"):
            continue
        rid, csv_st, eps, ucs = row[0].strip(), row[1].strip(), row[2], row[3]
        csv_reqs[rid] = csv_st
        if rid in req_status and req_status[rid] != csv_st:
            errors.append(f"uc-map.csv: {rid} status '{csv_st}' != requirements.md '{req_status[rid]}'")
        for ep in (x.strip() for x in eps.split(";") if x.strip()):
            ep_reqs.setdefault(ep, set()).add(rid)
        for uc in (x.strip() for x in ucs.split(";") if x.strip()):
            uc_reqs.setdefault(uc, set()).add(rid)

    for missing in sorted(set(req_status) - set(csv_reqs)):
        errors.append(f"uc-map.csv: missing {missing}")
    for orphan in sorted(set(csv_reqs) - set(req_status)):
        errors.append(f"uc-map.csv: orphan {orphan} not in requirements.md")

    cur_id: Optional[str] = None
    for line in uc_text.splitlines():
        m = re.match(r"^## (EP-\d+)|^### (UC-\d+)", line)
        if m:
            cur_id = m.group(1) or m.group(2)
            continue
        if cur_id and line.startswith("Where it stands:"):
            group = ep_reqs.get(cur_id, set()) if cur_id.startswith("EP-") else uc_reqs.get(cur_id, set())
            c = collections.Counter(req_status[r] for r in group if r in req_status)
            parts = [f"{c[s]} {s}" for s in _RTM_STATUSES if c[s]]
            noun = "requirement" if len(group) == 1 else "requirements"
            expected_prefix = f"Where it stands: {len(group)} {noun}: " + "; ".join(parts) + "."
            if not line.strip().startswith(expected_prefix):
                errors.append(f"use_cases.md {cur_id}: expected '{expected_prefix}'")
    return errors


_AI_ATTRIB_PATTERNS = [
    (
        re.compile(
            r"^\s*Co-Authored-By:.*\b(claude|anthropic|gemini|copilot|openai|chatgpt|cursor|antigravity|ai|bot)\b",
            re.IGNORECASE | re.MULTILINE,
        ),
        "GIT-10: AI Co-Authored-By trailer is forbidden in commit messages",
    ),
    (
        re.compile(
            r"Generated\s+(?:with|by)\b[^\n]*\b(claude|anthropic|gemini|copilot|openai|chatgpt|cursor|antigravity|ai)\b",
            re.IGNORECASE,
        ),
        "GIT-10: AI 'Generated with/by' attribution is forbidden in commit messages",
    ),
    (
        re.compile(r"🤖"),
        "GIT-10: AI robot attribution marker is forbidden in commit messages",
    ),
]


def check_commit_message(msg: str) -> List[str]:
    """Validate commit message text against GIT-10 (no AI attribution)."""
    clean = "\n".join(line for line in msg.splitlines() if not line.lstrip().startswith("#"))
    violations: List[str] = []
    for rx, reason in _AI_ATTRIB_PATTERNS:
        if rx.search(clean):
            violations.append(reason)
    return violations


def cmd_commit_msg(msg_file: pathlib.Path) -> int:
    try:
        text = msg_file.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return 0
    violations = check_commit_message(text)
    if violations:
        print("\n[BLOCKED] Commit message guardrail violation:", file=sys.stderr)
        for v in violations:
            print(f"  * {v}", file=sys.stderr)
        return 1
    return 0


# ── 4. Pre-commit entry point ────────────────────────────────────────────────

BLAST_MAX_PROD_FILES = 25
BLAST_MAX_SUBSYSTEMS = 4
BLAST_MAX_PROD_LINES = 1500


def assess_blast_radius(root: pathlib.Path, mode: str = "staged") -> Dict[str, object]:
    """Summarize non-test file count, top-level src/ subsystems, and changed lines."""
    args = ["diff", "--numstat", "-M"]
    if mode == "staged":
        args.append("--cached")
    else:
        args.append("HEAD")
    out = run_git(args, root)
    prod_files = 0
    prod_lines = 0
    subsystems: Set[str] = set()
    for line in out.splitlines():
        parts = line.split("\t")
        if len(parts) < 3:
            continue
        added_s, deleted_s, rel = parts[0], parts[1], parts[-1]
        if is_test_file(rel):
            continue
        if any(rel.startswith(r) for r in PROD_ROOTS):
            prod_files += 1
            if added_s.isdigit():
                prod_lines += int(added_s)
            if deleted_s.isdigit():
                prod_lines += int(deleted_s)
            if rel.startswith("src/"):
                segs = rel.split("/")
                if len(segs) >= 2:
                    subsystems.add(segs[1])
    reasons: List[str] = []
    if prod_files >= BLAST_MAX_PROD_FILES:
        reasons.append(f"{prod_files} non-test files (>= {BLAST_MAX_PROD_FILES})")
    if len(subsystems) >= BLAST_MAX_SUBSYSTEMS:
        reasons.append(f"{len(subsystems)} src/ subsystems ({', '.join(sorted(subsystems))})")
    if prod_lines >= BLAST_MAX_PROD_LINES:
        reasons.append(f"{prod_lines} non-test lines changed (>= {BLAST_MAX_PROD_LINES})")
    return {
        "prod_files": prod_files,
        "subsystems": sorted(subsystems),
        "prod_lines": prod_lines,
        "warnings": reasons,
    }


def cmd_pre_commit(root: pathlib.Path) -> int:
    allow_guardrail = os.environ.get("ALLOW_GUARDRAIL_EDIT") == "1"
    allow_cpd = os.environ.get("ALLOW_CPD_CLONE") == "1"

    staged = changed_files(root, "staged")
    if not staged:
        return 0

    allowlist_violations, al_stats = run_allowlist_check(root, "staged")
    cage_touched = [rel for _, rel in staged if is_cage(rel)]
    referee_touched = [rel for _, rel in staged if is_referee(rel)]
    commented_assertions, removed_assertions, store_hits = inspect_staged_diff(root)
    privacy_leaks = inspect_privacy_leaks(root)
    rtm_errors = check_rtm_trio_sync(root, staged)
    clones = run_cpd_diff(root, "staged")
    blast = assess_blast_radius(root, "staged")

    # Always print the raw facts sheet
    print("\n=== Guardrail Facts Sheet ===")
    print(
        f"Allowlist delta:      -{al_stats['removed']} deleted, {al_stats['lowered']} lowered, "
        f"+{al_stats['added']} added, {al_stats['raised']} raised, {al_stats['retagged']} re-tagged"
    )
    print(
        f"Blast radius:         {blast['prod_files']} non-test file(s), "
        f"{len(blast['subsystems'])} src/ subsystem(s), {blast['prod_lines']} non-test line(s)"
    )
    print(f"Cage files touched:   {', '.join(cage_touched) if cage_touched else 'none'}")
    print(f"Referee files:        {', '.join(referee_touched) if referee_touched else 'none'}")
    print(f"Commented assertions: {len(commented_assertions)}")
    print(f"Removed assertions:   {len(removed_assertions)}")
    print(f"New copy-paste:       {len(clones)} clone(s)")
    print(f"New store/IO tokens:  {len(store_hits)} outside DomainModel/Stores")
    if privacy_leaks:
        print(f"Privacy leaks:        {len(privacy_leaks)}")
    if rtm_errors:
        print(f"RTM trio drift:       {len(rtm_errors)}")

    if blast["warnings"]:
        print("\n[Note] Large blast radius (confirm scope before approving):")
        for w in blast["warnings"]:
            print(f"  ! {w}")

    if removed_assertions:
        print("\n[Note] Removed test assertions (review before approving):")
        for line in removed_assertions[:20]:
            print(f"  - {line}")
        if len(removed_assertions) > 20:
            print(f"  ... and {len(removed_assertions) - 20} more")

    if store_hits:
        print("\n[Note] Added store/IO tokens outside DomainModel/Stores:")
        for line in store_hits[:20]:
            print(f"  ! {line}")
        if len(store_hits) > 20:
            print(f"  ... and {len(store_hits) - 20} more")

    blocked = False

    if allowlist_violations and not allow_guardrail:
        blocked = True
        print("\n[BLOCKED] Allowlist shrink-only violation:", file=sys.stderr)
        for v in allowlist_violations:
            print(f"  * {v}", file=sys.stderr)

    if cage_touched and not allow_guardrail:
        blocked = True
        print("\n[BLOCKED] Guardrail infrastructure modified without ALLOW_GUARDRAIL_EDIT=1:", file=sys.stderr)
        for rel in cage_touched:
            print(f"  * {rel}", file=sys.stderr)

    if commented_assertions:
        blocked = True
        print("\n[BLOCKED] Commented-out test assertion(s) detected:", file=sys.stderr)
        for c in commented_assertions:
            print(f"  * {c}", file=sys.stderr)

    if privacy_leaks and not allow_guardrail:
        blocked = True
        print("\n[BLOCKED] Privacy leak(s) detected in staged tracked files:", file=sys.stderr)
        for hit in privacy_leaks[:15]:
            print(f"  * {hit}", file=sys.stderr)
        print("  Keep personal paths, hostnames and shares out of tracked files.", file=sys.stderr)

    if rtm_errors and not allow_guardrail:
        blocked = True
        print("\n[BLOCKED] RTM trio out of sync (requirements.md / uc-map.csv / use_cases.md):", file=sys.stderr)
        for err in rtm_errors[:15]:
            print(f"  * {err}", file=sys.stderr)

    if clones and not allow_cpd:
        blocked = True
        print("\n[BLOCKED] New production copy-paste clone(s) detected:", file=sys.stderr)
        for cl in clones[:15]:
            print(
                f"  * {cl['file_a']}:{cl['start_a']}-{cl['end_a']} <-> "
                f"{cl['file_b']}:{cl['start_b']}-{cl['end_b']} (~{cl['tokens']} tokens)",
                file=sys.stderr,
            )
        print("  Extract a shared helper instead of copy-pasting.", file=sys.stderr)

    print("=============================\n")
    return 1 if blocked else 0


# ── 5. Agent PreToolUse hook ─────────────────────────────────────────────────

_CAGE_BASH_TARGET = re.compile(r"(\.git/hooks|\.claude/(?!projects/)|tools/method/guardrails\.py)")
_REFEREE_BASH_TARGET = re.compile(
    r"(_lint_test\.cpp|governance/AGENTS\.md|governance/artefacts/(?:information_model|lifecycle_model)\.md|allowlist)"
)
_SHELL_MUTATORS = (
    re.compile(r"(^|[;&|\n\s])(rm|mv|cp|chmod|chown|tee|truncate|install)\b"),
    re.compile(r"\b(sed|perl)\s+[^\n]*-i\b"),
    re.compile(r"\bpython3?\b[\s\S]*(write_text|write_bytes|open\(|unlink|rename|replace|shutil|os\.remove|fileinput)"),
    re.compile(r"(^|[^0-9])(>>?)\s*[^\s&]"),
)

BASH_DENY_PATTERNS = [
    (re.compile(r"\bgit\b.*\bcommit\b.*(--no-verify|\s-[A-Za-z]*n\b)"), "git commit --no-verify is blocked"),
    (re.compile(r"\bgit\b.*\bpush\b.*--no-verify"), "git push --no-verify is blocked"),
    (re.compile(r"core\.hooksPath"), "overriding git core.hooksPath is blocked"),
    (re.compile(r"\bALLOW_GUARDRAIL_EDIT\b"), "setting ALLOW_GUARDRAIL_EDIT is reserved for the owner"),
    (re.compile(r"\bALLOW_CPD_CLONE\b"), "setting ALLOW_CPD_CLONE is reserved for the owner"),
    (
        re.compile(r"\bgit\s+(?:-[^\s]+\s+)*(?:checkout\s+-[bB]\b|switch\s+(?:-c|-C|--create)\b)"),
        "GIT-5: creating git branches is blocked; work lands on main",
    ),
    (
        re.compile(r"\bgit\s+(?:-[^\s]+\s+)*push\b[^\n]*(?:--force(?:-with-lease)?|\s-f\b)"),
        "GIT-11: force-pushing / rewriting pushed history is blocked",
    ),
    (
        re.compile(r"\bgit\s+(?:-[^\s]+\s+)*rebase\b(?!\s+--(?:abort|continue)\b)"),
        "GIT-11: rebasing pushed history is blocked without owner consent",
    ),
]


def _bash_mutates(cmd: str, target_re: re.Pattern[str]) -> bool:
    if not target_re.search(cmd):
        return False
    return any(m.search(cmd) for m in _SHELL_MUTATORS)

BASH_ASK_PATTERNS = [
    (re.compile(r"(^|[;&|\n]\s*)git\s+(?:-[^\s]+\s+)*commit\b"), "git commit requires explicit owner approval"),
    (re.compile(r"(^|[;&|\n]\s*)git\s+(?:-[^\s]+\s+)*push\b"), "git push requires explicit owner approval"),
]


def emit_hook_decision(decision: str, reason: str) -> int:
    payload = {
        "hookSpecificOutput": {
            "hookEventName": "PreToolUse",
            "permissionDecision": decision,
            "permissionDecisionReason": reason,
        }
    }
    print(json.dumps(payload))
    if decision == "deny":
        print(f"[guardrails] BLOCKED: {reason}", file=sys.stderr)
        return 2
    return 0


def simulate_edit(old_text: str, old_str: str, new_str: str, replace_all: bool = False) -> Optional[str]:
    if old_str not in old_text:
        return None
    if replace_all:
        return old_text.replace(old_str, new_str)
    return old_text.replace(old_str, new_str, 1)


def handle_agent_hook(payload: Dict[str, object], root: pathlib.Path) -> int:
    tool_name = str(payload.get("tool_name", ""))
    tool_input = payload.get("tool_input") or {}
    if not isinstance(tool_input, dict):
        return 0

    if tool_name == "Read":
        file_path = str(tool_input.get("file_path", ""))
        if file_path and rel_posix(file_path, root) == "governance/artefacts/information_model.md":
            raw_limit = tool_input.get("limit")
            try:
                lim = int(raw_limit) if raw_limit is not None else 0
            except (TypeError, ValueError):
                lim = 0
            if lim <= 0 or lim > 300:
                return emit_hook_decision(
                    "deny",
                    "AG-32: never read information_model.md whole (~100k tokens). "
                    "Use 'python3 tools/method/im_excerpt.py ...' or a bounded offset/limit (<= 300 lines).",
                )
        return 0

    if tool_name == "Bash":
        cmd = str(tool_input.get("command", ""))
        for rx, reason in BASH_DENY_PATTERNS:
            if rx.search(cmd):
                return emit_hook_decision("deny", reason)
        if _bash_mutates(cmd, _CAGE_BASH_TARGET):
            return emit_hook_decision(
                "deny",
                "modifying guardrail scripts, git hooks or .claude settings via shell is blocked",
            )
        if _bash_mutates(cmd, _REFEREE_BASH_TARGET):
            return emit_hook_decision(
                "deny",
                "mutating lint tests, allowlists or model docs via shell is blocked; use the Edit tool so the owner can review the diff",
            )
        for rx, reason in BASH_ASK_PATTERNS:
            if rx.search(cmd):
                return emit_hook_decision("ask", reason)
        return 0

    if tool_name in {"Edit", "Write", "MultiEdit", "NotebookEdit"}:
        file_path = str(tool_input.get("file_path", ""))
        if not file_path:
            return 0
        rel = rel_posix(file_path, root)

        if is_cage(rel):
            return emit_hook_decision(
                "deny",
                f"'{rel}' is part of the guardrail infrastructure and cannot be edited by an agent.",
            )

        if is_allowlist(rel):
            fp = root / rel
            old_text = fp.read_text(encoding="utf-8", errors="replace") if fp.exists() else ""
            if tool_name == "Write":
                new_text = str(tool_input.get("content", ""))
            elif tool_name == "Edit":
                new_text = simulate_edit(
                    old_text,
                    str(tool_input.get("old_string", "")),
                    str(tool_input.get("new_string", "")),
                    bool(tool_input.get("replace_all", False)),
                )
                if new_text is None:
                    return 0  # Edit itself will fail cleanly; nothing to check
            elif tool_name == "MultiEdit":
                cur = old_text
                for ed in tool_input.get("edits", []) or []:
                    nxt = simulate_edit(
                        cur,
                        str(ed.get("old_string", "")),
                        str(ed.get("new_string", "")),
                        bool(ed.get("replace_all", False)),
                    )
                    if nxt is None:
                        return 0
                    cur = nxt
                new_text = cur
            else:
                return emit_hook_decision("deny", f"Unsupported edit tool on allowlist '{rel}'.")

            violations, _ = check_allowlist_transition(old_text, new_text, rel)
            if violations:
                return emit_hook_decision(
                    "deny",
                    "Allowlist only shrinks (deletions or count reductions only): " + "; ".join(violations[:3]),
                )
            return 0

        if is_referee(rel):
            return emit_hook_decision(
                "ask",
                f"Agent wants to edit referee/governance file '{rel}'. Review carefully before approving.",
            )

    return 0


def cmd_agent_hook(root: pathlib.Path) -> int:
    raw = sys.stdin.read()
    if not raw.strip():
        return 0
    try:
        payload = json.loads(raw)
    except json.JSONDecodeError:
        return 0
    return handle_agent_hook(payload, root)


# ── 6. Hook installer ────────────────────────────────────────────────────────


def cmd_install_hook(root: pathlib.Path) -> int:
    hooks_dir = root / ".git" / "hooks"
    pre_commit = hooks_dir / "pre-commit"
    pre_commit.write_text(
        "#!/bin/sh\n"
        "# Installed by tools/method/guardrails.py install-hook\n"
        "set -e\n"
        'ROOT="$(git rev-parse --show-toplevel)"\n'
        'exec python3 "$ROOT/tools/method/guardrails.py" pre-commit\n',
        encoding="utf-8",
    )
    pre_commit.chmod(pre_commit.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)

    commit_msg = hooks_dir / "commit-msg"
    commit_msg.write_text(
        "#!/bin/sh\n"
        "# Installed by tools/method/guardrails.py install-hook\n"
        "set -e\n"
        'ROOT="$(git rev-parse --show-toplevel)"\n'
        'exec python3 "$ROOT/tools/method/guardrails.py" commit-msg "$1"\n',
        encoding="utf-8",
    )
    commit_msg.chmod(commit_msg.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
    print(f"Installed {pre_commit} and {commit_msg}")
    return 0


# ── 7. Self-test suite ───────────────────────────────────────────────────────


def run_self_test() -> int:
    if shutil.which("git") is None:
        return 77
    failures: List[str] = []

    def expect(cond: bool, msg: str) -> None:
        if not cond:
            failures.append(msg)

    # A. Allowlist transition unit tests
    base_al = (
        "# Header\n"
        "Gui/foo.cpp | A5 | 4 | reads things  # step 5\n"
        "Gui/bar.cpp | A5 | 2 | writes things  # step 3.0\n"
    )
    # 1. Deleting a line -> OK
    v, st = check_allowlist_transition(
        base_al,
        "# Header\nGui/bar.cpp | A5 | 2 | writes things  # step 3.0\n",
        "architecture_allowlist.txt",
    )
    expect(not v and st["removed"] == 1, f"delete should pass: {v}")

    # 2. Lowering a count -> OK
    v, st = check_allowlist_transition(
        base_al,
        "# Header\nGui/foo.cpp | A5 | 2 | reads things  # step 5\nGui/bar.cpp | A5 | 2 | writes things  # step 3.0\n",
        "architecture_allowlist.txt",
    )
    expect(not v and st["lowered"] == 1, f"lower count should pass: {v}")

    # 3. Adding a new line -> BLOCKED
    v, _ = check_allowlist_transition(
        base_al,
        base_al + "Gui/baz.cpp | A5 | 1 | new dodge  # unplanned\n",
        "architecture_allowlist.txt",
    )
    expect(any("ADDED" in x for x in v), f"add line must block: {v}")

    # 4. Raising a count -> BLOCKED
    v, _ = check_allowlist_transition(
        base_al,
        "# Header\nGui/foo.cpp | A5 | 5 | reads things  # step 5\nGui/bar.cpp | A5 | 2 | writes things  # step 3.0\n",
        "architecture_allowlist.txt",
    )
    expect(any("RAISED" in x for x in v), f"raise count must block: {v}")

    # 5. Re-tagging (# step 5 -> # kept) -> BLOCKED
    v, _ = check_allowlist_transition(
        base_al,
        "# Header\nGui/foo.cpp | A5 | 4 | reads things  # kept\nGui/bar.cpp | A5 | 2 | writes things  # step 3.0\n",
        "architecture_allowlist.txt",
    )
    expect(any("RE-TAGGED" in x for x in v), f"re-tag must block: {v}")

    # 6. Adding header comment -> BLOCKED
    v, _ = check_allowlist_transition(
        base_al,
        base_al + "# Third exception approved\n",
        "architecture_allowlist.txt",
    )
    expect(any("comment" in x.lower() for x in v), f"added comment must block: {v}")

    # B. End-to-end git repo fixture tests (CPD, commented assertions, pre-commit, agent-hook)
    with tempfile.TemporaryDirectory(prefix="guardrails_selftest_") as tmp:
        td = pathlib.Path(tmp)
        subprocess.run(["git", "init", "-q"], cwd=td, check=True)
        subprocess.run(["git", "config", "user.email", "test@example.com"], cwd=td, check=True)
        subprocess.run(["git", "config", "user.name", "Test"], cwd=td, check=True)

        (td / "src" / "Stores").mkdir(parents=True)
        (td / "src" / "Gui" / "shot").mkdir(parents=True)
        (td / "src" / "Gui" / "tests").mkdir(parents=True)

        orig_cpp = (
            "/* Copyright (C) 2026\n * General Public License\n */\n"
            "#include <QVariantMap>\n"
            "void fillDetail(QVariantMap &out, const Analysis *a, qint64 t0) {\n"
            "    if (!a) return;\n"
            "    out.insert(QStringLiteral(\"club\"), a->clubName);\n"
            "    if (a->shaft.refusedReason) {\n"
            "        out.insert(QStringLiteral(\"clubRefused\"), shaftRefusedReasonName(a->shaft.refusedReason));\n"
            "    }\n"
            "    if (a->shaftDtl.topOutOfView) {\n"
            "        insertDtlTopOutOfView(out, a->shaftDtl.handsFromTopPx, a->shaftDtl.topClubPx);\n"
            "    }\n"
            "    out.insert(QStringLiteral(\"detail\"), liveAnalysisDetail(*a, t0));\n"
            "}\n"
        )
        (td / "governance" / "allowlists").mkdir(parents=True, exist_ok=True)
        (td / "src" / "Stores" / "writer.cpp").write_text(orig_cpp, encoding="utf-8")
        (td / "governance" / "allowlists" / "architecture_allowlist.txt").write_text(base_al, encoding="utf-8")
        (td / "src" / "Gui" / "tests" / "sample_test.cpp").write_text(
            "void t() { QVERIFY(1 == 1); }\n", encoding="utf-8"
        )
        subprocess.run(["git", "add", "-A"], cwd=td, check=True)
        subprocess.run(["git", "commit", "-q", "-m", "init"], cwd=td, check=True)

        # 7. Copy-paste with renamed local variables -> CAUGHT by cpd-diff
        pasted_cpp = (
            "#include <QVariantMap>\n"
            "void buildCard(QVariantMap &dst, const Analysis *analysis, qint64 startUs) {\n"
            "    if (!analysis) return;\n"
            "    dst.insert(QStringLiteral(\"club\"), analysis->clubName);\n"
            "    if (analysis->shaft.refusedReason) {\n"
            "        dst.insert(QStringLiteral(\"clubRefused\"), shaftRefusedReasonName(analysis->shaft.refusedReason));\n"
            "    }\n"
            "    if (analysis->shaftDtl.topOutOfView) {\n"
            "        insertDtlTopOutOfView(dst, analysis->shaftDtl.handsFromTopPx, analysis->shaftDtl.topClubPx);\n"
            "    }\n"
            "    dst.insert(QStringLiteral(\"detail\"), liveAnalysisDetail(*analysis, startUs));\n"
            "}\n"
        )
        (td / "src" / "Gui" / "shot" / "copy.cpp").write_text(pasted_cpp, encoding="utf-8")
        subprocess.run(["git", "add", "src/Gui/shot/copy.cpp"], cwd=td, check=True)
        clones = run_cpd_diff(td, "staged")
        expect(len(clones) >= 1, f"CPD should catch renamed copy-paste: {clones}")
        expect(cmd_pre_commit(td) == 1, "pre-commit must block copy-paste clone")

        # Reset staged copy
        subprocess.run(["git", "reset", "-q"], cwd=td, check=True)
        (td / "src" / "Gui" / "shot" / "copy.cpp").unlink()

        # 8. Move (delete original, add identical elsewhere) -> NOT a clone!
        (td / "src" / "Stores" / "writer.cpp").unlink()
        (td / "src" / "Gui" / "shot" / "moved.cpp").write_text(orig_cpp, encoding="utf-8")
        subprocess.run(["git", "add", "-A"], cwd=td, check=True)
        clones_move = run_cpd_diff(td, "staged")
        expect(len(clones_move) == 0, f"Move must not trigger CPD: {clones_move}")
        subprocess.run(["git", "reset", "-q", "--hard", "HEAD"], cwd=td, check=True)
        (td / "src" / "Gui" / "shot" / "moved.cpp").unlink(missing_ok=True)

        # 9. Commented-out test assertion -> BLOCKED
        (td / "src" / "Gui" / "tests" / "sample_test.cpp").write_text(
            "void t() { // QVERIFY(1 == 1);\n}\n", encoding="utf-8"
        )
        subprocess.run(["git", "add", "src/Gui/tests/sample_test.cpp"], cwd=td, check=True)
        expect(cmd_pre_commit(td) == 1, "pre-commit must block commented-out QVERIFY")
        subprocess.run(["git", "reset", "-q", "--hard", "HEAD"], cwd=td, check=True)

        # 10. Agent hook tests
        rc = handle_agent_hook(
            {"tool_name": "Bash", "tool_input": {"command": "git commit --no-verify -m x"}}, td
        )
        expect(rc == 2, f"agent-hook must deny --no-verify, got {rc}")

        rc = handle_agent_hook(
            {"tool_name": "Bash", "tool_input": {"command": "git -c core.hooksPath=/dev/null commit -m x"}}, td
        )
        expect(rc == 2, f"agent-hook must deny core.hooksPath override, got {rc}")

        rc = handle_agent_hook(
            {"tool_name": "Bash", "tool_input": {"command": "ALLOW_GUARDRAIL_EDIT=1 git commit -m x"}}, td
        )
        expect(rc == 2, f"agent-hook must deny ALLOW_GUARDRAIL_EDIT, got {rc}")

        rc = handle_agent_hook(
            {"tool_name": "Edit", "tool_input": {"file_path": str(td / "tools/method/guardrails.py")}}, td
        )
        expect(rc == 2, f"agent-hook must deny editing guardrails.py, got {rc}")

        # Allowlist edit: adding line -> deny (2); deleting line -> allow (0)
        rc = handle_agent_hook(
            {
                "tool_name": "Edit",
                "tool_input": {
                    "file_path": str(td / "governance/allowlists/architecture_allowlist.txt"),
                    "old_string": "Gui/bar.cpp | A5 | 2 | writes things  # step 3.0",
                    "new_string": "Gui/bar.cpp | A5 | 2 | writes things  # kept",
                },
            },
            td,
        )
        expect(rc == 2, f"agent-hook must deny allowlist re-tag, got {rc}")

        rc = handle_agent_hook(
            {
                "tool_name": "Edit",
                "tool_input": {
                    "file_path": str(td / "governance/allowlists/architecture_allowlist.txt"),
                    "old_string": "Gui/bar.cpp | A5 | 2 | writes things  # step 3.0\n",
                    "new_string": "",
                },
            },
            td,
        )
        expect(rc == 0, f"agent-hook must allow allowlist deletion, got {rc}")

        # 11. Read-only shell inspection of memory & guardrails -> allowed; mutating -> denied
        expect(
            handle_agent_hook(
                {"tool_name": "Bash", "tool_input": {"command": "cat ~/.claude/projects/foo/memory/bar.md"}}, td
            ) == 0,
            "agent-hook must allow reading ~/.claude/projects/.../memory/",
        )
        expect(
            handle_agent_hook(
                {"tool_name": "Bash", "tool_input": {"command": "sed -n 1,80p tools/method/guardrails.py"}}, td
            ) == 0,
            "agent-hook must allow read-only sed -n on guardrails.py",
        )
        expect(
            handle_agent_hook(
                {"tool_name": "Bash", "tool_input": {"command": "sed -i '' 's/a/b/' tools/method/guardrails.py"}}, td
            ) == 2,
            "agent-hook must deny sed -i on guardrails.py",
        )
        expect(
            handle_agent_hook(
                {"tool_name": "Bash", "tool_input": {"command": "cat x > .claude/settings.local.json"}}, td
            ) == 2,
            "agent-hook must deny redirecting into .claude/settings.local.json",
        )
        expect(
            handle_agent_hook(
                {"tool_name": "Bash", "tool_input": {"command": "rm .git/hooks/pre-commit"}}, td
            ) == 2,
            "agent-hook must deny rm .git/hooks/pre-commit",
        )

        # 12. Shell mutations of referee files (including multiline python heredocs) -> denied; read-only -> allowed
        expect(
            handle_agent_hook(
                {
                    "tool_name": "Bash",
                    "tool_input": {
                        "command": "python3 - <<'EOF'\nimport pathlib\np = pathlib.Path('src/Gui/tests/architecture_lint_test.cpp')\np.write_text('x')\nEOF"
                    },
                },
                td,
            ) == 2,
            "agent-hook must deny multiline python mutation of architecture_lint_test.cpp",
        )
        expect(
            handle_agent_hook(
                {"tool_name": "Bash", "tool_input": {"command": "git diff src/Gui/tests/architecture_lint_test.cpp"}}, td
            ) == 0,
            "agent-hook must allow git diff on architecture_lint_test.cpp",
        )

        # 13. cpd-diff --working catches clones in untracked new files too
        (td / "src" / "Gui" / "shot").mkdir(parents=True, exist_ok=True)
        (td / "src" / "Gui" / "shot" / "untracked_copy.cpp").write_text(pasted_cpp, encoding="utf-8")
        clones_untracked = run_cpd_diff(td, "working")
        expect(len(clones_untracked) >= 1, f"cpd-diff --working must catch untracked file clone: {clones_untracked}")
        (td / "src" / "Gui" / "shot" / "untracked_copy.cpp").unlink()

        # 14. Blast-radius warning triggers when >= 4 src/ subsystems are touched
        for sub in ("Core", "Analysis", "DomainModel", "App"):
            (td / "src" / sub).mkdir(parents=True, exist_ok=True)
            (td / "src" / sub / "probe.cpp").write_text(f"int f_{sub}() {{ return 1; }}\n", encoding="utf-8")
        subprocess.run(["git", "add", "src/Core/probe.cpp", "src/Analysis/probe.cpp",
                        "src/DomainModel/probe.cpp", "src/App/probe.cpp"], cwd=td, check=True)
        blast = assess_blast_radius(td, "staged")
        expect(len(blast["subsystems"]) == 4 and len(blast["warnings"]) >= 1,
               f"blast radius must warn on 4 subsystems: {blast}")
        subprocess.run(["git", "reset", "-q", "--hard", "HEAD"], cwd=td, check=True)

        # 15. agent-hook works even when invoked from outside any git repo (e.g. /tmp)
        script_path = pathlib.Path(__file__).resolve()
        outside = pathlib.Path(tempfile.gettempdir())
        p_deny = subprocess.run(
            [sys.executable, str(script_path), "agent-hook"],
            cwd=outside,
            input=json.dumps({"tool_name": "Edit", "tool_input": {"file_path": str(script_path)}}),
            capture_output=True,
            text=True,
        )
        expect(p_deny.returncode == 2, f"agent-hook from /tmp must deny editing guardrails.py, got {p_deny.returncode}")
        p_ok = subprocess.run(
            [sys.executable, str(script_path), "agent-hook"],
            cwd=outside,
            input=json.dumps({"tool_name": "Edit", "tool_input": {"file_path": str(outside / "notes.md")}}),
            capture_output=True,
            text=True,
        )
        expect(p_ok.returncode == 0, f"agent-hook from /tmp must allow unrelated file without crashing, got {p_ok.returncode}")

        # 16. AG-32: Read on information_model.md blocked when unbounded or >300 lines, allowed when <=300
        im_path = str(td / "governance/artefacts/information_model.md")
        expect(
            handle_agent_hook({"tool_name": "Read", "tool_input": {"file_path": im_path}}, td) == 2,
            "AG-32 must deny unbounded Read of information_model.md",
        )
        expect(
            handle_agent_hook({"tool_name": "Read", "tool_input": {"file_path": im_path, "limit": 500}}, td) == 2,
            "AG-32 must deny >300-line Read of information_model.md",
        )
        expect(
            handle_agent_hook({"tool_name": "Read", "tool_input": {"file_path": im_path, "offset": 1, "limit": 120}}, td) == 0,
            "AG-32 must allow bounded <=300-line Read of information_model.md",
        )

        # 17. GIT-5 & GIT-11: branch creation, force-push, rebase denied silently
        for bad_cmd in (
            "git checkout -b feature/foo",
            "git switch -c topic",
            "git push --force origin main",
            "git push -f origin main",
            "git rebase origin/main",
        ):
            expect(
                handle_agent_hook({"tool_name": "Bash", "tool_input": {"command": bad_cmd}}, td) == 2,
                f"agent-hook must deny '{bad_cmd}'",
            )
        expect(
            handle_agent_hook({"tool_name": "Bash", "tool_input": {"command": "git rebase --abort"}}, td) == 0,
            "agent-hook must allow git rebase --abort",
        )

        # 18. GIT-10: commit-msg rejects AI attribution trailers, allows normal messages
        expect(
            len(check_commit_message("Gui: fix layout\n\nCo-Authored-By: Claude <noreply@anthropic.com>\n")) >= 1,
            "commit-msg must reject AI Co-Authored-By trailer",
        )
        expect(
            len(check_commit_message("Gui: fix layout\n\nGenerated with Claude Code\n")) >= 1,
            "commit-msg must reject Generated with Claude",
        )
        expect(
            len(check_commit_message("Gui: fix layout\n\nPlain body explaining the fix.\n# Co-Authored-By: Claude\n")) == 0,
            "commit-msg must allow clean message and ignore git comments",
        )

        # 19. Privacy check catches personal home path, .local host, and local privacy_patterns.txt
        (td / "docs").mkdir(exist_ok=True)
        (td / "docs" / "leak.md").write_text("See /Users/jdoe/secret.txt\n", encoding="utf-8")
        subprocess.run(["git", "add", "docs/leak.md"], cwd=td, check=True)
        expect(len(inspect_privacy_leaks(td)) == 1 and cmd_pre_commit(td) == 1,
               "pre-commit must block personal /Users/<name>/ path")
        (td / "docs" / "leak.md").write_text("ssh dev@mybox.local\n", encoding="utf-8")
        subprocess.run(["git", "add", "docs/leak.md"], cwd=td, check=True)
        expect(len(inspect_privacy_leaks(td)) == 1, "pre-commit must block .local hostnames")
        (td / "docs" / "leak.md").write_text("See /Users/alice/example.txt and example.local\n", encoding="utf-8")
        subprocess.run(["git", "add", "docs/leak.md"], cwd=td, check=True)
        expect(len(inspect_privacy_leaks(td)) == 0, "placeholder paths/hosts must not trigger privacy check")
        (td / ".git" / "info" / "privacy_patterns.txt").write_text("# local\nSECRETBOX\n", encoding="utf-8")
        (td / "docs" / "leak.md").write_text("Run on SECRETBOX\n", encoding="utf-8")
        subprocess.run(["git", "add", "docs/leak.md"], cwd=td, check=True)
        expect(len(inspect_privacy_leaks(td)) == 1, "local privacy_patterns.txt must catch custom host")
        subprocess.run(["git", "reset", "-q", "--hard", "HEAD"], cwd=td, check=True)
        (td / "docs" / "leak.md").unlink(missing_ok=True)
        (td / ".git" / "info" / "privacy_patterns.txt").unlink(missing_ok=True)

        # 20. RTM trio sync catches mismatch between requirements.md, uc-map.csv, and use_cases.md
        art = td / "governance" / "artefacts"
        art.mkdir(parents=True, exist_ok=True)
        (art / "requirements.md").write_text(
            "| **All** | **1** | **1** | **0** | **0** | **0** | **0** |\n"
            "| REQ-CAP-1 | PO | Do thing | Why | Src | done | v1 | Must | Ev |\n",
            encoding="utf-8",
        )
        (art / "uc-map.csv").write_text(
            "req_id,status,epics,use_cases\nREQ-CAP-1,done,EP-1,UC-1\n", encoding="utf-8"
        )
        (art / "use_cases.md").write_text(
            "## EP-1 Test\nWhere it stands: 1 requirement: 1 done.\n"
            "### UC-1 Test\nWhere it stands: 1 requirement: 1 done.\n",
            encoding="utf-8",
        )
        subprocess.run(["git", "add", "governance/artefacts"], cwd=td, check=True)
        expect(check_rtm_trio_sync(td, changed_files(td, "staged")) == [],
               "consistent RTM trio must pass")
        (art / "use_cases.md").write_text(
            "## EP-1 Test\nWhere it stands: 1 requirement: 1 partial.\n"
            "### UC-1 Test\nWhere it stands: 1 requirement: 1 done.\n",
            encoding="utf-8",
        )
        subprocess.run(["git", "add", "governance/artefacts/use_cases.md"], cwd=td, check=True)
        expect(len(check_rtm_trio_sync(td, changed_files(td, "staged"))) >= 1 and cmd_pre_commit(td) == 1,
               "drifted use_cases.md must be blocked by pre-commit")
        subprocess.run(["git", "reset", "-q", "--hard", "HEAD"], cwd=td, check=True)

    if failures:
        print("SELF-TEST FAILED:", file=sys.stderr)
        for f in failures:
            print(f"  - {f}", file=sys.stderr)
        return 1
    print("guardrails.py self-test: all 20 checks passed.")
    return 0


# ── CLI ──────────────────────────────────────────────────────────────────────


def main(argv: Sequence[str]) -> int:
    ap = argparse.ArgumentParser(description="Repository mechanical guardrails.")
    ap.add_argument("--self-test", action="store_true", help="Run fixture self-tests in a temp directory.")
    sub = ap.add_subparsers(dest="cmd")

    sub.add_parser("pre-commit", help="Run all pre-commit checks on staged changes.")
    cm = sub.add_parser("commit-msg", help="Check commit message against GIT-10.")
    cm.add_argument("msg_file", type=str)
    sub.add_parser("agent-hook", help="Claude Code PreToolUse hook (reads JSON on stdin).")
    sub.add_parser("install-hook", help="Install .git/hooks/{pre-commit,commit-msg}.")

    al = sub.add_parser("allowlist-check", help="Check allowlists only shrank.")
    al.add_argument("--staged", action="store_true")
    al.add_argument("--working", action="store_true")
    al.add_argument("--base", type=str, default=None)

    cpd = sub.add_parser("cpd-diff", help="Diff-scoped copy-paste detector over production code.")
    cpd.add_argument("--staged", action="store_true")
    cpd.add_argument("--working", action="store_true")
    cpd.add_argument("--base", type=str, default=None)
    cpd.add_argument("--min-tokens", type=int, default=65)

    ns = ap.parse_args(argv)
    if ns.self_test:
        return run_self_test()

    if not ns.cmd:
        ap.print_help()
        return 2

    if ns.cmd == "agent-hook":
        # Always anchor to this script's own repository, never the caller's CWD — an agent
        # that cd's outside the repo (e.g. ~/.claude/.../memory, /tmp, or a sibling repo)
        # must never crash the hook or fail open on this repository.
        script_dir = pathlib.Path(__file__).resolve().parent
        try:
            root = git_root(script_dir)
        except Exception:
            root = script_dir.parent.parent
        return cmd_agent_hook(root)

    if ns.cmd == "commit-msg":
        return cmd_commit_msg(pathlib.Path(ns.msg_file))

    root = git_root()
    if ns.cmd == "pre-commit":
        return cmd_pre_commit(root)
    if ns.cmd == "install-hook":
        return cmd_install_hook(root)
    if ns.cmd == "allowlist-check":
        mode = "base" if ns.base else ("working" if ns.working else "staged")
        violations, stats = run_allowlist_check(root, mode, ns.base)
        print(
            f"Allowlist delta: -{stats['removed']} deleted, {stats['lowered']} lowered, "
            f"+{stats['added']} added, {stats['raised']} raised, {stats['retagged']} re-tagged"
        )
        if violations:
            for v in violations:
                print(f"  * {v}", file=sys.stderr)
            return 1
        return 0
    if ns.cmd == "cpd-diff":
        mode = "base" if ns.base else ("working" if ns.working else "staged")
        clones = run_cpd_diff(root, mode, ns.base, min_tokens=ns.min_tokens)
        if not clones:
            print("cpd-diff: 0 new production clones.")
            return 0
        print(f"cpd-diff: {len(clones)} new production clone(s):")
        for cl in clones:
            print(
                f"  * {cl['file_a']}:{cl['start_a']}-{cl['end_a']} <-> "
                f"{cl['file_b']}:{cl['start_b']}-{cl['end_b']} (~{cl['tokens']} tokens)"
            )
        return 1
    return 2


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
