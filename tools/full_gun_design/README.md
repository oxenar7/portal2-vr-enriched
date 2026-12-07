# Full 3D portal gun: design scripts

These are the one-off scripts that produced the full gun's recipes, `tools/assets/full_gun/portal2.json`
and `tools/assets/full_gun/alive_and_kicking.json`. They are kept here to show where the recipes come
from. The launcher and the mod do not use them: the launcher builds the gun from a recipe and the game's
own model files (`tools/full_gun.py`, `tools/full_gun_install.py`).

The recipes are the editable form of our own pieces. Every vertex, triangle, texture coordinate and
weight we add is listed in them, and the game's own vertices are referenced by index, never copied.
No game file is stored in this repository. The scripts read the installed games, so they need Portal 2
(and Alive & Kicking for its recipe) installed. They also need Python 3 with NumPy and Pillow, and
Blender 4.5 for the two `bl_*.py` scripts.

They ran in a scratch folder that held their intermediate recipes and textures extracted from the game,
which are not stored here. The paths assume Steam's default library under `C:/Program Files (x86)`.

## Order

1. **Base recipe (v8).** Earlier scripts closed the stock first-person gun's open shell and wrote the
   intermediate recipe that `core9.py` starts from. Neither those scripts nor that file are available
   any more. The history up to commit `a928481` holds that stage's recipes, in an older format.
2. **v9 body.** `pipe9.sh` runs:
   - `core9.py`: our own rounded body under the bulb, with a seam along its bottom, a bent handle and
     a dark texture area;
   - `rim9.py`: back sides for the bulb shell, 0.3 units inside it, and strips that close its open
     edges;
   - `twin_uv.py`: plain white texture coordinates for the back sides, so no coloured stripe shows
     inside the shell in any game or co-op skin;
   - `buildjson.py`: builds the gun against the installed game and dumps it with `mesh_export.py`
     for Blender.
3. **Into the repository.** `finalize9.py` writes `portal2.json` and its description, then derives
   Alive & Kicking's recipe with `derive_v6.py`. A&K's gun is Portal 2's, recompiled in another
   vertex order. `fill_outputs.py` records the expected checksums of the built files, and
   `indent_recipe.py` formats the JSON.
4. **v14 hood.** `hood14.py` replaces the open hood on the bulb's front top with our own copy of its
   surface: a skirt into the bulb, a front face, and the top wire's ferrule running into it. Its input
   is the v9 recipe at commit `85352d9`. `finalize14.py` writes both recipes again, as in step 3.
5. **Review.** `bl_render.py` renders a dumped model from fixed views. `bl_visibility.py` casts rays
   from many directions to find places where the inside or the world shows through.

Portal 2's barrel turn onto the aim line is not part of the model. It lives in
`L4D2VR/gun_models.h`.
