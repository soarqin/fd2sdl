"""FD2 局部原指令对照的当前镜像校验和独立内存。"""
from hashlib import sha256
import struct

from validate_le_fixups import validate

STACK, STOP = 0x88000, 0x81000


def checked_image(executable, path):
    count, errors, _ = validate(executable)
    if errors or count != 7959:
        raise ValueError(f"invalid FD2 fixups ({count}): {errors}")
    if path is None:
        # 结算、战败和宝箱回放无需外部镜像。在内存重建后仍须匹配独立解码的摘要。
        from rebuild_fd2_analysis import apply_fixups, build_relbase_image, parse_fixups, parse_le, parse_objects
        data = executable.read_bytes()
        le = parse_le(data)
        objects = parse_objects(data, le)
        raw = build_relbase_image(data, le, objects)
        image = bytes(apply_fixups(raw, parse_fixups(data, le, objects)))
    else:
        image = path.read_bytes()
    if sha256(image).hexdigest() != validate.last_details["relocated_sha256"]:
        raise ValueError("relocated LE image does not match the current FD2.EXE")
    return image, count


def machine(image):
    from unicorn import Uc, UC_ARCH_X86, UC_MODE_32

    cpu = Uc(UC_ARCH_X86, UC_MODE_32)
    cpu.mem_map(0x10000, 0x60000)
    cpu.mem_map(0x80000, 0x20000)
    cpu.mem_write(0x10000, image[0x10000:])
    return cpu


def with_stack_check_stub(image):
    """保留调用者的栈帧，只替代 watcom_stack_check @0x3702f。"""
    from unicorn import UC_HOOK_CODE
    from unicorn.x86_const import UC_X86_REG_EIP, UC_X86_REG_ESP
    cpu = machine(image)

    def stack_check(c, address, size, data):
        sp = c.reg_read(UC_X86_REG_ESP)
        ret, = struct.unpack("<I", c.mem_read(sp, 4))
        c.reg_write(UC_X86_REG_EIP, ret)
        c.reg_write(UC_X86_REG_ESP, sp+8)

    cpu.hook_add(UC_HOOK_CODE, stack_check, begin=0x3702f, end=0x3702f)
    return cpu
