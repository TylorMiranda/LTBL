"""Adds LTBL event annotations to the Torch Bearers clips (HKX converted to XML by serde-hkx's hkxc).

The plugin listens for these events on each actor's animation graph, so the torch prop, flint, sparks
and flame follow the clip as it actually plays (animation speed mods, slowdowns, hitches), and an actor
whose pickup idle was taken by another animation mod is noticed at once.

usage: annotate.py <in.xml> <out.xml> <clip>   clip: light | ground | water | basin
"""
import re
import sys

# seconds; must match the timings in src/Features/LTBL/TorchBearers.cpp
CLIPS = {
    "light": [(0.03, "LTBL_Begin"), (0.62, "LTBL_Grab"), (1.12, "LTBL_FlintOut"), (1.52, "LTBL_Strike"),
              (1.80, "LTBL_Strike"), (2.07, "LTBL_Strike"), (2.37, "LTBL_Strike"), (2.40, "LTBL_Ignite"),
              (2.88, "LTBL_FlintBack"), (3.57, "LTBL_End")],
    "ground": [(0.03, "LTBL_Begin"), (1.25, "LTBL_FlameOut"), (2.78, "LTBL_Stow"), (3.37, "LTBL_End")],
    "water": [(0.03, "LTBL_Begin"), (1.15, "LTBL_FlameOut"), (3.02, "LTBL_Stow"), (3.57, "LTBL_End")],
    "basin": [(0.03, "LTBL_Begin"), (0.95, "LTBL_FlameOut"), (2.42, "LTBL_Stow"), (2.97, "LTBL_End")],
}


def main():
    src, dst, clip = sys.argv[1], sys.argv[2], sys.argv[3]
    xml = open(src, encoding="utf-8").read()
    if "LTBL_Begin" in xml:
        open(dst, "w", encoding="utf-8").write(xml)
        print("already annotated")
        return
    # first annotation track of the animation
    m = re.search(r'<hkparam name="annotations" numelements="(\d+)"\s*(/>|>(.*?)</hkparam>)', xml, re.S)
    if not m:
        sys.exit("no annotations param found")
    ind = re.search(r'\n([ \t]*)<hkparam name="annotations"', xml[: m.end()]).group(1)
    items = [m.group(3) or ""]
    body = "".join(
        f'\n{ind}\t<hkobject>\n{ind}\t\t<hkparam name="time">{t:.6f}</hkparam>\n'
        f'{ind}\t\t<hkparam name="text">{text}</hkparam>\n{ind}\t</hkobject>'
        for t, text in CLIPS[clip])
    existing = int(m.group(1))
    if existing:
        sys.exit("track already has annotations; not touching it")
    new = f'<hkparam name="annotations" numelements="{len(CLIPS[clip])}">{body}\n{ind}</hkparam>'
    xml = xml[: m.start()] + new + xml[m.end():]
    open(dst, "w", encoding="utf-8").write(xml)
    print(f"{clip}: {len(CLIPS[clip])} annotations")


if __name__ == "__main__":
    main()
