import unittest
from importlib.resources import files
from types import CapsuleType

import tree_sitter_diagnostic_dash as grammar

from tree_sitter import Language, Parser


class BindingsTest(unittest.TestCase):
    def test_language_capsule_parses_source_and_exposes_faults(self):
        capsule = grammar.language()
        self.assertIsInstance(capsule, CapsuleType)
        language = Language(capsule)
        self.assertEqual(language.name, "diagnostic_dash")
        source = b"cat >\n"
        tree = Parser(language).parse(source)
        self.assertEqual(tree.root_node.type, "program")
        self.assertFalse(tree.root_node.has_error)
        self.assertEqual(tree.root_node.text, source)
        self.assertIn("fault: (redirect_target_gap)", str(tree.root_node))

    def test_package_contains_python_type_files(self):
        package = files(grammar)
        for filename in ("binding.pyi", "py.typed"):
            with self.subTest(filename=filename):
                self.assertTrue(package.joinpath(filename).is_file())


if __name__ == "__main__":
    unittest.main()
