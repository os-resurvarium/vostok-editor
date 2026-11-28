import os
import struct
import sys
import tempfile
import unittest
from unittest import mock

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'scripts'))
import package  # noqa: E402

SECTION_RVA = 0x1000
SECTION_FILE_OFFSET = 0x200


def pe_importing(*names):
    """A minimal 64-bit PE file whose only import is `names` from one DLL, the last one by ordinal."""
    descriptor_bytes = 2 * 20
    thunks_at = descriptor_bytes
    strings_at = thunks_at + 8 * (len(names) + 2)
    section = bytearray(strings_at)
    strings = bytearray()
    thunks = []
    for name in names[:-1]:
        thunks.append(SECTION_RVA + strings_at + len(strings))
        strings += struct.pack('<H', 0) + name.encode() + b'\0'
    thunks.append(1 << 63 | 7)  # the ordinal import: no name to read
    dll_at = SECTION_RVA + strings_at + len(strings)
    strings += b'KERNEL32.dll\0'
    struct.pack_into('<5I', section, 0, SECTION_RVA + thunks_at, 0, 0, dll_at, SECTION_RVA + thunks_at)
    struct.pack_into(f'<{len(thunks)}Q', section, thunks_at, *thunks)
    section += strings
    optional_size = 112 + 16 * 8
    optional = bytearray(optional_size)
    struct.pack_into('<H', optional, 0, 0x20B)
    struct.pack_into('<II', optional, 120, SECTION_RVA, descriptor_bytes)  # data directory 1: the import table
    header = bytearray(SECTION_FILE_OFFSET)
    struct.pack_into('<I', header, 0x3C, 0x40)
    header[0x40:0x44] = b'PE\0\0'
    struct.pack_into('<HHIIIHH', header, 0x44, 0x8664, 1, 0, 0, 0, optional_size, 0)
    header[0x58 : 0x58 + optional_size] = optional
    struct.pack_into('<8sIIII', header, 0x58 + optional_size, b'.rdata', len(section), SECTION_RVA, len(section),
                     SECTION_FILE_OFFSET)
    return bytes(header + section)


class ImportTable(unittest.TestCase):
    def test_lists_the_imports_by_name(self):
        exe = pe_importing('CreateFileW', 'OpenProcess', 'ordinal')
        self.assertEqual(package.imported_functions(exe), {'CreateFileW', 'OpenProcess'})

    def test_the_forbidden_functions_are_found_among_them(self):
        exe = pe_importing('CreateFileW', 'WriteProcessMemory', 'ordinal')
        self.assertEqual(package.FORBIDDEN_IMPORTS & package.imported_functions(exe), {'WriteProcessMemory'})

    def test_a_clean_exe_has_none(self):
        exe = pe_importing('CreateFileW', 'ReadFile', 'ordinal')
        self.assertFalse(package.FORBIDDEN_IMPORTS & package.imported_functions(exe))


class BundledPython(unittest.TestCase):
    def test_a_download_with_another_hash_is_refused_and_removed(self):
        with tempfile.TemporaryDirectory() as folder:
            cached = os.path.join(folder, 'python.zip')
            open(cached, 'wb').write(b'not the pinned package')
            with mock.patch.object(package, 'PYTHON_ZIP', cached), self.assertRaises(SystemExit):
                package.python_package()
            self.assertFalse(os.path.exists(cached))

    def test_the_pin_is_a_sha256(self):
        self.assertRegex(package.PYTHON_SHA256, r'^[0-9a-f]{64}$')
        self.assertIn(package.PYTHON_VERSION, package.PYTHON_URL)


if __name__ == '__main__':
    unittest.main()
