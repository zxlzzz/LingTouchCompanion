"""Run with python scripts/test_review.py. Requires Pillow, no Office installation."""
from contextlib import redirect_stdout
from io import StringIO
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

from PIL import Image
import review


class FigureReview(unittest.TestCase):
    def test_geometry(self):
        box = (10, 20, 60, 40)
        self.assertTrue(review.overlaps(box, box))
        self.assertFalse(review.overlaps(box, (60, 20, 70, 40)))
        for segment in [(30, 80, 30, 0), (0, 30, 70, 30), (0, 0, 70, 60)]:
            self.assertTrue(review.crosses(segment, box))
            self.assertTrue(review.crosses(segment[2:] + segment[:2], box))
        self.assertFalse(review.crosses((0, 20, 70, 20), box))
        self.assertFalse(review.crosses((0, 30, 10, 30), box))
        self.assertFalse(review.crosses((0, 0, 60, 16), box))

    def test_batch(self):
        with TemporaryDirectory() as tmp:
            folder = Path(tmp)
            a, b = folder/"图 1.png", folder/"图 2.png"
            Image.new("RGBA", (1772, 300)).save(a)
            Image.new("RGB", (600, 100)).save(b)
            buf = StringIO()
            with patch("sys.argv", ["review", str(a), str(b)]), redirect_stdout(buf):
                self.assertEqual(1, review.main())
            self.assertIn("REVIEW: 2:", buf.getvalue())
            self.assertNotIn("REVIEW: 1:", buf.getvalue())
            root, = folder.glob("figure-review-*")
            self.assertTrue((root/"overview.png").is_file())
            with Image.open(root/"1/1-gray.png") as proof:
                self.assertEqual(proof.width, 567)
                self.assertEqual(proof.getpixel((0, 0)), 255)


if __name__ == "__main__":
    unittest.main()
