import os
import struct
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'scripts'))
import check  # noqa: E402


def write_bmp(path, width, height, pixel):
    """A 24-bit BMP whose pixels come from pixel(x, y) -> (b, g, r)."""
    row = width * 3
    pixels = b''.join(bytes(pixel(x, y)) for y in range(height) for x in range(width))
    header = struct.pack('<2sIHHI', b'BM', 54 + len(pixels), 0, 0, 54)
    info = struct.pack('<IiiHHIIiiII', 40, width, height, 1, 24, 0, row * height, 0, 0, 0, 0)
    with open(path, 'wb') as out:
        out.write(header + info + pixels)


class Comparisons(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.mkdtemp()

    def path(self, name):
        return os.path.join(self.folder, name)

    def test_equal_pictures_and_gpu_rounding_pass(self):
        write_bmp(self.path('a.bmp'), 40, 30, lambda x, y: (x, y, 100))
        write_bmp(self.path('b.bmp'), 40, 30, lambda x, y: (x + 1, y, 100))  # one step everywhere: rounding
        self.assertIsNone(check.compare_file(self.path('a.bmp'), self.path('b.bmp')))

    def test_a_changed_area_is_found(self):
        write_bmp(self.path('a.bmp'), 40, 30, lambda x, y: (x, y, 100))
        write_bmp(self.path('b.bmp'), 40, 30, lambda x, y: (x, y, 200 if x < 4 and y < 4 else 100))  # 16 pixels
        self.assertIn('differ', check.compare_file(self.path('a.bmp'), self.path('b.bmp')))

    def test_a_different_size_is_found(self):
        write_bmp(self.path('a.bmp'), 40, 30, lambda x, y: (0, 0, 0))
        write_bmp(self.path('b.bmp'), 30, 40, lambda x, y: (0, 0, 0))
        self.assertIn('size', check.compare_file(self.path('a.bmp'), self.path('b.bmp')))

    def test_a_changed_report_line_is_named(self):
        for name, text in (('a.txt', 'ok one\nok two\n'), ('b.txt', 'ok one\nFAIL two\n')):
            open(self.path(name), 'w').write(text)
        self.assertIn('line 2', check.compare_file(self.path('a.txt'), self.path('b.txt')))

    def test_report_numbers_allow_gpu_noise_but_not_real_changes(self):
        noise = ('ev 13.830590 source x sunT 0.785540', 'ev 13.830585 source x sunT 0.785540')
        self.assertTrue(check.same_line(*noise))
        self.assertFalse(check.same_line('ev 13.830590 source x', 'ev 13.900000 source x'))
        self.assertFalse(check.same_line('binconfig size 2834140', 'binconfig size 2834141'))  # counts exact
        self.assertFalse(check.same_line('ground raise: 37 vertices', 'ground raise: 38 vertices'))
        self.assertFalse(check.same_line('ev 13.830590 source x', 'ev 13.830590 source y'))

    def test_binary_outputs_compare_byte_for_byte(self):
        open(self.path('a.bin'), 'wb').write(b'\x00\x01\x02')
        open(self.path('b.bin'), 'wb').write(b'\x00\x01\x03')
        self.assertIsNotNone(check.compare_file(self.path('a.bin'), self.path('b.bin')))
        self.assertIsNone(check.compare_file(self.path('a.bin'), self.path('a.bin')))


class ColourLiterals(unittest.TestCase):
    def test_literals_are_found_outside_the_theme_module_only(self):
        folder = tempfile.mkdtemp()
        panel = [
            'ImGui::TextColored({1, 0.5f, 0.4f, 1}, "x");',
            'ImU32 colour = IM_COL32(1, 2, 3, 4);',
            'ImVec4 clip{low.x, low.y, high.x, high.y};',
            'ImGui::TextColored(theme::vec(theme::OK), "y");',
        ]
        sources = {'panel.cpp': '\n'.join(panel) + '\n', 'theme.cpp': 'return IM_COL32(1, 2, 3, 4);\n'}
        for name, text in sources.items():
            with open(os.path.join(folder, name), 'w', encoding='utf-8') as out:
                out.write(text)
        found = check.colour_literals(folder)
        self.assertEqual([line.split(': ')[0] for line in found], ['panel.cpp:1', 'panel.cpp:2'])


class Icons(unittest.TestCase):
    def test_an_icon_missing_from_the_atlas_list_is_named(self):
        folder = tempfile.mkdtemp()
        theme = os.path.join(folder, 'theme.cpp')
        with open(theme, 'w', encoding='utf-8') as out:
            out.write('static const char* const kAtlasIcons[] = {\n    ICON_LC_EYE,\n};\nICON_LC_LOCK in a comment\n')
        with open(os.path.join(folder, 'panel.cpp'), 'w', encoding='utf-8') as out:
            out.write('label(ICON_LC_EYE);\nlabel(ICON_LC_LOCK " locked");\n')
        self.assertEqual(check.unlisted_icons(folder, theme), ['panel.cpp:2: ICON_LC_LOCK'])


if __name__ == '__main__':
    unittest.main()
