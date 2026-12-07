"""Read-only iteration over loose resources and uncompressed VFS entries."""

import struct


ENTRY = struct.Struct("<13sIIBI")


def archived_entries(blob, origin, suffix):
    pending = [(memoryview(blob), origin)]
    while pending:
        archive, label = pending.pop()
        if len(archive) < 11 or archive[:5] != b"VFS\x01\0":
            raise ValueError(f"{label}: unsupported VFS header")
        start, count = struct.unpack_from("<HI", archive, 5)
        end = start + count * ENTRY.size
        if not 11 <= start <= end <= len(archive):
            raise ValueError(f"{label}: VFS directory out of bounds")
        for offset in range(start, end, ENTRY.size):
            raw_name, plain, size, flags, at = ENTRY.unpack_from(archive, offset)
            name = raw_name.split(b"\0", 1)[0].decode("ascii")
            if flags or plain != size or not end <= at <= at + size <= len(archive):
                raise ValueError(f"{label}/{name}: invalid VFS extent")
            child = archive[at:at + size]
            if name.upper().endswith(suffix):
                yield f"{label}/{name}", child
            elif name.upper().endswith(".VFS"):
                pending.append((child, f"{label}/{name}"))


def iter_resources(root, suffix):
    paths = sorted(root.iterdir()) if root.is_dir() else (root,)
    for path in paths:
        if not path.is_file():
            continue
        if path.suffix.upper() == suffix:
            yield path.name, path.read_bytes()
        elif path.suffix.upper() == ".VFS":
            yield from archived_entries(path.read_bytes(), path.name, suffix)
