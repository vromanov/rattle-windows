"""Writes a pack (the format of `src/lib.rt`) of everything below a folder. For tests: Coil makes the real ones.

    python -I write.py FOLDER PACK

Links are followed. The same folder gives the same bytes: no time and no number of a file is in them.
"""

import struct
import sys
from pathlib import Path

HEADER, ENTRY = 32, 32


def write(folder: Path, out: Path) -> int:
    # [name, path, is_folder, first child, number of children]; a folder's children stand side by side, after it
    entries: list[list] = [[b"", folder, True, 0, 0]]
    at = 0
    while at < len(entries):
        _, path, is_folder, _, _ = entries[at]
        if is_folder:
            children = sorted((child.name.encode("utf-8"), child) for child in path.iterdir())
            entries[at][3:] = [len(entries), len(children)]
            entries += [[name, child, child.is_dir(), 0, 0] for name, child in children]
        at += 1

    names_at = HEADER + ENTRY * len(entries)
    end = names_at + sum(len(entry[0]) for entry in entries)
    table = bytearray()
    name_at = names_at
    for entry in entries:
        name, path, is_folder, first, count = entry
        if not is_folder:
            end += -end % 8
            first, count = end, path.stat().st_size
            entry[3:] = [first, count]
            end += count
        table += struct.pack("<IIQQQ", name_at, len(name), int(is_folder), first, count)
        name_at += len(name)

    with out.open("wb") as pack:
        pack.write(b"RTPACK1\0" + struct.pack("<QQQ", len(entries), names_at, end) + table)
        pack.write(b"".join(entry[0] for entry in entries))
        for _, path, is_folder, first, count in entries:
            if not is_folder:
                content = path.read_bytes()
                if len(content) != count:
                    sys.exit(f"{path} changed while it was packed")
                pack.write(bytes(first - pack.tell()) + content)
    return end


def main() -> None:
    folder, out = Path(sys.argv[1]), Path(sys.argv[2])
    print(f"{out}: {write(folder, out)} bytes")


if __name__ == "__main__":
    main()
