#!/usr/bin/env python3
"""Writes LTBL.esp: an ESL-flagged plugin holding one start-game-enabled quest that carries MCM Helper's
MCM_ConfigBase script and a player alias with SkyUI's SKI_PlayerLoadGameAlias, so the LTBL MCM registers."""
import struct, sys
from pathlib import Path

FORM_VERSION = 44
QUEST_ID = 0x01000800   # first light-plugin ID, behind one master (Skyrim.esm)
PLAYER_REF = 0x00000014

def sub(tag, data):
    return tag.encode() + struct.pack("<H", len(data)) + data

def zstr(s):
    return s.encode("cp1252") + b"\0"

def wstr(s):
    b = s.encode("cp1252")
    return struct.pack("<H", len(b)) + b

def script(name):
    return wstr(name) + struct.pack("<BH", 0, 0)  # status 0, no properties

def record(tag, form_id, payload, flags=0):
    return tag.encode() + struct.pack("<IIIHHHH", len(payload), flags, form_id, 0, 0, FORM_VERSION, 0) + payload

def group(label, payload):
    return b"GRUP" + struct.pack("<I", 24 + len(payload)) + label.encode() + struct.pack("<iHHI", 0, 0, 0, 0) + payload

def quest():
    vmad = struct.pack("<hhH", 5, 2, 1) + script("MCM_ConfigBase")
    vmad += struct.pack("<BH", 2, 0) + wstr("")  # quest fragments: none
    vmad += struct.pack("<H", 1)                  # one alias
    vmad += struct.pack("<HhI", 0, 0, QUEST_ID)   # object v2: unused, alias 0, owning quest
    vmad += struct.pack("<hhH", 5, 2, 1) + script("SKI_PlayerLoadGameAlias")
    body = sub("EDID", zstr("LTBL_MCMQuest"))
    body += sub("VMAD", vmad)
    body += sub("FULL", zstr("Mundus Creations, Aetherius"))
    body += sub("DNAM", struct.pack("<HBBII", 0x0001, 0, 0, 0, 0))  # Start Game Enabled
    body += sub("ANAM", struct.pack("<I", 1))
    body += sub("ALST", struct.pack("<I", 0))
    body += sub("ALID", zstr("PlayerAlias"))
    body += sub("FNAM", struct.pack("<I", 0))
    body += sub("ALFR", struct.pack("<I", PLAYER_REF))
    body += sub("VTCK", struct.pack("<I", 0))
    body += sub("ALED", b"")
    return record("QUST", QUEST_ID, body)

def main(dest):
    hedr = struct.pack("<fII", 1.71, 2, 0x801)
    header = sub("HEDR", hedr) + sub("CNAM", zstr("TylorMiranda")) + sub("SNAM", zstr("Mundus Creations, Aetherius: hosts the MCM."))
    header += sub("MAST", zstr("Skyrim.esm")) + sub("DATA", struct.pack("<Q", 0))
    data = record("TES4", 0, header, flags=0x200) + group("QUST", quest())
    Path(dest).parent.mkdir(parents=True, exist_ok=True)
    Path(dest).write_bytes(data)
    print(f"wrote {dest} ({len(data)} bytes)")

if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else Path(__file__).resolve().parents[2] / "package" / "LTBL.esp")
