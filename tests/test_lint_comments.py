"""The comment ban: what counts as a comment, and that the baseline can only shrink."""
import contextlib
import importlib.util
import io
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SPEC = importlib.util.spec_from_file_location("lint_comments", ROOT / "scripts" / "lint_comments.py")
lint = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(lint)


class FindCommentsTest(unittest.TestCase):
    def texts(self, suffix, source):
        return [c for _, c in lint.find_comments(suffix, source)]

    def test_python(self):
        source = '#!/usr/bin/env python3\n"""doc # no"""\nx = "# no"  # yes\nimport os  # noqa: F401\n'
        self.assertEqual(lint.find_comments(".py", source), [(3, "# yes"), (4, "# noqa: F401")])

    def test_c(self):
        source = 'char *u = "http://a/*b*/";\nint q = \'"\'; /* one\n two */ int r; // three\n'
        self.assertEqual(lint.find_comments(".c", source), [(2, "/* one\n two */"), (2 + 1, "// three")])

    def test_unterminated_c_comment(self):
        self.assertEqual(self.texts(".h", "int a; /* open"), ["/* open"])

    def test_toml(self):
        self.assertEqual(self.texts(".toml", 'a = "#no"\nb = \'#no\' # yes\nc = """\n# no\n"""\n'), ["# yes"])

    def test_yaml(self):
        self.assertEqual(self.texts(".yml", "# top\na: 'x # no'\nb: it's#no # yes\nc: \"# no\"\n"), ["# top", "# yes"])


class RatchetTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        subprocess.run(["git", "init", "-q", tmp.name], check=True)
        self.source = self.root / "a.c"
        self.baseline = self.root / "baseline.txt"
        self.baseline.write_text("/* old */\n/* old */\n", encoding="utf-8")

    def run_lint(self, source, *args):
        self.source.write_text(source, encoding="utf-8")
        self.output = io.StringIO()
        with contextlib.redirect_stdout(self.output):
            return lint.main(list(args), self.root, self.baseline)

    def test_baseline_comments_pass_wherever_they_move(self):
        self.assertEqual(self.run_lint("\n\n/* old */ int a;\n/*  old\n */\n"), 0)

    def test_a_new_comment_fails_and_update_does_not_admit_it(self):
        source = "/* old */\n/* old */\nint a; // new\n"
        self.assertEqual(self.run_lint(source), 1)
        self.assertIn("a.c:3: comment not allowed: // new", self.output.getvalue())
        self.assertEqual(self.run_lint(source, "--update"), 1)
        self.assertNotIn("new", self.baseline.read_text(encoding="utf-8"))

    def test_another_copy_of_a_baseline_comment_fails(self):
        self.assertEqual(self.run_lint("/* old */\n/* old */\n/* old */\n"), 1)

    def test_a_removed_comment_fails_until_it_is_locked_in(self):
        self.assertEqual(self.run_lint("/* old */\n"), 1)
        self.assertEqual(self.run_lint("/* old */\n", "--update"), 0)
        self.assertEqual(self.baseline.read_text(encoding="utf-8"), "/* old */\n")
        self.assertEqual(self.run_lint("/* old */\n/* old */\n"), 1)


if __name__ == "__main__":
    unittest.main()
