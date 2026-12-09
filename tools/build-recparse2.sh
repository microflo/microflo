#!/usr/bin/env bash
# Build the recparse2 datasheet compiler and its driver.
# Usage: tools/build-recparse2.sh
set -e
cd "$(dirname "$0")/.."
# regenerate the machinery section on top of the committed base
git checkout HEAD -- graphs/recparse2.fbp graphs/recparse2.fbp.json
python3 - <<'EOF'
src = open('graphs/recparse2.fbp').read()
old = """TbEofGo out -> release EofL
EofL out -> record GetTopic"""
new = """TbCasesFlush(flow/ToBang)
EofL out -> record GetTopic"""
assert old in src, "base EOF anchor 1"
src = src.replace(old, new)
old2 = """CasesOpenC out -> in DocJoin
CasesOpenC out -> in TbCO
TbCO out -> trigger CasesEndC"""
new2 = """CasesOpenC out -> in DocJoin
TbTQ out -> in TbCasesFlush
TbCasesFlush out -> flush CasesJ
CasesJ out -> in DocJoin
CasesJ done -> in TbCO
TbCO out -> trigger CasesEndC"""
assert old2 in src, "base EOF anchor 2"
src = src.replace(old2, new2)
old3 = """D1 out0 -> value StateL
D1 out0 -> in TbRecPump
TbRecPump out -> next Src"""
assert old3 in src, "base %rec anchor"
src = src.replace(old3, '')
# one pump per line: the branch completions route through TbCasePump; the
# none-relay fires only when both dispatch tables said none
old4 = "TbEAppendDone out -> next Src"
assert old4 in src, "expect pump anchor"
src = src.replace(old4, "TbEAppendDone out -> in TbCasePump")
old5 = "TbTopicDone out -> next Src"
assert old5 in src, "topic pump anchor"
src = src.replace(old5, "TbTopicDone out -> in TbCasePump")
old6 = "TbUnknownRelay out -> next Src"
assert old6 in src, "relay pump anchor"
src = src.replace(old6, "")
old7 = """TbLine out -> in OnceRec
OnceRec out -> trigger MsgRec
TbLine out -> in TbLineDone"""
assert old7 in src, "line reset anchor"
src = src.replace(old7, "TbLine out -> in OnceRec\nOnceRec out -> trigger MsgRec\nTbLine out -> in TbLineDone")
old8b = """VRawL out -> in TbVGo
TbVGo out -> text VScan"""
assert old8b in src, "VScan anchor"
src = src.replace(old8b, """VRawL out -> text VScan
VRawL out -> next VScan""")
old8 = "TbPVPiece(flow/ToBang)\nTbVPGo(flow/ToBang)"
assert old8 in src, "NoneCnt decl anchor"
src = src.replace(old8, "TbPVPiece(flow/ToBang)\nTbVPGo(flow/ToBang)")
# the send branch's field routing: the Split(':') streams the port then the
# value; route by a per-send toggle (the port first, the value after), not
# by the field counter (whose kicks raced the gate opens and clobbered data)
old9 = """GateSendCase out -> text PVS
GateSendCase out -> next PVS
GateSendCase out -> in TbPVReset
TbPVReset out -> trigger PVEmpC
PVEmpC out -> value PVValL
PVS field -> in TbPVF
TbPVF out -> release PVFlagCntL
PVFlagCntL out -> value PVFlagCmp
PVFlagCntL out -> in TbPVFBang
TbPVFBang out -> in GatePVPort
TbPVFBang out -> in GatePVVal
TbPVFBang out -> next PVS
PVFlagCmp equal -> open GatePVPort
PVFlagCmp above -> open GatePVVal
GatePVPort out -> value PVPortL
GatePVPort out -> in TbPVPortTaken
TbPVPortTaken out -> trigger PVTakenKeyC
PVTakenKeyC out -> key CountPVTaken
CountPVTaken count -> value PVFlagCntL
GatePVVal out -> in PVJ
PVS done -> in TbPVDone"""
new9 = """RestL1 out -> text PVS
GateSendCase out -> in TbPVReset
TbPVReset out -> trigger PVStartC
PVStartC out -> value PVStartFalseB
PVStartC out -> value PVStartTrueB
PVStartFalseB match -> start TogglePVR
PVStartTrueB match -> open GatePVPort
PVStartTrueB match -> next PVS
PVS field -> in TbPVF
TbPVF out -> in TogglePVR
TbPVF out -> in TbPVF2
TbPVF2 out -> in TbPVF3
TbPVF3 out -> next PVS
TogglePVR out -> open GatePVVal
TogglePVR out -> in NotPVMode
NotPVMode out -> open GatePVPort
PVS field -> in GatePVPort
PVS field -> in GatePVVal
GatePVPort out -> value PVPortL
GatePVVal out -> in PVJ
PVS done -> in TbPVDone"""
assert old9 in src, "send field anchor"
src = src.replace(old9, new9)
# drop the nodes the new routing replaces (and their IIPs)
for dead in ("TbPVPortTaken(flow/ToBang)", "PVTakenKeyC(flow/Const)",
             "CountPVTaken(msg/Count)", "PVFlagCntL(flow/Latch)",
             "PVFlagCmp(math/Compare)", "TbPVFBang(flow/ToBang)"):
    src = src.replace(dead + "\n", "")
for deadip in ("'taken' -> value PVTakenKeyC\n", "0 -> threshold PVFlagCmp\n"):
    src = src.replace(deadip, "")
# the field-alternation machinery's nodes
src = src.replace("TbPVReset(flow/ToBang)",
    "TbPVReset(flow/ToBang)\nTbPVF2(flow/ToBang)\nTbPVF3(flow/ToBang)\nPVStartC(flow/Const)\nPVStartFalseB(math/StrEqual)\nPVStartTrueB(math/StrEqual)\nTogglePVR(logic/Toggle)\nNotPVMode(logic/Not)")
src = src.replace("':' -> delim PVS",
    "':' -> delim PVS\n'x' -> value PVStartC\n'' -> expected PVStartFalseB\n'x' -> expected PVStartTrueB")
# the B-table dispatches only when the A-table said none: the line rides
# LineB, released by the A-none bang. This makes the relay fire exactly once
# for comment/blank lines and never double-pump a matched line.
old9 = "Trim out -> value DispB"
assert old9 in src, "B-dispatch anchor"
src = src.replace(old9, "Trim out -> value LineB")
old10 = "DispB none -> in TbUnknown"
assert old10 in src, "B-none anchor"
src = src.replace(old10, """DispA none -> in TbA0
TbA0 out -> release LineB
LineB out -> value DispB
DispB none -> in TbUnknown""")
open('graphs/recparse2.fbp','w').write(src)
EOF
python3 tools/genchains.py >> graphs/recparse2.fbp
node tools/fbp2json.mjs graphs/recparse2.fbp
python3 tools/portcheck.py
g++ -std=c++17 -g -I src -I build/_deps/arduinojson-src/src \
    -DMICROFLO_NODE_LIMIT=768 -DMICROFLO_EDGE_LIMIT=1024 -DMICROFLO_MESSAGE_LIMIT=1024 \
    tools/recparse.cpp build/libMicroFlo.a -o /tmp/recparse2_g
echo "recparse2 built: /tmp/recparse2_g"
