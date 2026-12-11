#!/usr/bin/python3
"""Set the reference constants in src/bench/bench_reference.h from one benchmark result.

  tools/set-reference.py RESULT.json "note: which device, which run, in what state"

RESULT.json holds one result as the app stores it (a line of
~/.local/share/optic-bench/history.jsonl) or as the headless runner prints it
(the text after "JSON "). Tests the result does not have keep their old value;
if it has no on-panel numbers (a headless run), they are copied from the
off-screen ones and the header says that they are placeholders.
"""
import json
import re
import sys
import time

HEADER = __file__.rsplit("/", 2)[0] + "/src/bench/bench_reference.h"


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    text = open(sys.argv[1], encoding="utf-8").read().strip()
    line = [ln for ln in text.splitlines() if ln.strip()][-1]
    if line.startswith("JSON "):
        line = line[5:]
    result = json.loads(line)
    raw = dict(result["raw"])
    panel_real = all(k in raw for k in ("gp_fill", "gp_text", "gp_image", "gp_alpha"))
    if not panel_real:
        for k in ("fill", "text", "image", "alpha"):
            if "g2_" + k in raw:
                raw["gp_" + k] = raw["g2_" + k]
    src = open(HEADER, encoding="utf-8").read()
    missing = []
    for key in re.findall(r"constexpr double (\w+) =", src):
        if key not in raw:
            missing.append(key)
            continue
        value = float(raw[key])
        if not value > 0:
            sys.exit("%s is not a positive number in that result" % key)
        src, n = re.subn(r"(constexpr double %s = )[-+0-9.eE]+;" % key, lambda m: "%s%.4g;" % (m.group(1), value), src)
        assert n == 1, key
    ctx = result.get("ctx", {})
    note = ["// " + ln for ln in sys.argv[2].strip().splitlines()]
    note.append("// Set %s from a result of app %s: %s, kernel %s," % (
        time.strftime("%Y-%m-%d"), result.get("app", "?"), ctx.get("model") or "unknown model", ctx.get("kernel", "?")))
    note.append("// governor %s at %s MHz, %s -> %s C, throttling flags %s, load %s, card \"%s\" %s GB." % (
        ctx.get("governor", "?"), int(ctx.get("max_khz", 0)) // 1000, ctx.get("temp_before", "?"), ctx.get("temp_after", "?"),
        ctx.get("throttled") or "unknown", ctx.get("load1", "?"), ctx.get("card", ""), ctx.get("card_gb", "?")))
    if not panel_real:
        note.append("// The four on-panel 2D numbers (gp_*) were NOT measured: they are copies of the off-screen ones.")
    if missing:
        note.append("// Not in that result, left as they were: " + ", ".join(missing) + ".")
    src = re.sub(r"// PROVENANCE-BEGIN\n.*?// PROVENANCE-END", lambda m: "// PROVENANCE-BEGIN\n" + "\n".join(note) + "\n// PROVENANCE-END", src, flags=re.S)
    src = re.sub(r"(constexpr bool kReferenceMeasured = )\w+;", r"\1true;", src)
    src = re.sub(r"(constexpr bool kPanelIsPlaceholder = )\w+;", r"\1%s;" % ("false" if panel_real else "true"), src)
    open(HEADER, "w", encoding="utf-8").write(src)
    print("reference set from %s (%d tests%s)" % (sys.argv[1], len(raw), "" if panel_real else "; on-panel numbers are placeholders"))


if __name__ == "__main__":
    main()
