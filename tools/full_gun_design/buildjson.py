"""Build a recipe against an installed game and dump the model JSON for Blender.
usage: python buildjson.py <recipe.json> <game folder name> <out dir> <out json>"""
import sys, subprocess
sys.path.insert(0, str(__import__("pathlib").Path(__file__).resolve().parents[2]))
from pathlib import Path
from tools import full_gun as fg
rec, game, out, js = sys.argv[1:5]
built = fg.build(fg.load_recipe(Path(rec)), fg.GameFiles(Path(r"C:/Program Files (x86)/Steam/steamapps/common") / game))
Path(out).mkdir(parents=True, exist_ok=True)
for s, d in built.items():
    (Path(out) / ("v_portalgun" + s)).write_bytes(d)
subprocess.run([sys.executable, "mesh_export.py", out, "v_portalgun", js], check=True)
