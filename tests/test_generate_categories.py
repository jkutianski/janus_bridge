import ast
import importlib.util
import json
import tempfile
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parent.parent
SPEC = importlib.util.spec_from_file_location(
    "generate_categories", ROOT / "profiles" / "generate_categories.py"
)
generator = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(generator)


class GenerateCategoriesTest(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.directory = Path(self.temporary.name)
        self.categories = self.directory / "categories.json"
        self.profiles = self.directory / "profiles.json"
        self.output = self.directory / "generated.h"
        self.profiles.write_text(json.dumps({"profiles": [{"id": "outlet_dp1"}]}), encoding="utf-8")

    def test_generates_actual_catalog_as_valid_json(self):
        source = json.loads((ROOT / "profiles" / "categories.json").read_text(encoding="utf-8"))
        profile_ids = sorted({profile for category in source
                              for profile in category.get("janusProfiles", [])})
        self.profiles.write_text(json.dumps({"profiles": [{"id": profile} for profile in profile_ids]}),
                                 encoding="utf-8")
        generator.generate(ROOT / "profiles" / "categories.json",
                           self.profiles, self.output)
        declaration = self.output.read_text(encoding="utf-8").split(" = ", 1)[1].strip()
        generated = json.loads(ast.literal_eval(declaration.removesuffix(";")))
        expected = [{"categoryCode": item["categoryCode"],
                     "janusProfiles": item.get("janusProfiles", [])} for item in source]
        self.assertEqual(generated, expected)

    def test_rejects_invalid_mappings_without_writing_header(self):
        for value in [
            [{"categoryCode": "cz", "janusProfiles": ["missing"]}],
            [{"categoryCode": "cz"}, {"categoryCode": "cz"}],
            [{"categoryCode": "CZ", "janusProfiles": []}],
            [{"categoryCode": "cz", "janusProfiles": ["outlet_dp1", "outlet_dp1"]}],
            [{"categoryCode": "cz", "janusProfiles": "outlet_dp1"}],
        ]:
            with self.subTest(value=value):
                self.categories.write_text(json.dumps(value), encoding="utf-8")
                with self.assertRaises(ValueError):
                    generator.generate(self.categories, self.profiles, self.output)
                self.assertFalse(self.output.exists())

    def test_accepts_legacy_profile_array_and_hyphenated_id(self):
        self.profiles.write_text(json.dumps([{"id": "outlet-dp1"}]), encoding="utf-8")
        self.categories.write_text(json.dumps([
            {"categoryCode": "cz", "janusProfiles": ["outlet-dp1"]}
        ]), encoding="utf-8")
        generator.generate(self.categories, self.profiles, self.output)
        self.assertIn("outlet-dp1", self.output.read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
