"""Aetherius look for vanilla weathers, built for Physical Sky.

Physical Sky draws the sky, sun disc, aerial perspective and directional sunlight itself, so the weather's sky,
sun and fog colours are left as they are. The weather still owns ambient light, which gets a neutral pass, and
the sun glare amount that Sky Sync reads, which gets a floor on fair days."""
import struct

COLOR_COMPONENTS = 17
AMBIENT = 3
FLAG_PLEASANT = 0x01
DATA_SUN_GLARE, DATA_FLAGS = 4, 11
DALC_SIZE = 32
DALC_COLORS = 7

AMBIENT_DESATURATION = 0.15
FAIR_SUN_GLARE_MIN = 160


def _clamp(v):
    return max(0, min(255, int(round(v))))


def _neutral(rgb):
    r, g, b = rgb
    y = 0.2126 * r + 0.7152 * g + 0.0722 * b
    return bytes(_clamp(c + (y - c) * AMBIENT_DESATURATION) for c in (r, g, b))


def _tune_colors(nam0):
    times = len(nam0) // (COLOR_COMPONENTS * 4)
    if times < 4:
        return nam0
    out = bytearray(nam0)
    for t in range(times):
        o = (AMBIENT * times + t) * 4
        out[o:o + 3] = _neutral(out[o:o + 3])
    return bytes(out)


def _tune_dalc(dalc):
    if len(dalc) < DALC_SIZE:
        return dalc
    out = bytearray(dalc)
    for i in range(DALC_COLORS):
        o = i * 4
        out[o:o + 3] = _neutral(out[o:o + 3])
    return bytes(out)


def is_fair(record):
    data = record.get("DATA")
    return bool(data and len(data) > DATA_FLAGS and data[DATA_FLAGS] & FLAG_PLEASANT)


def tune_weather(record):
    """Applies the Aetherius look to one WTHR record in place and returns it."""
    nam0 = record.get("NAM0")
    if nam0:
        record.set("NAM0", _tune_colors(nam0))
    for s in record.subs:
        if s.tag == "DALC":
            s.data = _tune_dalc(s.data)
    data = record.get("DATA")
    if is_fair(record) and data and len(data) > DATA_SUN_GLARE:
        data = bytearray(data)
        data[DATA_SUN_GLARE] = max(data[DATA_SUN_GLARE], FAIR_SUN_GLARE_MIN)
        record.set("DATA", bytes(data))
    return record
