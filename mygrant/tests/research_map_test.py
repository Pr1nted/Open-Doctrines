"""research_lines.json must name only OD nodes the game defines and GD5 techs the bridge knows."""
import json, os, sys

here = os.path.dirname(os.path.abspath(__file__))
root = os.path.dirname(os.path.dirname(here))
data = json.load(open(os.path.join(root, "mygrant", "data", "research_lines.json")))
research_src = open(os.path.join(root, "src", "Game_Research.cpp")).read()
bridge_src = open(os.path.join(root, "mygrant", "src", "bridge.cpp")).read()

bad = []
for line, nodes in data["od_lines"].items():
    for n in nodes:
        if '"' + n + '"' not in research_src:
            bad.append("OD node %s (line %s) is not in Game_Research.cpp" % (n, line))
for tech, line in data["tech_line"].items():
    if line not in data["od_lines"]:
        bad.append("tech %s points at unknown line %s" % (tech, line))
    if '"' + tech + '"' not in bridge_src:
        bad.append("tech %s is not in bridge.cpp" % tech)
if bad:
    print("\n".join(bad))
    sys.exit(1)
print("research_lines.json: %d lines, %d techs OK" % (len(data["od_lines"]), len(data["tech_line"])))
