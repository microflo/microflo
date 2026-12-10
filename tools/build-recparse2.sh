#!/usr/bin/env bash
# Canonical recparse2 pipeline: checkout -> fixes -> EOF restructure ->
# generated chains -> post-genchains passes -> convert -> check -> build.
set -e
cd "$(dirname "$0")/.."
git checkout HEAD -- graphs/recparse2.fbp
python3 tools/recparsefixes.py
python3 tools/eofrestructure.py
python3 tools/genchains.py >> graphs/recparse2.fbp
# post-genchains: TbSC4 fires only after the group ']' lands
while grep -q "TbGrpDone2 out -> in TbSC4" graphs/recparse2.fbp; do
  sed -i '' '/TbGrpDone2 out -> in TbSC4/d' graphs/recparse2.fbp
done
if ! grep -q "GrpCloseBrC2 out -> in TbSC4" graphs/recparse2.fbp; then
  sed -i '' 's/GrpCloseBrC2 out -> in ExpectsJ/GrpCloseBrC2 out -> in ExpectsJ\nGrpCloseBrC2 out -> in TbSC4/g' graphs/recparse2.fbp
fi
node tools/fbp2json.mjs graphs/recparse2.fbp
# keep the working-tree graph canonical: drop the duplicate generations
# genchains just appended (fbp2json dedupes the same way, first wins)
python3 tools/fbpdedupe.py graphs/recparse2.fbp /tmp/recparse2_canon.fbp >/dev/null
mv /tmp/recparse2_canon.fbp graphs/recparse2.fbp
python3 tools/portcheck.py
g++ -std=c++17 -g -I src -I build/_deps/arduinojson-src/src \
    -DMICROFLO_NODE_LIMIT=768 -DMICROFLO_EDGE_LIMIT=1024 -DMICROFLO_MESSAGE_LIMIT=8192 \
    tools/recparse.cpp build/libMicroFlo.a -o /tmp/recparse2_g
echo "recparse2 built: /tmp/recparse2_g"
