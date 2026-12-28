"""Fail when a source comment is added. Decisions go in docs/adr, hacks in an issue.

Comments that predate the ban are listed, one per line, in comment_baseline.txt. The list may only
shrink: a comment missing from it fails the check, and so does an entry whose comment is gone, until
`--update` removes it. `--update` never adds an entry.
"""
import argparse
import io
import re
import subprocess
import sys
import tokenize
from collections import Counter
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BASELINE = Path(__file__).resolve().with_name("comment_baseline.txt")

STRING = r'"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\''
C_TOKEN = re.compile(STRING + r"|(?P<comment>/\*.*?(?:\*/|\Z)|//(?:\\\n|[^\n])*)", re.S)
TOML_TOKEN = re.compile(r'""".*?"""|\'\'\'.*?\'\'\'|"(?:\\.|[^"\\\n])*"|\'[^\'\n]*\'|(?P<comment>#[^\n]*)', re.S)
YAML_TOKEN = re.compile(r'(?<!\w)(?:"(?:\\.|[^"\\])*"|\'[^\']*\')|(?:(?<=\s)|\A)(?P<comment>#[^\n]*)')
PATTERNS = {".c": C_TOKEN, ".h": C_TOKEN, ".inc": C_TOKEN, ".java": C_TOKEN, ".toml": TOML_TOKEN, ".yml": YAML_TOKEN, ".yaml": YAML_TOKEN}
SUFFIXES = {".py", *PATTERNS}


def find_comments(suffix, text):
    """[(line number, comment)] for every comment in `text`, the source of a file with this suffix."""
    if suffix == ".py":
        tokens = tokenize.generate_tokens(io.StringIO(text).readline)
        found = [(t.start[0], t.string) for t in tokens if t.type == tokenize.COMMENT]
        return [(line, c) for line, c in found if not (line == 1 and c.startswith("#!"))]
    return [(text.count("\n", 0, m.start()) + 1, m["comment"]) for m in PATTERNS[suffix].finditer(text) if m["comment"]]


def normalise(comment):
    return " ".join(comment.split())


def compare(found, baseline):
    """(new, gone): comments absent from the baseline, and a Counter of entries with no comment left."""
    left = Counter(baseline)
    new = []
    for path, line, comment in found:
        if left[comment]:
            left[comment] -= 1
        else:
            new.append((path, line, comment))
    return new, +left


def scan(root):
    names = subprocess.run(["git", "ls-files", "-z", "--cached", "--others", "--exclude-standard"],
                           cwd=root, capture_output=True, check=True).stdout.decode("utf-8").split("\0")
    found = []
    for name in sorted(set(names)):
        path = root / name
        if path.suffix in SUFFIXES and path.is_file():
            text = path.read_text(encoding="utf-8")
            found += [(name, line, normalise(c)) for line, c in find_comments(path.suffix, text)]
    return found


def main(argv=None, root=ROOT, baseline_path=BASELINE):
    parser = argparse.ArgumentParser(description="Ban source comments, except those already in the baseline.")
    parser.add_argument("--update", action="store_true", help="drop baseline entries whose comment is gone")
    args = parser.parse_args(argv)
    baseline = Counter(baseline_path.read_text(encoding="utf-8").splitlines())
    new, gone = compare(scan(root), baseline)
    for path, line, comment in new:
        print(f"{path}:{line}: comment not allowed: {comment}")
    if new:
        print(f"\n{len(new)} new comment(s). Say it in the code, record a decision in docs/adr, or file an issue for a hack.")
    if gone and args.update:
        baseline -= gone
        baseline_path.write_text("".join(f"{c}\n" for c in sorted(baseline.elements())), encoding="utf-8", newline="\n")
    elif gone:
        print(f"{gone.total()} baseline comment(s) no longer exist. Lock that in with: python scripts/lint_comments.py --update")
    print(f"{baseline.total()} comment(s) left in the baseline")
    return 1 if new or (gone and not args.update) else 0


if __name__ == "__main__":
    sys.exit(main())
