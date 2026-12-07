"""Rewrite recipe JSON files indented like the committed ones, but with lists of plain values on one line.
usage: python indent_recipe.py <file>..."""
import json, sys


def dump(o, level=0):
    pad, inner = " " * level, " " * (level + 1)
    if isinstance(o, dict):
        if not o:
            return "{}"
        items = [f"{inner}{json.dumps(k)}: {dump(v, level + 1)}" for k, v in o.items()]
        return "{\n" + ",\n".join(items) + "\n" + pad + "}"
    if isinstance(o, list):
        if all(not isinstance(x, (dict, list)) for x in o) or all(
                isinstance(x, list) and all(not isinstance(y, (dict, list)) for y in x) for x in o) and len(o) <= 4:
            return json.dumps(o, separators=(", ", ": "))
        if not o:
            return "[]"
        return "[\n" + ",\n".join(inner + dump(x, level + 1) for x in o) + "\n" + pad + "]"
    return json.dumps(o)


for name in sys.argv[1:]:
    with open(name, encoding="utf-8") as f:
        data = json.load(f)
    text = dump(data) + "\n"
    assert json.loads(text) == data
    with open(name, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    print(name, len(text), "bytes", text.count("\n"), "lines")
