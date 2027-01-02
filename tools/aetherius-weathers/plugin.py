"""Minimal TES4 plugin reader and writer for Skyrim SE: records, groups, subrecords, zlib-compressed records."""
import struct, zlib
from dataclasses import dataclass, field

FORM_VERSION = 44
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


def sub_bytes(s):
    if len(s.data) > 0xFFFF:
        return b"XXXX" + struct.pack("<HI", 4, len(s.data)) + s.tag.encode() + struct.pack("<H", 0) + s.data
    return s.tag.encode() + struct.pack("<H", len(s.data)) + s.data


def record_bytes(r):
    payload = b"".join(sub_bytes(s) for s in r.subs)
    return r.tag.encode() + struct.pack("<IIIHHHH", len(payload), r.flags, r.form_id, 0, 0, FORM_VERSION, 0) + payload


def group_bytes(label, records):
    payload = b"".join(record_bytes(r) for r in records)
    return b"GRUP" + struct.pack("<I", 24 + len(payload)) + label.encode() + struct.pack("<iHHI", 0, 0, 0, 0) + payload


def zstr(s):
    return s.encode("cp1252") + b"\0"


def write_plugin(path, masters, groups, author, description):
    header = [Subrecord("HEDR", struct.pack("<fII", 1.71, sum(len(r) for _, r in groups), 0x800)),
              Subrecord("CNAM", zstr(author)), Subrecord("SNAM", zstr(description))]
    for m in masters:
        header += [Subrecord("MAST", zstr(m)), Subrecord("DATA", struct.pack("<Q", 0))]
    tes4 = Record("TES4", 0x200, 0, header)
    blob = record_bytes(tes4) + b"".join(group_bytes(label, recs) for label, recs in groups if recs)
    open(path, "wb").write(blob)
    return len(blob)


def read_masters(path):
    """Returns the plugin's own master list from its TES4 header."""
    with open(path, "rb") as f:
        head = f.read(24)
        size = struct.unpack_from("<I", head, 4)[0]
        subs = parse_subrecords(f.read(size))
    return [s.data.rstrip(b"\0").decode("cp1252") for s in subs if s.tag == "MAST"]
