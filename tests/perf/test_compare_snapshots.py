"""Inject regressions into temporary copies only."""
from pathlib import Path
import shutil
import tempfile
import unittest

from PIL import Image

from compare_snapshots import VIEWS, difference


class SnapshotDifferences(unittest.TestCase):
    def test_markup(self):
        cases = [
            ("outline", 'id="notes-1"', 'id="wrong-anchor"'),
            ("outline", 'data-source-line="6"', 'data-source-line="61"'),
            ("diagrams", "<mi>π</mi>", "<mi>λ</mi>"),
        ]
        for name, old, new in cases:
            with self.subTest(change=old), tempfile.TemporaryDirectory() as tmp:
                expected = VIEWS / name / "reading.html"
                actual = Path(tmp) / expected.name
                text = expected.read_text(encoding="utf-8")
                self.assertIn(old, text)
                actual.write_text(text.replace(old, new, 1), encoding="utf-8")
                reason = difference(expected, actual, None)
                self.assertIsNotNone(reason)
                print(name, reason)

    def test_pixel(self):
        with tempfile.TemporaryDirectory() as tmp:
            expected = VIEWS / "cards/reading.png"
            actual = Path(tmp) / expected.name
            diff = Path(tmp) / "diff.png"
            with Image.open(expected) as image:
                image.putpixel((7, 9), (255, 0, 0, 255))
                image.save(actual)
            self.assertIn("pixels (7, 9, 8, 10)", difference(expected, actual, diff))
            self.assertTrue(diff.is_file())


if __name__ == "__main__":
    unittest.main()
