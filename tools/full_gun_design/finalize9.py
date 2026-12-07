"""Put the v9 recipe into the repository (about text), derive Alive & Kicking's, fill outputs."""
import json, subprocess, sys
REPO = str(__import__("pathlib").Path(__file__).resolve().parents[1] / "assets" / "full_gun")
r = json.load(open("recipe_p2_v9c.json"))
r["about"] = ("Closes the stock first-person gun for VR. Our own pieces use the first-person gun's own material: "
              "a rounded body under the bulb with a seam along its bottom and a bent handle behind it, a housing "
              "under the neck, the two lower wires led into the body, a keel, lips and an inner wall at the front; "
              "the dark pieces take a plain dark metal area of the texture. The barrel rings and the white front "
              "cover are completed with turned and mirrored copies of the gun's own faces, referred to by index; "
              "stock faces the player would see from behind get a copy facing the other way. The copies of the "
              "bulb shell sit inside it (shell: a depth and a smoothed outward direction per stock vertex) and a "
              "strip closes its open edge (copied and sunk stock vertices), so the shell has a thickness. "
              "Positions stored here are only those of our own pieces. Back sides that would show a painted stripe "
              "(Reloaded, the co-op skins) take texture coordinates in a plain white area instead (twin_uvs), and "
              "the bulb's upper left faces are drawn again with the right half's coordinates through the mirror "
              "plane (the stock faces are listed in hidden), so a painted stripe runs down the back without a step.")
r["outputs"] = {}
order = ["name", "about", "sources", "twins", "hidden", "twin_uvs", "shell", "parts", "outputs"]
r = {k: r[k] for k in order if k in r}
open(REPO + r"\portal2.json", "w", encoding="utf-8").write(json.dumps(r, separators=(",", ":")))
base = r"C:/Program Files (x86)/Steam/steamapps/common"
subprocess.run([sys.executable, "derive_v6.py", REPO + r"\portal2.json", base + "/Portal 2", base + "/Alive and Kicking",
                REPO + r"\alive_and_kicking.json", "recipe_aak_v9.json"], check=True)
a = json.load(open("recipe_aak_v9.json"))
a = {k: a[k] for k in order if k in a}
open(REPO + r"\alive_and_kicking.json", "w", encoding="utf-8").write(json.dumps(a, separators=(",", ":")))
subprocess.run([sys.executable, "fill_outputs.py", "built_v9f"], check=True)
