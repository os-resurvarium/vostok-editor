"""Compiles and disassembles HLSL shaders with the Windows D3D compilers (through ctypes, no SDK needed)."""

# The 0.69d shaders were built with d3dcompiler_43 (June 2010 SDK), which Windows still ships in System32, so
# recompiling with it reproduces the original bytecode.

import ctypes
import re

_c43 = ctypes.WinDLL('d3dcompiler_43')
_c47 = ctypes.WinDLL('d3dcompiler_47')


class _Macro(ctypes.Structure):
    """D3D_SHADER_MACRO: one #define passed to the compiler."""

    _fields_ = [('Name', ctypes.c_char_p), ('Definition', ctypes.c_char_p)]


def _blob(blob):
    """(bytes) of an ID3DBlob, then Release it."""
    # Call the COM methods through the vtable: 2 = Release, 3 = GetBufferPointer, 4 = GetBufferSize.
    vtable = ctypes.cast(ctypes.cast(blob, ctypes.POINTER(ctypes.c_void_p))[0], ctypes.POINTER(ctypes.c_void_p))
    ptr = ctypes.WINFUNCTYPE(ctypes.c_void_p, ctypes.c_void_p)(vtable[3])(blob)
    size = ctypes.WINFUNCTYPE(ctypes.c_size_t, ctypes.c_void_p)(vtable[4])(blob)
    data = ctypes.string_at(ptr, size)
    ctypes.WINFUNCTYPE(ctypes.c_ulong, ctypes.c_void_p)(vtable[2])(blob)
    return data


def compile_shader(src: str, defines: dict, target='ps_4_0', entry='main', flags=0) -> bytes:
    """DXBC of `src` (includes must already be inlined). Raises with the compiler's message on error."""
    # The macro list ends with an empty entry.
    macros = (_Macro * (len(defines) + 1))(
        *[_Macro(macro_name.encode(), str(macro_value).encode()) for macro_name, macro_value in defines.items()],
        _Macro(None, None),
    )
    code, err = ctypes.c_void_p(), ctypes.c_void_p()
    source_bytes = src.encode()
    hr = _c43.D3DCompile(
        source_bytes,
        len(source_bytes),
        b'tone_mapping.ps',
        macros,
        None,
        entry.encode(),
        target.encode(),
        flags,
        0,
        ctypes.byref(code),
        ctypes.byref(err),
    )
    msg = _blob(err).decode('ascii', 'replace') if err else ''
    if hr != 0:
        raise RuntimeError(f'D3DCompile failed {hr & 0xFFFFFFFF:#x}:\n{msg}')
    return _blob(code)


def disassemble(dxbc: bytes) -> str:
    """The compiler's text listing of a shader."""
    out = ctypes.c_void_p()
    hr = _c47.D3DDisassemble(dxbc, len(dxbc), 0, None, ctypes.byref(out))
    if hr != 0:
        raise RuntimeError(f'D3DDisassemble failed {hr & 0xFFFFFFFF:#x}')
    return _blob(out).decode('ascii', 'replace').replace('\r', '').rstrip('\0')


def instructions(dxbc: bytes) -> list:
    """The shader's instruction lines (from the ps_x_y line on, no comments): what the GPU runs."""
    text = disassemble(dxbc)
    body = text[text.index('\nps_') + 1 :]
    return [line.rstrip() for line in body.split('\n') if line.strip() and not line.lstrip().startswith('//')]


def inline_includes(src: str, files: dict) -> str:
    """Replace #include "name" lines with files[name]."""
    return re.sub(r'^#include "([^"]+)".*$', lambda match: files[match[1]], src, flags=re.M)
