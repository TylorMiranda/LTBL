#!/usr/bin/env python3
"""Builds the LTBL MCM catalog: every checkbox and slider bound to a feature's `settings`,
with its label, hover text, range and step, read from the features' DrawSettings code."""
import json, re, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SRC = ROOT / "src" / "Features"
EN = json.loads((ROOT / "package/SKSE/Plugins/CommunityShaders/Translations/en.json").read_text(encoding="utf-8"))

CALL = re.compile(r"((?:ImGui|UI)::(Checkbox|SliderFloat|SliderInt|DragFloat|SliderAngle)|Util::(PercentageSlider|InvertedCheckbox))\s*\(")
# SaveSettings pairs like { "Gravity", settings.gravity }: the JSON key a member is saved under.
SAVED_KEY = re.compile(r'\{\s*"(\w+)"\s*,\s*settings\.([\w.]+)\s*\}')
# Field tables: Field{ "Key", &Props::member, [] { return T("k", "Label"); }, min, max, "fmt", page, [] { return T("k_tooltip", "Tip"); } }
FIELD = re.compile(r'Field\{\s*"(\w+)"\s*,\s*&[\w:]+\s*,\s*\[\]\s*\{\s*return\s*T\("[^"]+"\s*,\s*"((?:[^"\\]|\\.)*)"\);\s*\}\s*,\s*([^,]+),\s*([^,]+),\s*"[^"]*"\s*,\s*\d+\s*,\s*\[\]\s*\{\s*return\s*T\("[^"]+"\s*,\s*"((?:[^"\\]|\\.)*)"\);')
NUM = re.compile(r"^[-+]?(\d+\.?\d*|\.\d+)(e[-+]?\d+)?f?$", re.I)

def split_args(s, start):
    depth, i, cur, args = 0, start, "", []
    while i < len(s):
        c = s[i]
        if c == '"':
            j = i + 1
            while j < len(s) and s[j] != '"':
                j += 2 if s[j] == "\\" else 1
            cur += s[i:j + 1]; i = j + 1; continue
        if c in "([{": depth += 1
        if c in ")]}":
            if depth == 0:
                args.append(cur.strip()); return args, i
            depth -= 1
        if c == "," and depth == 0:
            args.append(cur.strip()); cur = ""; i += 1; continue
        cur += c; i += 1
    return None, i

def constants(text):
    out = {}
    for m in re.finditer(r"(?:constexpr|const)\s+(?:static\s+)?(?:inline\s+)?(?:float|int|uint32_t|double|auto)\s+(\w+)\s*(?:=|\{)\s*([-+]?[\d.]+(?:e[-+]?\d+)?)f?", text):
        out[m.group(1)] = float(m.group(2))
    return out

def num(tok, consts):
    tok = tok.strip().rstrip("f") if NUM.match(tok.strip()) else tok.strip()
    if NUM.match(tok + ("" if tok.endswith("f") else "")):
        try: return float(tok.rstrip("fF"))
        except ValueError: return None
    key = tok.split("::")[-1]
    return consts.get(key)

def label_of(arg, prefix):
    m = re.match(r'T\(\s*TKEY\("([^"]+)"\)\s*,\s*"((?:[^"\\]|\\.)*)"\s*\)', arg)
    if m: return (prefix or "") + m.group(1), m.group(2)
    m = re.match(r'T\(\s*"([^"]+)"\s*,\s*"((?:[^"\\]|\\.)*)"\s*\)', arg)
    if m: return m.group(1), m.group(2)
    m = re.match(r'"((?:[^"\\]|\\.)*)"', arg)
    if m: return None, m.group(1)
    return None, None

def feature_of(path):
    # The feature's short name and display name from the header next to the code.
    for h in [path.with_suffix(".h"), path.parent.with_suffix(".h"), path.parent.parent.with_suffix(".h") if path.parent.parent != SRC else None]:
        if h and h.exists():
            t = h.read_text(encoding="utf-8", errors="ignore")
            s = re.search(r'GetShortName\(\)\s*(?:const\s*)?override\s*\{\s*return\s*"([^"]+)"', t)
            n = re.search(r'GetName\(\)\s*(?:const\s*)?override\s*\{\s*return\s*"([^"]+)"', t)
            if s and n: return s.group(1), n.group(1), h
    for h in (sorted(path.parent.glob("*.h")) if path.parent != SRC else []):
        t = h.read_text(encoding="utf-8", errors="ignore")
        s = re.search(r'GetShortName\(\)\s*(?:const\s*)?override\s*\{\s*return\s*"([^"]+)"', t)
        n = re.search(r'GetName\(\)\s*(?:const\s*)?override\s*\{\s*return\s*"([^"]+)"', t)
        if s and n: return s.group(1), n.group(1), h
    return None, None, None

def main():
    entries, missing_tip = [], 0
    saved = {}
    for cpp in SRC.rglob("*.cpp"):
        owner = feature_of(cpp)[0]
        if not owner: continue
        for m in SAVED_KEY.finditer(cpp.read_text(encoding="utf-8", errors="ignore")):
            saved.setdefault(owner, {})[m.group(2)] = m.group(1)
    for h in SRC.rglob("*.h"):
        t = h.read_text(encoding="utf-8", errors="ignore")
        if "Field{" not in t: continue
        short, name, _ = feature_of(h)
        if not short: continue
        for m in FIELD.finditer(t):
            lo, hi = num(m.group(3), {}), num(m.group(4), {})
            if lo is None or hi is None or hi <= lo: continue
            entries.append({"feature": short, "featureName": name, "path": m.group(1), "label": m.group(2), "type": "float",
                            "min": lo, "max": hi, "help": m.group(5).replace("\\n", " ").replace('\\"', '"')})
    for cpp in sorted(SRC.rglob("*.cpp")):
        text = cpp.read_text(encoding="utf-8", errors="ignore")
        if "settings." not in text or "PostProcessing" in cpp.parts: continue
        short, name, header = feature_of(cpp)
        if not short: continue
        consts = constants(text) | constants(header.read_text(encoding="utf-8", errors="ignore"))
        prefixes = [(m.start(), m.group(1)) for m in re.finditer(r'#define\s+I18N_KEY_PREFIX\s+"([^"]+)"', text)]
        for m in CALL.finditer(text):
            args, end = split_args(text, m.end())
            if not args: continue
            prefix = next((p for pos, p in reversed(prefixes) if pos < m.start()), None)
            kind = m.group(2) or m.group(3)
            bound = args[1] if len(args) > 1 else ""
            bm = re.fullmatch(r"&\s*settings\.([A-Za-z_][\w.]*)", bound)
            if not bm: continue
            key, label = label_of(args[0], prefix)
            if not label: continue
            path = saved.get(short, {}).get(bm.group(1), bm.group(1))
            e = {"feature": short, "featureName": name, "path": path, "label": label.split("##")[0]}
            if kind in ("Checkbox", "InvertedCheckbox"):
                e["type"] = "bool"
                if kind == "InvertedCheckbox": e["inverted"] = True
            else:
                lo = num(args[2], consts) if len(args) > 2 else None
                hi = num(args[3], consts) if len(args) > 3 else None
                if kind == "PercentageSlider": lo, hi = (lo if lo is not None else 0.0), (hi if hi is not None else 1.0)
                if kind == "SliderAngle": lo, hi = (lo if lo is not None else -360.0), (hi if hi is not None else 360.0)
                if lo is None or hi is None or hi <= lo: continue
                e["type"] = "int" if kind == "SliderInt" else "float"
                e["min"], e["max"] = lo, hi
                if kind == "SliderAngle": e["angle"] = True
            # Hover text: the widget's own _tooltip key, else the next tooltip written right after it.
            tip = EN.get(key + "_tooltip") if key else None
            if not tip:
                window = text[end:end + 600]
                nxt = CALL.search(window)
                window = window[: nxt.start()] if nxt else window
                hv = max(window.find("HoverTooltipWrapper"), window.find("AddTooltip"))
                tm = re.search(r'T\(\s*(?:TKEY\("([^"]+)"\)|"([^"]+)")\s*,\s*"((?:[^"\\]|\\.)*)"', window[hv:] if hv >= 0 else window)
                if tm and (hv >= 0 or "tooltip" in (tm.group(1) or tm.group(2) or "")):
                    tip = tm.group(3)
            if tip: e["help"] = tip.replace("\\n", " ").replace("\\\"", "\"")
            else: missing_tip += 1
            entries.append(e)
    extra = json.loads((Path(__file__).with_name("help.json")).read_text(encoding="utf-8"))
    for e in entries:
        if "help" not in e and f'{e["feature"]}.{e["path"]}' in extra:
            e["help"] = extra[f'{e["feature"]}.{e["path"]}']
    seen, out = set(), []
    for e in entries:
        k = (e["feature"], e["path"])
        if k in seen: continue
        seen.add(k); out.append(e)
    labels = {}
    for e in out:
        labels.setdefault((e["feature"], e["label"]), []).append(e)
    for group in labels.values():
        if len(group) > 1:
            for e in group:
                words = re.sub(r"(?<=[a-z0-9])(?=[A-Z])", " ", e["path"].split(".")[-1]).replace("_", " ")
                e["label"] = words[:1].upper() + words[1:]
    dest = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "package/SKSE/Plugins/LTBL/MCMCatalog.json"
    dest.parent.mkdir(parents=True, exist_ok=True)
    dest.write_text(json.dumps(out, indent=1), encoding="utf-8")
    feats = len({e["feature"] for e in out})
    print(f"{len(out)} options across {feats} features; {sum('help' not in e for e in out)} without hover text -> {dest}")

if __name__ == "__main__":
    main()
