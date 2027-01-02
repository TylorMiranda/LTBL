"""Minimal TES4 plugin reader for Skyrim SE: records, groups, subrecords, zlib-compressed records."""
import struct, zlib
from dataclasses import dataclass, field

COMPRESSED = 0x00040000
HEADER = struct.Struct("<4sIIIHHHH")


@dataclass
class Subrecord:
    tag: str
    data: bytes


@dataclass
class Record:
    tag: str
    flags: int
    form_id: int
    subs: list = field(default_factory=list)

    def get(self, tag):
        return next((s.data for s in self.subs if s.tag == tag), None)

    def get_all(self, tag):
        return [s.data for s in self.subs if s.tag == tag]

    def set(self, tag, data):
        for s in self.subs:
            if s.tag == tag:
                s.data = data
                return
        self.subs.append(Subrecord(tag, data))

    @property
    def edid(self):
        raw = self.get("EDID")
        return raw.rstrip(b"\0").decode("cp1252") if raw else ""


def parse_subrecords(data):
    subs, pos, big = [], 0, None
    while pos + 6 <= len(data):
        tag, size = struct.unpack_from("<4sH", data, pos)
        pos += 6
        tag = tag.decode("ascii", "replace")
        if tag == "XXXX":
            big = struct.unpack_from("<I", data, pos)[0]
            pos += size
            continue
        if big is not None:
            size, big = big, None
        subs.append(Subrecord(tag, data[pos:pos + size]))
        pos += size
    return subs


def read_records(path, wanted):
    """Yields records whose tag is in `wanted`, walking every top-level group of the plugin."""
    blob = open(path, "rb").read()
    pos = 0
    while pos < len(blob):
        tag, size = struct.unpack_from("<4sI", blob, pos)
        if tag == b"GRUP":
            label = blob[pos + 8:pos + 12].decode("ascii", "replace")
            end = pos + size
            if label in wanted:
                yield from _walk_group(blob, pos + 24, end, wanted)
            pos = end
        else:
            pos += 24 + size


def _walk_group(blob, pos, end, wanted):
    while pos < end:
        tag, size = struct.unpack_from("<4sI", blob, pos)
        if tag == b"GRUP":
            yield from _walk_group(blob, pos + 24, pos + size, wanted)
            pos += size
            continue
        _, data_size, flags, form_id, *_ = HEADER.unpack_from(blob, pos)
        data = blob[pos + 24:pos + 24 + data_size]
        pos += 24 + data_size
        rtag = tag.decode("ascii")
        if rtag not in wanted:
            continue
        if flags & COMPRESSED:
            data = zlib.decompress(data[4:])
        yield Record(rtag, flags & ~COMPRESSED, form_id, parse_subrecords(data))


def read_masters(path):
    """Returns the plugin's own master list from its TES4 header."""
    with open(path, "rb") as f:
        head = f.read(24)
        size = struct.unpack_from("<I", head, 4)[0]
        subs = parse_subrecords(f.read(size))
    return [s.data.rstrip(b"\0").decode("cp1252") for s in subs if s.tag == "MAST"]
