#!/usr/bin/env python3
"""Builds the LTBL MCM catalog: every checkbox and slider bound to a feature's `settings`,
with its label, hover text, range and step, read from the features' DrawSettings code."""
import json, re, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SRC = ROOT / "src" / "Features"
EN = json.loads((ROOT / "package/SKSE/Plugins/CommunityShaders/Translations/en.json").read_text(encoding="utf-8"))

CALL = re.compile(r"((?:ImGui|UI)::(Checkbox|SliderFloat|SliderInt|DragFloat|DragInt|SliderAngle|SliderScalar|Combo|ColorEdit3|ColorEdit4)|Util::(PercentageSlider|InvertedCheckbox|CheckboxFlag|Combo|ColorEdit3))\s*\(")
# Settings that are live UI or debug state, never saved.
TRANSIENT = re.compile(r"(?i)^(runtime|ui|debug|preview|temp|local|cache|scratch|storm|instance|entry|item|selected)|(state|preview|debug)$")
BOUND = re.compile(r"^(?:\(\s*(?:float|int)\s*\*\s*\)\s*|reinterpret_cast<\s*(?:float|int|uint32_t)\s*\*\s*>\s*\(\s*)?&?\s*([A-Za-z_]\w*)\.([A-Za-z_][\w.]*?)(\.data\(\)|\[0\])?\s*\)?$")
# SaveSettings pairs like { "Gravity", settings.gravity }: the JSON key a member is saved under.
SAVED_KEY = re.compile(r'\{\s*"(\w+)"\s*,\s*(?:settings|[a-z]\w*Settings|profile)\.([\w.]+)\s*\}')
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
    for m in re.finditer(r"(?:constexpr|const)\s+(?:static\s+)?(?:inline\s+)?(?:std::)?(?:float|int|u?int32_t|double|auto|size_t)\s+([^;]+);", text):
        for part in m.group(1).split(","):
            pm = re.match(r"\s*(\w+)\s*(?:=|\{)\s*([-+]?[\d.]+(?:e[-+]?\d+)?)[fFuU]*", part)
            if pm: out[pm.group(1)] = float(pm.group(2))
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

STRING = re.compile(r'T\(\s*(?:TKEY\("[^"]+"\)|"[^"]+")\s*,\s*"((?:[^"\\]|\\.)*)"\s*\)|"((?:[^"\\]|\\.)*)"')

def combo_options(text, args):
    """Labels of a combo whose items are a literal list in the same file; None when they can't be read."""
    if len(args) < 3: return None
    items = args[2].strip()
    if items.startswith('"'):
        parts = [p for p in bytes(items.strip('"'), "utf-8").decode("unicode_escape").split("\0") if p]
        return parts or None
    name = re.sub(r"\.data\(\)$", "", items)
    if not re.fullmatch(r"[A-Za-z_]\w*", name): return None
    d = re.search(r"\b" + name + r"\s*(?:\[\s*\w*\s*\])?\s*=?\s*\{", text)
    if not d: return None
    body, depth, i = "", 1, d.end()
    while i < len(text) and depth:
        c = text[i]; depth += (c == "{") - (c == "}")
        if depth: body += c
        i += 1
    opts = [a or b for a, b in STRING.findall(body)]
    return opts if 1 < len(opts) <= 64 else None

def feature_of(path):
    # The feature's short name and display name from the header next to the code.
    for h in [path.with_suffix(".h"), path.parent.with_suffix(".h"), path.parent.parent.with_suffix(".h") if path.parent.parent != SRC else None]:
        if h and h.exists():
            t = h.read_text(encoding="utf-8", errors="ignore")
            s = re.search(r'GetShortName\(\)\s*(?:const\s*)?override\s*\{\s*return\s*"([^"]+)"', t)
            n = re.search(r'GetName\(\)\s*(?:const\s*)?override\s*\{\s*return\s*"([^"]+)"', t)
            if s and n: return s.group(1), n.group(1), h
    stem = re.sub(r"(SettingsUI|Settings|UI)$", "", path.stem)
    for h in [path.with_name(stem + ".h"), path.parent.parent / path.parent.name / (path.parent.name + ".h"), path.parent.parent / (path.parent.parent.name + ".h")]:
        if h.exists() and h != path.with_suffix(".h"):
            t = h.read_text(encoding="utf-8", errors="ignore")
            s_ = re.search(r'GetShortName\(\)\s*(?:const\s*)?override\s*\{\s*return\s*"([^"]+)"', t)
            n_ = re.search(r'GetName\(\)\s*(?:const\s*)?override\s*\{\s*return\s*"([^"]+)"', t)
            if s_ and n_: return s_.group(1), n_.group(1), h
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
        sub_prefix = ""
        if "PostProcessing" in cpp.parts and cpp.parent.name == "PostProcessing":
            sub = cpp.with_suffix(".h")
            tm = re.search(r'GetType\(\)\s*const\s*override\s*\{\s*return\s*"([^"]+)"', sub.read_text(encoding="utf-8", errors="ignore")) if sub.exists() else None
            if not tm: continue
            sub_prefix = tm.group(1) + ".settings."
            short, name, header = feature_of(SRC / "PostProcessing.cpp")
        elif cpp.parent.name == "WindEffects":
            sub = cpp.with_suffix(".h")
            tm = re.search(r'GetId\(\)\s*const\s*override\s*\{\s*return\s*"([^"]+)"', sub.read_text(encoding="utf-8", errors="ignore")) if sub.exists() else None
            if not tm: continue
            sub_prefix = "windEffects." + tm.group(1) + "."
            short, name, header = feature_of(SRC / "Wind" / "Wind.cpp")
        else:
            short, name, header = feature_of(cpp)
        if not short: continue
        consts = constants(text) | constants(header.read_text(encoding="utf-8", errors="ignore"))
        prefixes = [(m.start(), m.group(1)) for m in re.finditer(r'#define\s+I18N_KEY_PREFIX\s+"([^"]+)"', text)]
        for m in CALL.finditer(text):
            args, end = split_args(text, m.end())
            if not args or len(args) < 2: continue
            prefix = next((p for pos, p in reversed(prefixes) if pos < m.start()), None)
            kind = m.group(2) or m.group(3)
            bound = args[2] if kind == "SliderScalar" and len(args) > 2 else args[1]
            bm = BOUND.match(bound.strip())
            if not bm or TRANSIENT.search(bm.group(1)): continue
            member = bm.group(2)
            if bm.group(3) and kind not in ("ColorEdit3", "ColorEdit4"): continue
            key, label = label_of(args[0], prefix)
            if not label: continue
            # Developer and diagnostic controls stay in the Home-key menu only.
            if re.search(r"(?i)debug|visuali[sz]e|creator|^tools\.|style \d|compress|map mode", label + " " + member + " " + (key or "")) or label.strip().lower() == "style": continue
            path = sub_prefix + saved.get(short, {}).get(member, member)
            e = {"feature": short, "featureName": name, "path": path, "label": label.split("##")[0]}
            if kind in ("Checkbox", "InvertedCheckbox", "CheckboxFlag"):
                e["type"] = "bool"
                if kind == "InvertedCheckbox": e["inverted"] = True
            elif kind in ("ColorEdit3", "ColorEdit4"):
                if any("HDR" in a or "Float" in a for a in args[2:]): continue
                e["type"] = "color"
                e["path"] = re.sub(r"\.x$", "", e["path"])
            elif kind == "Combo":
                if (m.group(3) == "Combo" and len(args) != 3) or len(args) > 4: continue
                opts = combo_options(text, args)
                if not opts: continue
                e["type"], e["options"] = "enum", opts
            else:
                if kind == "SliderScalar":
                    dtype = args[1]
                    lo = num(args[3].lstrip("&"), consts) if len(args) > 3 else None
                    hi = num(args[4].lstrip("&"), consts) if len(args) > 4 else None
                    kind = "SliderFloat" if "Float" in dtype or "Double" in dtype else "SliderInt"
                else:
                    first = 3 if kind in ("DragFloat", "DragInt") else 2
                    lo = num(args[first], consts) if len(args) > first else None
                    hi = num(args[first + 1], consts) if len(args) > first + 1 else None
                if kind == "PercentageSlider": lo, hi = (lo if lo is not None else 0.0), (hi if hi is not None else 1.0)
                if kind == "SliderAngle": lo, hi = (lo if lo is not None else -360.0), (hi if hi is not None else 360.0)
                if lo is None or hi is None or hi <= lo: continue
                e["type"] = "int" if kind in ("SliderInt", "DragInt") else "float"
                e["min"], e["max"] = lo, hi
                if kind == "SliderAngle": e["angle"] = True
            # Hover text: the widget's own _tooltip key, else the next tooltip written right after it.
            tip = next((EN[key + sfx] for sfx in ("_tooltip", "_tip", "_desc", "_help") if key and key + sfx in EN), None)
            if not tip:
                window = text[end:end + 600]
                nxt = CALL.search(window)
                window = window[: nxt.start()] if nxt else window
                hv = max(window.find("HoverTooltipWrapper"), window.find("AddTooltip"), window.find("HoverTip"), window.find("SetTooltip"))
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
    for e in out:
        if e["path"].endswith("exposureTemperatureTint.z"): e["label"] = "Tint"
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
