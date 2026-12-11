#!/usr/bin/env python3
"""EOF sequencing restructure for the recparse2 graph.

Route the EOF kick through a done-side relay chain (the done fires when the
line buffer empties, mid-line) and the line completions, gated by the
done-flag and one-shotted via flow/Once. Idempotent: re-running is a no-op
when the machinery is already present.
"""
relay_decls = "".join(f"TbEofChk{i}(flow/ToBang)\n" for i in range(1, 61))
chain = "".join(f"TbEofChk{i} out -> in TbEofChk{i+1}\n" for i in range(1, 60))
wiring = (
    relay_decls
    + "EofGoM(flow/Merge)\n"
    + "LineDoneM(flow/Merge)\n"
    + "EofKickOnce(flow/Once)\n"
    + "TbEofRelay(flow/ToBang)\n"
    + "GateEofKick(flow/Gate)\n"
    + "TbEof out -> in TbEofChk1\n"
    + chain
    + "TbEofChk60 out -> in1 EofGoM\n"
    + "TbTopicDone out -> in0 LineDoneM\n"
    + "TbUnknownRelay out -> in1 LineDoneM\n"
    + "SetFirstSendS record -> in2 LineDoneM\n"
    + "TbEAppendDone out -> in3 LineDoneM\n"
    + "LineDoneM out -> in0 EofGoM\n"
    + "EofGoM out -> release EofFlagL\n"
    + "EofGoM out -> in TbEofRelay\n"
    + "EofFlagL out -> open GateEofKick\n"
    + "TbEofRelay out -> in GateEofKick\n"
    + "GateEofKick out -> in EofKickOnce\n"
    + "EofKickOnce out -> in TbEofGo\n"
)

src = open("graphs/recparse2.fbp").read()
if "EofKickOnce(flow/Once)" in src:
    print("eofrestructure: already present")
    raise SystemExit(0)

# decls: inject before the existing TbEofGo decl
src = src.replace("TbEofGo(flow/ToBang)", wiring.split("\nTbEofGo(flow/ToBang)")[0] + "\nTbEofGo(flow/ToBang)", 1)

# the close's resume must not re-fire the append (the send's own VP path
# appends; the close's step-close chain flushes SendsJ at the boundary)
src = src.replace("GateKickResume out -> in TbKeepKick", "")
# remove the direct kick edge(s)
while "TbEof out -> in TbEofGo" in src:
    src = src.replace("TbEof out -> in TbEofGo", "")

# append the restructure wiring after the flag-set chain (first occurrence)
anchor = "EofTrueB match -> value EofFlagL"
idx = src.index(anchor) + len(anchor)
src = src[:idx] + "\n" + wiring.rstrip("\n") + src[idx:]

open("graphs/recparse2.fbp", "w").write(src)
print("eofrestructure: applied")
