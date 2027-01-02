"""Region weather tables: which weather kinds each climate gets and how often."""
import re, struct

REGION_DATA_WEATHER = 3
RDWT_ENTRY = struct.Struct("<III")

KINDS = ("Clear", "Cloudy", "Fog", "Rain", "Storm", "Snow", "Blizzard", "Ash", "AshStorm")
KIND_PATTERNS = [
    ("AshStorm", r"AshStorm|VolcanicAshStorm"),
    ("Ash", r"Ash"),
    ("Blizzard", r"StormSnow|Blizzard"),
    ("Snow", r"OvercastSnow|Snow"),
    ("Storm", r"StormRain|Thunder"),
    ("Rain", r"OvercastRain|Rain"),
    ("Fog", r"Fog"),
    ("Cloudy", r"Cloudy|Overcast"),
    ("Clear", r"Clear"),
]
EXCLUDE = re.compile(r"Test|Quest|MQ|DLC1.*Soul|Sovngarde|Blackreach|Apocrypha|Hunter|Dream|Special|Interior|Sky?Haven|^FX|BluePalace|War$", re.I)
# Location and effect regions keep their hand-made weather: light effects, quest weather and dungeon moods.
REGION_EXCLUDE = re.compile(r"^FXLight|Blackreach|Apocrypha|BluePalace|Labyrinthian|Deepwood|Fallowstone|Darklight|Japhet", re.I)
NO_PRECIP_KINDS = ("Clear", "Cloudy", "Fog")
MIN_KNOWN_SHARE = 0.5
AURORA_SHARE = 0.2

CLIMATES = {
    "Tundra":         {"Clear": 45, "Cloudy": 25, "Fog": 5,  "Rain": 15, "Storm": 10},
    "PineForest":     {"Clear": 30, "Cloudy": 25, "Fog": 15, "Rain": 20, "Storm": 10},
    "FallForest":     {"Clear": 45, "Cloudy": 25, "Fog": 10, "Rain": 15, "Storm": 5},
    "Reach":          {"Clear": 35, "Cloudy": 25, "Fog": 15, "Rain": 15, "Storm": 10},
    "Marsh":          {"Clear": 15, "Cloudy": 25, "Fog": 30, "Rain": 15, "Snow": 10, "Storm": 5},
    "Coast":          {"Clear": 20, "Cloudy": 25, "Fog": 15, "Snow": 25, "Blizzard": 15},
    "Snow":           {"Clear": 20, "Cloudy": 20, "Fog": 10, "Snow": 30, "Blizzard": 20},
    "VolcanicTundra": {"Clear": 45, "Cloudy": 25, "Fog": 10, "Rain": 15, "Storm": 5},
    "Mountains":      {"Clear": 20, "Cloudy": 20, "Fog": 15, "Snow": 25, "Blizzard": 20},
    "SolstheimAsh":   {"Clear": 25, "Cloudy": 25, "Ash": 35, "AshStorm": 15},
}
REGION_KEYWORDS = [
    ("SolstheimAsh", r"Ash|RavenRock"),
    ("Snow", r"Snow|Skaal|Pale|Glacier|Frozen"),
    ("VolcanicTundra", r"Volcanic"),
    ("Marsh", r"Marsh|Morthal|Hjaalmarch"),
    ("Coast", r"Coast|Sea|Dawnstar|Winterhold"),
    ("Mountains", r"Mountain|Throat|HighHrothgar"),
    ("Reach", r"Reach|Markarth"),
    ("FallForest", r"Fall|Rift|Riften"),
    ("PineForest", r"Pine|Falkreath|Forest|Solitude|Haafingar"),
    ("Tundra", r"Tundra|Whiterun"),
]
SUFFIX_CLIMATE = {"TU": "Tundra", "FF": "FallForest", "PF": "PineForest", "RE": "Reach", "MA": "Marsh",
                  "CO": "Coast", "SN": "Snow", "VT": "VolcanicTundra", "MO": "Mountains"}


def weather_kind(edid):
    if EXCLUDE.search(edid):
        return None
    return next((kind for kind, pat in KIND_PATTERNS if re.search(pat, edid)), None)


def weather_suffix(edid):
    m = re.search(r"(TU|FF|PF|RE|MA|CO|SN|VT|MO)(_A)?$", edid)
    return m.group(1) if m else ""


def read_weather_list(region):
    """Returns (index of the weather RDAT, list of (weather, chance, global)) or (None, [])."""
    current = None
    for i, s in enumerate(region.subs):
        if s.tag == "RDAT":
            current = struct.unpack_from("<I", s.data, 0)[0]
        elif s.tag == "RDWT" and current == REGION_DATA_WEATHER:
            entries = [RDWT_ENTRY.unpack_from(s.data, o) for o in range(0, len(s.data) - RDWT_ENTRY.size + 1, RDWT_ENTRY.size)]
            return i, entries
    return None, []


def classify_region(region, weathers):
    """Climate from the weather family the region already uses, falling back to its editor ID."""
    if REGION_EXCLUDE.search(region.edid):
        return None
    _, entries = read_weather_list(region)
    total = sum(chance for _, chance, _ in entries)
    known = sum(chance for form_id, chance, _ in entries
                if weathers.get(form_id) and weather_kind(weathers[form_id].edid))
    if not total or known < total * MIN_KNOWN_SHARE:
        return None
    votes = {}
    for form_id, chance, _ in entries:
        w = weathers.get(form_id)
        if not w:
            continue
        kind = weather_kind(w.edid)
        climate = "SolstheimAsh" if kind in ("Ash", "AshStorm") else SUFFIX_CLIMATE.get(weather_suffix(w.edid))
        if climate:
            votes[climate] = votes.get(climate, 0) + chance
    # Regions built mostly from the generic weathers are named by their editor ID instead.
    if votes and sum(votes.values()) >= total * MIN_KNOWN_SHARE:
        climate = max(votes, key=votes.get)
        # Vanilla mountains borrow the snow family; keep their own table.
        return "Mountains" if climate == "Snow" and re.search(r"Mountain", region.edid, re.I) else climate
    for climate, pat in REGION_KEYWORDS:
        if re.search(pat, region.edid, re.I):
            return climate
    return None


def pick_weathers(entries, weathers, climate, kinds=None):
    """Chooses one weather per kind, preferring the family the region already uses; chances sum to 100."""
    family, aurora = {}, {}
    for form_id, _, _ in entries:
        w = weathers.get(form_id)
        kind = weather_kind(w.edid) if w else None
        if not kind:
            continue
        # "_A" weathers are the aurora nights of the same kind; keep a share of them so auroras still appear.
        target = aurora if w.edid.endswith("_A") else family
        target.setdefault(kind, form_id)
    generic = {}
    for form_id, w in sorted(weathers.items()):
        kind = weather_kind(w.edid)
        if kind and kind not in generic and not weather_suffix(w.edid) and re.match(r"Skyrim|DLC02", w.edid):
            generic[kind] = form_id
    table = {k: c for k, c in CLIMATES[climate].items() if kinds is None or k in kinds}
    picks = []
    for k, c in table.items():
        base = family.get(k) or generic.get(k)
        if not base:
            continue
        if k in aurora:
            picks += [(base, c - round(c * AURORA_SHARE)), (aurora[k], round(c * AURORA_SHARE))]
        else:
            picks.append((base, c))
    picks = [(f, c) for f, c in picks if c > 0]
    total = sum(c for _, c in picks)
    if not total:
        return []
    scaled = [(f, max(1, round(c * 100 / total))) for f, c in picks]
    drift = 100 - sum(c for _, c in scaled)
    f0, c0 = max(scaled, key=lambda p: p[1])
    return [(f, c + drift if (f, c) == (f0, c0) else c) for f, c in scaled]


def rebuild_region(region, weathers):
    """Rewrites the region's weather list for its climate. Returns the climate, or None if left as is."""
    index, entries = read_weather_list(region)
    if index is None or not entries:
        return None
    climate = classify_region(region, weathers)
    if not climate:
        return None
    picks = pick_weathers(entries, weathers, climate, NO_PRECIP_KINDS if "NoPrecip" in region.edid else None)
    if not picks:
        return None
    region.subs[index].data = b"".join(RDWT_ENTRY.pack(form_id, chance, 0) for form_id, chance in picks)
    return climate
