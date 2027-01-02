"""Aetherius look for vanilla weathers: neutral ambient, warmer sun, clearer distance on fair days, stronger sun glare."""
import struct

COLOR_COMPONENTS = 17
AMBIENT, SUNLIGHT, SUN = 3, 4, 5
SUNRISE, DAY, SUNSET, NIGHT = 0, 1, 2, 3
FLAG_PLEASANT, FLAG_CLOUDY, FLAG_RAINY, FLAG_SNOW = 0x01, 0x02, 0x04, 0x08
DATA_SUN_GLARE, DATA_FLAGS = 4, 11

AMBIENT_DESATURATION = 0.15
SUN_WARMTH = {SUNRISE: (1.08, 0.98, 0.84), DAY: (1.04, 1.0, 0.93), SUNSET: (1.08, 0.97, 0.82)}
FAIR_DAY_FOG_FAR_SCALE = 1.3
FAIR_SUN_GLARE_MIN = 160


def _clamp(v):
    return max(0, min(255, int(round(v))))


def _tune_colors(nam0):
    times = len(nam0) // (COLOR_COMPONENTS * 4)
    if times < 4:
        return nam0
    out = bytearray(nam0)
    for t in range(times):
        o = (AMBIENT * times + t) * 4
        r, g, b = out[o:o + 3]
        y = 0.2126 * r + 0.7152 * g + 0.0722 * b
        out[o:o + 3] = bytes(_clamp(c + (y - c) * AMBIENT_DESATURATION) for c in (r, g, b))
    for comp in (SUNLIGHT, SUN):
        for t, gain in SUN_WARMTH.items():
            if t >= times:
                continue
            o = (comp * times + t) * 4
            out[o:o + 3] = bytes(_clamp(c * k) for c, k in zip(out[o:o + 3], gain))
    return bytes(out)


def is_fair(record):
    data = record.get("DATA")
    return bool(data and len(data) > DATA_FLAGS and data[DATA_FLAGS] & FLAG_PLEASANT)


def tune_weather(record):
    """Applies the Aetherius look to one WTHR record in place and returns it."""
    nam0 = record.get("NAM0")
    if nam0:
        record.set("NAM0", _tune_colors(nam0))
    fair = is_fair(record)
    fnam = record.get("FNAM")
    if fair and fnam and len(fnam) >= 8:
        day_near, day_far = struct.unpack_from("<ff", fnam, 0)
        record.set("FNAM", struct.pack("<ff", day_near, day_far * FAIR_DAY_FOG_FAR_SCALE) + fnam[8:])
    data = record.get("DATA")
    if fair and data and len(data) > DATA_SUN_GLARE:
        data = bytearray(data)
        data[DATA_SUN_GLARE] = max(data[DATA_SUN_GLARE], FAIR_SUN_GLARE_MIN)
        record.set("DATA", bytes(data))
    return record
