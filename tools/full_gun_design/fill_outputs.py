"""Fill both recipes' output hashes from the installed games and check Reloaded and Time Machine."""
import sys, json, hashlib
sys.path.insert(0, str(__import__("pathlib").Path(__file__).resolve().parents[2]))
from pathlib import Path
from tools import full_gun as fg
base = Path(r"C:/Program Files (x86)/Steam/steamapps/common")
for name, game in (("portal2.json", "Portal 2"), ("alive_and_kicking.json", "Alive and Kicking")):
    path = fg.RECIPE_DIR / name
    raw = json.loads(path.read_text(encoding="utf-8")); raw["outputs"] = {}
    path.write_text(json.dumps(raw, separators=(",", ":")), encoding="utf-8")
    built = fg.build(fg.load_recipe(path), fg.GameFiles(base / game))
    raw["outputs"] = {s: hashlib.sha256(built[s]).hexdigest() for s in fg.OUTPUT_SUFFIXES}
    path.write_text(json.dumps(raw, separators=(",", ":")), encoding="utf-8")
    out = Path(sys.argv[1]) / name.replace(".json", ""); out.mkdir(parents=True, exist_ok=True)
    for s, data in built.items():
        (out / ("v_portalgun" + s)).write_bytes(data)
    print(name, {s: (len(built[s]), raw["outputs"][s][:12]) for s in fg.OUTPUT_SUFFIXES}, path.stat().st_size)
r = fg.load_recipe(fg.RECIPE_DIR / "portal2.json")
for game in ("Portal Reloaded", "Thinking with Time Machine"):
    fg.build_checked(r, fg.GameFiles(base / game)); print(game, "same bytes")
