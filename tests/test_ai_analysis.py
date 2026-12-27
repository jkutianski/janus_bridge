import importlib.util
import json
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest import mock


ROOT = Path(__file__).resolve().parent.parent
SPEC = importlib.util.spec_from_file_location(
    "ai_analysis", ROOT / ".github" / "scripts" / "ai_analysis.py"
)
analysis = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(analysis)


class AiAnalysisTest(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        (self.root / "source.cpp").write_text("first\nsecond\n", encoding="utf-8")
        for name in ("beta", "alpha"):
            directory = self.root / ".agents" / "skills" / name
            directory.mkdir(parents=True)
            (directory / "SKILL.md").write_text(
                f"---\nname: {name}\ndescription: test\n---\nInstructions\n", encoding="utf-8"
            )
        self.response = {
            "status": "partial",
            "summary": "Static review",
            "findings": [],
            "limitations": ["Hardware was not tested."],
        }

    def test_runs_every_skill_with_read_only_tools_and_stable_report(self):
        result = subprocess.CompletedProcess([], 0, json.dumps(self.response), "")
        output = self.root / "output"
        with mock.patch.object(analysis, "ROOT", self.root), \
             mock.patch.object(analysis.subprocess, "run", return_value=result) as run, \
             mock.patch.dict(analysis.os.environ, {"GITHUB_SHA": "abc", "AI_ANALYSIS_MODEL": "test-model"}):
            self.assertEqual(analysis.main(["--copilot", "copilot", "--output", str(output)]), 0)
        self.assertEqual(run.call_count, 2)
        for call in run.call_args_list:
            command = call.args[0]
            self.assertIn("--available-tools=view,grep,glob", command)
            self.assertIn("--disable-builtin-mcps", command)
            self.assertIn("--model", command)
        report = json.loads((output / "report.json").read_text(encoding="utf-8"))
        self.assertEqual([section["skill"] for section in report["sections"]], ["alpha", "beta"])
        self.assertEqual(report["commit"], "abc")
        self.assertEqual(report["model"], "test-model")
        markdown = (output / "report.md").read_text(encoding="utf-8")
        self.assertLess(markdown.index("## alpha"), markdown.index("## beta"))
        self.assertIn("tests, builds, measurements and hardware were not run", markdown)

    def test_failed_or_invalid_response_is_reported_without_hiding_other_skills(self):
        valid = subprocess.CompletedProcess([], 0, json.dumps(self.response), "")
        invalid = subprocess.CompletedProcess([], 0, "not json", "")
        output = self.root / "output"
        with mock.patch.object(analysis, "ROOT", self.root), \
             mock.patch.object(analysis.subprocess, "run", side_effect=[invalid, valid]):
            self.assertEqual(analysis.main(["--copilot", "copilot", "--output", str(output)]), 1)
        report = json.loads((output / "report.json").read_text(encoding="utf-8"))
        self.assertEqual([section["status"] for section in report["sections"]], ["error", "partial"])
        self.assertIn("Invalid JSON", report["sections"][0]["summary"])
        self.assertIn("Unavailable: analysis failed.", (output / "report.md").read_text(encoding="utf-8"))

    def test_findings_require_real_file_and_line_and_are_sorted(self):
        def finding(severity, path, line):
            return {"severity": severity, "title": "Title", "path": path, "line": line,
                    "evidence": "Evidence", "recommendation": "Recommendation"}

        self.response["findings"] = [finding("low", "source.cpp", 2), finding("high", "source.cpp", 1)]
        result = analysis.validate_response("```json\n" + json.dumps(self.response) + "\n```", self.root)
        self.assertEqual([item["severity"] for item in result["findings"]], ["high", "low"])
        for invalid in [finding("high", "../outside.cpp", 1), finding("high", "source.cpp", 3),
                        finding("high", "source.cpp", True)]:
            self.response["findings"] = [invalid]
            with self.subTest(finding=invalid), self.assertRaises(ValueError):
                analysis.validate_response(json.dumps(self.response), self.root)

    def test_partial_response_requires_a_limitation(self):
        self.response["limitations"] = []
        with self.assertRaisesRegex(ValueError, "must include a limitation"):
            analysis.validate_response(json.dumps(self.response), self.root)

    def test_invalid_enum_types_are_validation_errors(self):
        self.response["status"] = []
        with self.assertRaisesRegex(ValueError, "Invalid status"):
            analysis.validate_response(json.dumps(self.response), self.root)
        self.response["status"] = "partial"
        self.response["findings"] = [{
            "severity": {}, "title": "Title", "path": "source.cpp", "line": 1,
            "evidence": "Evidence", "recommendation": "Recommendation",
        }]
        with self.assertRaisesRegex(ValueError, "Invalid finding severity"):
            analysis.validate_response(json.dumps(self.response), self.root)

    def test_timeout_and_process_failure_are_reported(self):
        for error, expected in [
            (subprocess.TimeoutExpired("copilot", 300), "timed out"),
            (subprocess.CompletedProcess([], 1, "", "private details"), "exited with status 1"),
        ]:
            with self.subTest(error=error), mock.patch.object(analysis.subprocess, "run") as run:
                if isinstance(error, Exception):
                    run.side_effect = error
                else:
                    run.return_value = error
                result = analysis.analyze_skill("alpha", "instructions", self.root, "copilot", "")
            self.assertEqual(result["status"], "error")
            self.assertIn(expected, result["summary"])
            self.assertNotIn("private details", result["summary"])

    def test_missing_skill_file_is_an_error(self):
        (self.root / ".agents" / "skills" / "beta" / "SKILL.md").unlink()
        with self.assertRaisesRegex(ValueError, "Missing skill file"):
            analysis.load_skills(self.root)


if __name__ == "__main__":
    unittest.main()
