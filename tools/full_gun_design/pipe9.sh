# v9 pipeline: core9 -> rim9 -> twin_uv -> build JSON (Portal 2)
set -e
G="C:/Program Files (x86)/Steam/steamapps/common/Portal 2"; R=$(cd "$(dirname "$0")/../.." && pwd)
python core9.py recipe_p2_v8.json recipe_p2_v9a.json ${1:-}
python rim9.py $R "$G" recipe_p2_v9a.json recipe_p2_v9b.json 0.3 | tail -1
python twin_uv.py $R "$G" recipe_p2_v9b.json recipe_p2_v9c.json tex/p2 tex/reloaded | tail -1
python buildjson.py recipe_p2_v9c.json "Portal 2" built_v9c models/built_v9c.json
