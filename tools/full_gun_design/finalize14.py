"""Put the v14 hood recipe into the repository (about text), derive Alive & Kicking's, fill outputs."""
import json, subprocess, sys
REPO = str(__import__("pathlib").Path(__file__).resolve().parents[1] / "assets" / "full_gun")
r = json.load(open("recipe_p2_v14.json", encoding="utf-8"))
old = json.load(open("recipe_p2_v9_base.json", encoding="utf-8"))["about"]
add = (" The small hood on top of the bulb's front, where the top wire ends, is drawn by our own copy of its "
       "surface (its stock faces are listed in hidden): its texture is pulled off the black along its lower "
       "edges, a skirt carries it on down into the bulb (same normals, its edge strip's texture mirrored), its "
       "mouth gets a front face in its own texture with a soft chamfer, its shading turned toward the hood's "
       "own normals near the arch so it reads as the hood rolling over, and the top "
       "wire's ferrule, whose open back stopped just short of the mouth, runs on at its own size "
       "into that face, so the wire enters the hood as one cable.")
anchor = " Positions stored here are only those of our own pieces."
assert anchor in old and "small hood" not in old
r["about"] = old.replace(anchor, add + anchor)
r["outputs"] = {}
order = ["name", "about", "sources", "twins", "hidden", "twin_uvs", "shell", "parts", "outputs"]
r = {k: r[k] for k in order if k in r}
open(REPO + r"\portal2.json", "w", encoding="utf-8").write(json.dumps(r, separators=(",", ":")))
base = r"C:/Program Files (x86)/Steam/steamapps/common"
subprocess.run([sys.executable, "derive_v6.py", REPO + r"\portal2.json", base + "/Portal 2", base + "/Alive and Kicking",
                REPO + r"\alive_and_kicking.json", "recipe_aak_v14.json"], check=True)
a = json.load(open("recipe_aak_v14.json", encoding="utf-8"))
a = {k: a[k] for k in order if k in a}
open(REPO + r"\alive_and_kicking.json", "w", encoding="utf-8").write(json.dumps(a, separators=(",", ":")))
subprocess.run([sys.executable, "fill_outputs.py", "built_v14b"], check=True)
subprocess.run([sys.executable, "indent_recipe.py", REPO + r"\portal2.json", REPO + r"\alive_and_kicking.json"], check=True)
