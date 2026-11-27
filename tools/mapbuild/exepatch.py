"""The test copy's survarium.exe: the archive signature check off and, for 0.69, the limits big maps overflow raised."""

import os
import struct
import sys

from mapbuild.collect import read_file

# The start of each client's archive signature check, and the code that replaces it (return 0 = accepted).
SIGNATURE_CHECK_OLD_CLIENT = bytes.fromhex("558bec83e4f883ec2853568b75088d44240c5033db535389")
SIGNATURE_CHECK_NEW_CLIENT = bytes.fromhex("4c894c24204489442418488954241048894c24084881ec08010000")
RETURN_ZERO_OLD_CLIENT = bytes.fromhex("33c0c3")
RETURN_ZERO_NEW_CLIENT = bytes.fromhex("31c0c3")
# binaries subfolder -> (game version tag, signature check bytes, replacement).
CLIENTS = {
    "x86": ("047", SIGNATURE_CHECK_OLD_CLIENT, RETURN_ZERO_OLD_CLIENT),
    "x64": ("069", SIGNATURE_CHECK_NEW_CLIENT, RETURN_ZERO_NEW_CLIENT),
}
# The 0.69 patches below raise fixed limits that big maps overflow. Addresses are virtual addresses in 0.69d's
# survarium.exe; every patch first checks the bytes it replaces, so another build stops the bake instead.
# The render scene's loose octree: 8192 nodes overflow at load on big maps; raised to 65536 (80 bytes each, 5 MB).
RENDER_OCTREE_NODES_NEW_CLIENT = bytes.fromhex("ba002000000f28d6e8")
RENDER_OCTREE_PATCH_NEW_CLIENT = bytes.fromhex("ba00000100")
# The render streaming manager's surface list (a buffer_vector: 16384 entries inline, used only through its begin /
# end / capacity pointers) overflows in dense places: the manager's constructor call goes to a routine in int3
# padding that also points the list at 65536 entries (23 MB) from VirtualAlloc; without memory it stays as shipped.
SURFACE_LIST_CALL = 0x2004C7491
SURFACE_LIST_CALL_BYTES = bytes.fromhex("e82a42fbff")
SURFACE_LIST_CONSTRUCTOR = 0x20047B6C0
SURFACE_LIST_ROUTINE = 0x200028145
SURFACE_LIST_ROUTINE_ROOM = 187
VIRTUAL_ALLOC_IMPORT = 0x2008A6158
SURFACE_LIST_BYTES = 65536 * 0x160
# get_frame's list of visible surface instances (16384 pointers inline on its stack) overflowed on a 50 000 object
# town: its setup calls a routine in padding that points it at a VirtualAlloc block, allocated once and kept in
# .data's zeroed slack (VISIBLE_LIST_SLOT); without memory the list stays as shipped.
VISIBLE_LIST_SETUP = 0x20047E971
VISIBLE_LIST_SETUP_BYTES = bytes.fromhex(
    "488d85383a0500488985203a0500488d85383a0500488985283a0500488d85383a0700488985303a0500"
)
VISIBLE_LIST_ROUTINE = 0x20004BED4  # the start of the exe's only long int3 run (300 bytes)
VISIBLE_LIST_ROUTINE_ROOM = 204
VISIBLE_LIST_SLOT = 0x215D9D7A0
VISIBLE_LIST_BYTES = 65536 * 8
# Two global lists of a render stage (the frame's model data, 16384 inline, and its de-duplicated resources, 8192)
# overflowed next: the visible list routine takes MOVED_LIST_BYTES more per list and calls MOVE_LISTS_ROUTINE, which
# points each list at its part of the block while the list is empty.
MOVED_LISTS = (0x200B1F600, 0x200AFF5E0)
MOVED_LIST_BYTES = 65536 * 8
# get_frame's frustum query fills a list of 16384 model pointers on its stack; a view into that town finds about
# 28 000 and near models were dropped. The visible list patch's 37 nops and this list's setup become one piece of
# code that points the list at the block's last part (after MOVED_LISTS), or at the stack without the block.
MODEL_QUERY_CODE = 0x20047E976
MODEL_QUERY_SETUP_BYTES = bytes.fromhex(
    "488d85183a0300488985003a0300488d85183a0300488985083a0300488d85183a0500488985103a0300"
)
MODEL_QUERY_PART = 2 * VISIBLE_LIST_BYTES + MOVED_LIST_BYTES * len(MOVED_LISTS)
MODEL_QUERY_LIST_BYTES = 65536 * 8
MOVE_LISTS_ROUTINE = 0x200028145 + 80
MOVE_LISTS_ROUTINE_ROOM = 187 - 80
# The second such list (16384 pointers on the stack, reused for three passes) overflowed next. Its setup also leaves
# begin / capacity in rax / rcx for the first pass: the routine points it at the upper half of the same block and
# returns them there, and the end load reads the list's end instead of the stack storage (the same 7 bytes).
SECOND_LIST_SETUP = 0x200481826
SECOND_LIST_SETUP_BYTES = bytes.fromhex(
    "488d85f8390100488985e0390100488d8df8390300488d85f839010048898df0390100488985e8390100"
)
SECOND_LIST_ROUTINE = 0x20004BFA0  # right after the visible list routine, to the run's end
SECOND_LIST_ROUTINE_ROOM = 96
SECOND_LIST_END_LOAD = 0x200481864
SECOND_LIST_END_LOAD_BYTES = bytes.fromhex("488d95f8390100")  # lea rdx,[rbp+0x139f8]
SECOND_LIST_END_LOAD_PATCH = bytes.fromhex("488b95e8390100")  # mov rdx,[rbp+0x139e8]
# The render stages collect surfaces into lists of their own (16384 each); rather than widen every one, a full list
# skips the surface (no draw this frame) instead of the fatal assertion. The assertion is inlined at several places;
# each full branch becomes a jump to where that code goes on after its store.
# Each entry: (the full branch's first instruction, its bytes, instructions before the jump, where it goes).
SURFACE_PUSH_SKIPS = [
    (0x2004708C2, "c7442448c0010000", "", 0x20047091D),  # the collector: its next surface
    (0x2004A9E15, "c7442448a4010000", "", 0x2004AA19E),  # after its store
    (0x2004B5874, "c7442448a4010000", "", 0x2004B58C1),  # its next surface
    (0x200514003, "c7442448c0010000", "", 0x200514049),  # its next surface
    (0x200523C0E, "c7442448c0010000", "", 0x200523C6D),  # push_back: its return
    # The models per frame list: its two loops step on without the store (and without moving the list's end past
    # its capacity).
    (0x2004B55CD, "c7442448a4010000", "4883c70848ffc6", 0x2004B5624),  # add rdi,8; inc rsi -> the loop's test
    (0x2004B6B39, "c7442448a4010000", "498bf7", 0x2004B6B7B),  # mov rsi,r15 -> after its store
]
# Each skip counts itself (which list overflows, by how many surfaces a frame): the branch jumps to a stub in int3
# padding (pushfq; lock inc dword [counter]; popfq; the skip's own instructions; jmp on); the counters are dwords
# in .data's zeroed slack after VISIBLE_LIST_SLOT, one per entry above, in order.
SKIP_COUNTERS = VISIBLE_LIST_SLOT + 16
SKIP_STUB_ROOMS = [(0x200048790, 48), (0x20004A450, 48), (0x20003AFD0, 48)]  # 16-aligned parts of int3 runs
# get_frame reserves 24 bytes of main thread stack per grass patch of the whole map: a big map's vegetation
# overflowed the 2 MB stack. SizeOfStackReserve becomes 16 MB (address space, committed only as used); the hook
# cannot do this because the main thread exists before it loads.
MAIN_STACK_RESERVE = 16 << 20


def file_offset(code, address):
    """Returns the file offset of a virtual address in the exe."""
    header = struct.unpack_from("<I", code, 0x3C)[0]
    sections = struct.unpack_from("<H", code, header + 6)[0]
    optional = struct.unpack_from("<H", code, header + 20)[0]
    relative = address - 0x200000000
    for number in range(sections):
        _, _, start, raw_size, raw_start = struct.unpack_from("<8sIIII", code, header + 24 + optional + 40 * number)
        if start <= relative < start + raw_size:
            return raw_start + relative - start
    sys.exit(f"survarium.exe: {address:#x} is in no section")


def surface_list_routine():
    """Returns the machine code that builds the surface list's manager and moves the list to a bigger block."""
    # push rbx; sub rsp,32; call the constructor; mov rbx,rax; VirtualAlloc(0, size, MEM_COMMIT | MEM_RESERVE,
    # PAGE_READWRITE); with memory: begin = end = block, capacity = block + size; mov rax,rbx; add rsp,32; pop rbx; ret
    routine = bytearray.fromhex("534883ec20")
    routine += b"\xe8" + struct.pack("<i", SURFACE_LIST_CONSTRUCTOR - (SURFACE_LIST_ROUTINE + len(routine) + 5))
    routine += bytes.fromhex("4889c331c9ba") + struct.pack("<I", SURFACE_LIST_BYTES)
    routine += bytes.fromhex("41b80030000041b904000000")
    routine += bytes.fromhex("ff15") + struct.pack(
        "<i", VIRTUAL_ALLOC_IMPORT - (SURFACE_LIST_ROUTINE + len(routine) + 6)
    )
    store = bytes.fromhex("488983a8000000488983b00000004805") + struct.pack("<I", SURFACE_LIST_BYTES)
    store += bytes.fromhex("488983b8000000")
    routine += bytes.fromhex("4885c074") + bytes([len(store)]) + store
    routine += bytes.fromhex("4889d84883c4205bc3")
    return bytes(routine)


def patch_surface_list(code):
    """Writes the surface list routine into the padding and points the constructor call at it."""
    call_at = file_offset(code, SURFACE_LIST_CALL)
    routine_at = file_offset(code, SURFACE_LIST_ROUTINE)
    routine = surface_list_routine()
    room = code[routine_at : routine_at + SURFACE_LIST_ROUTINE_ROOM]
    if code[call_at : call_at + 5] != SURFACE_LIST_CALL_BYTES or room != b"\xcc" * SURFACE_LIST_ROUTINE_ROOM:
        sys.exit("survarium.exe: the render surface list's call or the padding is not as expected (another build?)")
    code[routine_at : routine_at + len(routine)] = routine
    code[call_at : call_at + 5] = b"\xe8" + struct.pack("<i", SURFACE_LIST_ROUTINE - (SURFACE_LIST_CALL + 5))


def visible_list_routine():
    """Returns the machine code that points the visible surface list at a block allocated once."""
    # mov rax,[slot]; test; jnz have; save rcx rdx r8-r11; VirtualAlloc(0, size, MEM_COMMIT | MEM_RESERVE,
    # PAGE_READWRITE); restore; mov [slot],rax; test; jz shipped; have: begin = end = block, capacity = block + size;
    # ret; shipped: the original 42 bytes; ret

    def rip(offset, length, target):
        """Returns the rel32 to target of an instruction of `length` bytes at a routine offset."""
        return struct.pack("<i", target - (VISIBLE_LIST_ROUTINE + offset + length))

    head = bytearray(bytes.fromhex("488b05") + rip(0, 7, VISIBLE_LIST_SLOT) + bytes.fromhex("4885c075") + b"\0")
    # Both lists' blocks at once: the first half for this list, the second for second_list_routine.
    allocate = bytearray(
        bytes.fromhex("515241504151415241534883ec2831c9ba")
        + struct.pack("<I", MODEL_QUERY_PART + MODEL_QUERY_LIST_BYTES)
    )
    allocate += bytes.fromhex("41b80030000041b904000000")
    allocate += bytes.fromhex("ff15") + rip(len(head) + len(allocate), 6, VIRTUAL_ALLOC_IMPORT)
    # The frame's model and resource lists (MOVED_LISTS) move to the block's later parts: test rax,rax; jz; call.
    allocate += bytes.fromhex("4885c07405e8") + struct.pack(
        "<i", MOVE_LISTS_ROUTINE - (VISIBLE_LIST_ROUTINE + len(head) + len(allocate) + 10)
    )
    allocate += bytes.fromhex("4883c428415b415a415941585a59")  # add rsp,28h; pop r11 r10 r9 r8 rdx rcx
    allocate += bytes.fromhex("488905") + rip(len(head) + len(allocate), 7, VISIBLE_LIST_SLOT)
    allocate += bytes.fromhex("4885c074") + b"\0"
    have = bytes.fromhex("488985203a0500488985283a05004805") + struct.pack("<I", VISIBLE_LIST_BYTES)
    have += bytes.fromhex("488985303a0500c3")
    head[-1] = len(allocate)  # jnz over the allocation to `have`
    allocate[-1] = len(have)  # jz over `have` to the shipped setup
    return bytes(head + allocate + have + VISIBLE_LIST_SETUP_BYTES + b"\xc3")


def move_lists_routine():
    """Returns the machine code that points each still empty list of MOVED_LISTS at its part of the block."""
    # rax = the block. Per list: mov rdx,[begin]; cmp rdx,[end]; jne next; lea rcx,[rax+part]; begin = end = rcx;
    # add rcx,size; capacity = rcx. ret (rcx / rdx: the caller saved them)
    routine = bytearray()

    def rip(length, target):
        """Returns the rel32 to target of an instruction of `length` bytes added next to the routine."""
        return struct.pack("<i", target - (MOVE_LISTS_ROUTINE + len(routine) + length))

    for number, address in enumerate(MOVED_LISTS):
        part = 2 * VISIBLE_LIST_BYTES + number * MOVED_LIST_BYTES
        routine += bytes.fromhex("488b15") + rip(7, address)
        routine += bytes.fromhex("483b15") + rip(7, address + 8)
        skip_at = len(routine)  # jne over this list's code; its distance is filled in below
        routine += bytes.fromhex("7500")
        routine += bytes.fromhex("488d88") + struct.pack("<I", part)
        routine += bytes.fromhex("48890d") + rip(7, address)
        routine += bytes.fromhex("48890d") + rip(7, address + 8)
        routine += bytes.fromhex("4881c1") + struct.pack("<I", MOVED_LIST_BYTES)
        routine += bytes.fromhex("48890d") + rip(7, address + 16)
        routine[skip_at + 1] = len(routine) - skip_at - 2
    return bytes(routine + bytes.fromhex("c3"))


def patch_visible_list(code):
    """Installs the visible list routine, the list mover and the second list patch."""
    setup_at = file_offset(code, VISIBLE_LIST_SETUP)
    routine_at = file_offset(code, VISIBLE_LIST_ROUTINE)
    routine = visible_list_routine()
    room = code[routine_at : routine_at + VISIBLE_LIST_ROUTINE_ROOM]
    if (
        code[setup_at : setup_at + len(VISIBLE_LIST_SETUP_BYTES)] != VISIBLE_LIST_SETUP_BYTES
        or room != b"\xcc" * VISIBLE_LIST_ROUTINE_ROOM
    ):
        sys.exit("survarium.exe: the visible surface list's setup or the padding is not as expected (another build?)")
    if len(routine) > VISIBLE_LIST_ROUTINE_ROOM:
        sys.exit("survarium.exe: the visible surface list routine does not fit its padding")
    code[routine_at : routine_at + len(routine)] = routine
    # The list mover goes into the padding after the surface list routine.
    helper_at = file_offset(code, MOVE_LISTS_ROUTINE)
    helper = move_lists_routine()
    if (
        code[helper_at : helper_at + MOVE_LISTS_ROUTINE_ROOM] != bytes.fromhex("cc") * MOVE_LISTS_ROUTINE_ROOM
        or len(helper) > MOVE_LISTS_ROUTINE_ROOM
    ):
        sys.exit("survarium.exe: the list mover's padding is not free (another build?)")
    code[helper_at : helper_at + len(helper)] = helper
    # The shipped setup becomes a call to the routine plus nops.
    call = b"\xe8" + struct.pack("<i", VISIBLE_LIST_ROUTINE - (VISIBLE_LIST_SETUP + 5))
    code[setup_at : setup_at + len(VISIBLE_LIST_SETUP_BYTES)] = call + b"\x90" * (len(VISIBLE_LIST_SETUP_BYTES) - 5)
    patch_second_list(code)


def second_list_routine():
    """Returns the machine code that points the second list at the upper half of the visible list's block."""
    # mov rax,[slot]; test; jz shipped; add rax,half; begin = end = rax; lea rcx,[rax+half]; capacity = rcx; ret;
    # shipped: the original 42 bytes (they leave rax / rcx as the code after them expects); ret
    routine = bytearray(bytes.fromhex("488b05") + struct.pack("<i", VISIBLE_LIST_SLOT - (SECOND_LIST_ROUTINE + 7)))
    have = bytes.fromhex("4805") + struct.pack("<I", VISIBLE_LIST_BYTES)
    have += bytes.fromhex("488985e0390100488985e8390100488d88") + struct.pack("<I", VISIBLE_LIST_BYTES)
    have += bytes.fromhex("48898df0390100c3")
    routine += bytes.fromhex("4885c074") + bytes([len(have)]) + have
    return bytes(routine + SECOND_LIST_SETUP_BYTES + b"\xc3")


def model_query_code():
    """Returns the code that points the frustum query's model list at its part of the block, or at the stack."""
    # mov rax,[slot]; test; jz stack; add rax,part; begin = end = rax; add rax,size; jmp last; stack: lea rax,
    # [rbp+0x33a18]; begin = end = rax; add rax,131072; last: capacity = rax
    begin, end, capacity = (
        bytes.fromhex("488985003a0300"),
        bytes.fromhex("488985083a0300"),
        bytes.fromhex("488985103a0300"),
    )
    block = bytes.fromhex("4805") + struct.pack("<I", MODEL_QUERY_PART) + begin + end
    block += bytes.fromhex("4805") + struct.pack("<I", MODEL_QUERY_LIST_BYTES)
    stack = bytes.fromhex("488d85183a0300") + begin + end + bytes.fromhex("480500000200")
    block += bytes.fromhex("eb") + bytes([len(stack)])
    head = (
        bytes.fromhex("488b05")
        + struct.pack("<i", VISIBLE_LIST_SLOT - (MODEL_QUERY_CODE + 7))
        + bytes.fromhex("4885c074")
        + bytes([len(block)])
    )
    return head + block + stack + capacity


def patch_model_query_list(code):
    """Replaces the frustum query list's setup with model_query_code(); runs after patch_visible_list."""
    # It fills the visible list patch's 37 nops and the list's setup, up to the query's call.
    query_at = file_offset(code, MODEL_QUERY_CODE)
    room = 37 + len(MODEL_QUERY_SETUP_BYTES)
    if code[query_at : query_at + room] != b"\x90" * 37 + MODEL_QUERY_SETUP_BYTES:
        sys.exit("survarium.exe: the frustum query's model list is not as expected (another build?)")
    routine = model_query_code()
    code[query_at : query_at + room] = routine + b"\x90" * (room - len(routine))


def patch_second_list(code):
    """Installs the second list routine and turns each full-list assertion into a counted skip."""
    setup_at = file_offset(code, SECOND_LIST_SETUP)
    load_at = file_offset(code, SECOND_LIST_END_LOAD)
    routine_at = file_offset(code, SECOND_LIST_ROUTINE)
    routine = second_list_routine()
    room = code[routine_at : routine_at + SECOND_LIST_ROUTINE_ROOM]
    if (
        code[setup_at : setup_at + len(SECOND_LIST_SETUP_BYTES)] != SECOND_LIST_SETUP_BYTES
        or code[load_at : load_at + len(SECOND_LIST_END_LOAD_BYTES)] != SECOND_LIST_END_LOAD_BYTES
        or room != b"\xcc" * SECOND_LIST_ROUTINE_ROOM
        or len(routine) > SECOND_LIST_ROUTINE_ROOM
    ):
        sys.exit("survarium.exe: the second visible surface list is not as expected (another build?)")
    code[routine_at : routine_at + len(routine)] = routine
    call = b"\xe8" + struct.pack("<i", SECOND_LIST_ROUTINE - (SECOND_LIST_SETUP + 5))
    code[setup_at : setup_at + len(SECOND_LIST_SETUP_BYTES)] = call + b"\x90" * (len(SECOND_LIST_SETUP_BYTES) - 5)
    code[load_at : load_at + len(SECOND_LIST_END_LOAD_PATCH)] = SECOND_LIST_END_LOAD_PATCH
    # Surface push skips: each full branch jumps to a counting stub; stubs fill the padding rooms in turn.
    rooms = iter(SKIP_STUB_ROOMS)
    stub, room_end = 0, 0
    for number, (address, expected, before, target) in enumerate(SURFACE_PUSH_SKIPS):
        branch_at = file_offset(code, address)
        expected, before = bytes.fromhex(expected), bytes.fromhex(before)
        if code[branch_at : branch_at + len(expected)] != expected:
            sys.exit(
                f"survarium.exe: the surface list's full branch at {address:#x} is not as expected (another build?)"
            )
        size = 1 + 7 + 1 + len(before) + 5  # pushfq, lock inc, popfq, the skip's instructions, jmp
        if stub + size > room_end:
            stub, room = next(rooms)
            room_end = stub + room
            if code[file_offset(code, stub) : file_offset(code, stub) + room] != b"\xcc" * room:
                sys.exit(f"survarium.exe: no int3 padding at {stub:#x} (another build?)")
        counter = SKIP_COUNTERS + 4 * number
        body = b"\x9c\xf0\xff\x05" + struct.pack("<i", counter - (stub + 8)) + b"\x9d" + before
        body += b"\xe9" + struct.pack("<i", target - (stub + len(body) + 5))
        stub_at = file_offset(code, stub)
        code[stub_at : stub_at + size] = body
        code[branch_at : branch_at + 5] = b"\xe9" + struct.pack("<i", stub - (address + 5))
        stub += size


def find_client(game_folder):
    """Returns the binaries subfolder (x86 = 0.47, x64 = 0.69) that holds survarium.exe, or None."""
    for binaries_folder in CLIENTS:
        if os.path.exists(os.path.join(game_folder, "binaries", binaries_folder, "survarium.exe")):
            return binaries_folder
    return None


def patched_client(game_folder, binaries_folder):
    """Returns the bytes of the game's survarium.exe with the test copy's patches."""
    # Turn off the archive signature check, so the game accepts the added archives.
    _, signature_check, return_zero = CLIENTS[binaries_folder]
    code = bytearray(read_file(os.path.join(game_folder, "binaries", binaries_folder, "survarium.exe")))
    if code.count(signature_check) != 1:
        sys.exit("survarium.exe: the signature check was not found exactly once (another build of the game?)")
    position = code.index(signature_check)
    code[position : position + len(return_zero)] = return_zero
    # 0.69: the limits for big maps (see the constants above).
    if binaries_folder == "x64":
        if code.count(RENDER_OCTREE_NODES_NEW_CLIENT) != 1:
            sys.exit("survarium.exe: the render octree size was not found exactly once (another build of the game?)")
        position = code.index(RENDER_OCTREE_NODES_NEW_CLIENT)
        code[position : position + len(RENDER_OCTREE_PATCH_NEW_CLIENT)] = RENDER_OCTREE_PATCH_NEW_CLIENT
        patch_surface_list(code)
        patch_visible_list(code)
        patch_model_query_list(code)
        reserve_at = struct.unpack_from("<I", code, 0x3C)[0] + 24 + 72  # optional header: SizeOfStackReserve
        if struct.unpack_from("<Q", code, reserve_at)[0] != 2 << 20:
            sys.exit("survarium.exe: the main thread's stack reserve is not 2 MB (another build?)")
        struct.pack_into("<Q", code, reserve_at, MAIN_STACK_RESERVE)
    return bytes(code)
