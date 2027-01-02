"""Turns tuned WTHR records and rebuilt REGN weather lists into the AetheriusWeathers.json that the Aetherius
Weathers feature applies in game. Only field values are written; form references are plugin + local ID."""
import struct

import regions

TIMES = 4
LAYERS = 32
COLOR_TYPES = ("skyUpper", "fogNear", "unknown", "ambient", "sunlight", "sun", "stars", "skyLower", "horizon",
               "effectLighting", "cloudLodDiffuse", "cloudLodAmbient", "fogFar", "skyStatics", "waterMultiplier",
               "sunGlare", "moonGlare")
FOG_FIELDS = ("dayNear", "dayFar", "nightNear", "nightFar", "dayPower", "nightPower", "dayMax", "nightMax")
DATA_FIELDS = (("windSpeed", 0), ("transDelta", 3), ("sunGlare", 4), ("sunDamage", 5), ("precipitationBeginFadeIn", 6),
               ("precipitationEndFadeOut", 7), ("thunderLightningBeginFadeIn", 8), ("thunderLightningEndFadeOut", 9),
               ("thunderLightningFrequency", 10), ("flags", 11), ("visualEffectBegin", 15), ("visualEffectEnd", 16),
               ("windDirection", 17), ("windDirectionRange", 18))
DATA_LIGHTNING_COLOR = 12


def form_ref(form_id, masters):
    """Plugin + local ID for a form ID in the generator's master space, or None for a null reference."""
    if not form_id:
        return None
    index = form_id >> 24
    if index >= len(masters):
        raise ValueError(f"form {form_id:08X} points past the master list {masters}")
    return {"plugin": masters[index], "form": f"0x{form_id & 0xFFFFFF:06X}"}


def _rgb(blob, offset):
    return list(blob[offset:offset + 3])


def _per_time(blob, count, stride, reader):
    """Splits a subrecord that stores `count` entries for each of 4 or 8 times into the first 4 times."""
    if not blob or count <= 0:
        return None
    times = len(blob) // (count * stride)
    if times < TIMES:
        return None
    return [[reader(blob, (i * times + t) * stride) for t in range(TIMES)] for i in range(count)]


def _form_list(blob, masters):
    if not blob:
        return None
    ids = [struct.unpack_from("<I", blob, o)[0] for o in range(0, len(blob) - 3, 4)][:TIMES]
    return [form_ref(f, masters) for f in ids] if len(ids) == TIMES else None


def _single_form(blob, masters):
    return form_ref(struct.unpack_from("<I", blob)[0], masters) if blob and len(blob) >= 4 else None


def _cloud_layer(tag):
    if len(tag) == 4 and tag.endswith("0TX"):
        layer = ord(tag[0]) - ord("0")
        if 0 <= layer < LAYERS:
            return layer
    return None


def export_weather(record, masters):
    out = {"form": form_ref(record.form_id, masters), "editorID": record.edid}
    colors = _per_time(record.get("NAM0"), len(COLOR_TYPES), 4, _rgb)
    if colors:
        out["colors"] = dict(zip(COLOR_TYPES, colors))
    fog = record.get("FNAM")
    if fog and len(fog) >= 32:
        out["fog"] = dict(zip(FOG_FIELDS, struct.unpack_from("<8f", fog)))
    data = record.get("DATA")
    if data and len(data) >= 19:
        out["data"] = {name: data[offset] for name, offset in DATA_FIELDS}
        out["data"]["lightningColor"] = _rgb(data, DATA_LIGHTNING_COLOR)
    dalc = [s.data for s in record.subs if s.tag == "DALC"][:TIMES]
    if len(dalc) == TIMES and all(len(d) >= 32 for d in dalc):
        out["directionalAmbient"] = [{
            "xMax": _rgb(d, 0), "xMin": _rgb(d, 4), "yMax": _rgb(d, 8), "yMin": _rgb(d, 12),
            "zMax": _rgb(d, 16), "zMin": _rgb(d, 20), "specular": _rgb(d, 24),
            "fresnelPower": struct.unpack_from("<f", d, 28)[0]} for d in dalc]
    textures = [""] * LAYERS
    for s in record.subs:
        layer = _cloud_layer(s.tag)
        if layer is not None:
            textures[layer] = s.data.rstrip(b"\0").decode("cp1252")
    clouds = {"textures": textures}
    if (lnam := record.get("LNAM")) and len(lnam) >= 4:
        clouds["layerCount"] = struct.unpack_from("<I", lnam)[0]
    if (nam1 := record.get("NAM1")) and len(nam1) >= 4:
        clouds["disabledBits"] = struct.unpack_from("<I", nam1)[0]
    for tag, key in (("RNAM", "speedY"), ("QNAM", "speedX")):
        raw = record.get(tag)
        if raw:
            clouds[key] = [struct.unpack_from("<b", raw, i)[0] for i in range(min(len(raw), LAYERS))]
    if (pnam := _per_time(record.get("PNAM"), LAYERS, 4, _rgb)):
        clouds["colors"] = pnam
    if (jnam := _per_time(record.get("JNAM"), LAYERS, 4, lambda b, o: struct.unpack_from("<f", b, o)[0])):
        clouds["alpha"] = jnam
    out["clouds"] = clouds
    refs = {"imageSpaces": _form_list(record.get("IMSP"), masters),
            "volumetricLighting": _form_list(record.get("HNAM"), masters),
            "precipitation": _single_form(record.get("MNAM"), masters),
            "visualEffect": _single_form(record.get("NNAM"), masters),
            "lensFlare": _single_form(record.get("GNAM"), masters)}
    out["references"] = {k: v for k, v in refs.items() if v is not None or k in ("precipitation", "visualEffect")}
    return out


# Continental plains get summer afternoon storms; each role takes the region's own weather of that kind.
AFTERNOON_STORM_CLIMATES = ("Tundra",)
AFTERNOON_STORM_ROLES = (("building", "Cloudy"), ("shower", "Rain"), ("thunderstorm", "Storm"), ("clearing", "Clear"))


def afternoon_storms(record, climate, entries, weathers, masters):
    if climate not in AFTERNOON_STORM_CLIMATES or "NoPrecip" in record.edid:
        return None
    by_kind = {}
    for form_id, _, _ in entries:
        w = weathers.get(form_id)
        if w and not w.edid.endswith("_A"):
            by_kind.setdefault(regions.weather_kind(w.edid), form_id)
    roles = {role: by_kind.get(kind) for role, kind in AFTERNOON_STORM_ROLES}
    if not all(roles.values()):
        return None
    return {role: form_ref(form_id, masters) for role, form_id in roles.items()}


def export_region(record, climate, masters, weathers):
    _, entries = regions.read_weather_list(record)
    out = {"form": form_ref(record.form_id, masters), "editorID": record.edid, "climate": climate,
           "weathers": [{**form_ref(form_id, masters), "chance": chance} for form_id, chance, _ in entries]}
    if storms := afternoon_storms(record, climate, entries, weathers, masters):
        out["afternoonStorms"] = storms
    return out
