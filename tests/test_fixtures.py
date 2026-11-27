import os
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FIXTURES = os.path.join(ROOT, 'tests', 'fixtures')
sys.path.insert(0, FIXTURES)
import make_fixtures


class Fixtures(unittest.TestCase):
    def test_the_script_writes_the_committed_files(self):
        with tempfile.TemporaryDirectory() as folder:
            make_fixtures.write_all(folder)
            for base, _, names in os.walk(folder):
                for name in names:
                    written = os.path.join(base, name)
                    relative = os.path.relpath(written, folder)
                    committed = os.path.join(FIXTURES, relative)
                    with self.subTest(relative), open(written, 'rb') as new, open(committed, 'rb') as old:
                        self.assertEqual(new.read(), old.read())


if __name__ == '__main__':
    unittest.main()
