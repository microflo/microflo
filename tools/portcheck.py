import json, re, sys
src = open("graphs/recparse2.fbp").read()
comps = {}
for m in re.finditer(r'^([A-Za-z0-9_]+)\(([^)]+)\)$', src, re.M):
    comps[m.group(1)] = m.group(2)
# Component port tables from the C++ sources
hpp = open("src/components/text.hpp").read() + open("src/components/flow.hpp").read() + open("src/components/logic.hpp").read() + open("src/components/math.hpp").read() + open("src/components/msg.hpp").read() + open("src/components/format.hpp").read() + open("src/microflo/component.hpp").read()
ports = {}
for m in re.finditer(r'const PortMeta (\w+)Ports\[\] = \{(.*?)\n\};', hpp, re.S):
    names = re.findall(r'\{ "(\w+)"', m.group(2))
    meta = re.search(re.escape(m.group(1)) + r'Meta = \{[^}]*?(\d+), (\d+)', hpp[m.end():m.end()+300])
    ports[m.group(1)] = names
compname = {}
for m in re.finditer(r'const ComponentMeta (\w+)Meta', hpp):
    pass
# map component name ("flow/Gate") to PortMeta var
metas = dict(re.findall(r'const ComponentMeta (\w+)Meta = \{\s*\n?\s*"([^"]+)"', hpp))
var2comp = {}
for m in re.finditer(r'const ComponentMeta (\w+)Meta = \{', hpp):
    body = hpp[m.start():m.start()+400]
    mc = re.search(r'"([a-z]+/[A-Za-z]+)"', body)
    if mc: var2comp[m.group(1)] = mc.group(1)
portnames = {}
for m in re.finditer(r'const PortMeta (\w+)Ports\[\] = \{(.*?)\};', hpp, re.S):
    names = re.findall(r'\{ "(\w+)"', m.group(2))
    body = hpp[m.start():]
    mm = re.search(r'const ComponentMeta (\w+)Meta', body)
    if mm and mm.group(1) in var2comp:
        portnames[var2comp[mm.group(1)]] = names
g = json.load(open("graphs/recparse2.fbp.json"))
bad = []
for c in g["connections"]:
    for side in ("src", "tgt"):
        d = c.get(side) or {}
        if not d.get("process"): continue
        comp = g["processes"][d["process"]]["component"]
        pn = d["port"]
        # inports first, then outports, in declaration order
        names = portnames.get(comp, [])
        if pn not in names:
            bad.append(f'{side} {d["process"]}.{pn} ({comp}): not in {names}')
for b in bad: print(b)
print(len(bad), "bad ports")
