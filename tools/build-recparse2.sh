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
if old in src:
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
if old2 in src:
    src = src.replace(old2, new2)
old3 = """D1 out0 -> value StateL
D1 out0 -> in TbRecPump
TbRecPump out -> next Src"""
if old3 in src:
    src = src.replace(old3, '')
# one pump per line: the branch completions route through TbCasePump; the
# none-relay fires only when both dispatch tables said none
old4 = "TbEAppendDone out -> next Src"
if old4 in src:
    src = src.replace(old4, "TbEAppendDone out -> in TbCasePump")
old5 = "TbTopicDone out -> next Src"
if old5 in src:
    src = src.replace(old5, "TbTopicDone out -> in TbCasePump")
old6 = "TbUnknownRelay out -> next Src"
if old6 in src:
    src = src.replace(old6, "")
old7 = """TbLine out -> in OnceRec
OnceRec out -> trigger MsgRec
TbLine out -> in TbLineDone"""
if old7 in src:
    src = src.replace(old7, "TbLine out -> in OnceRec\nOnceRec out -> trigger MsgRec\nTbLine out -> in TbLineDone")
old8b = """VRawL out -> in TbVGo
TbVGo out -> text VScan"""
if old8b in src:
    src = src.replace(old8b, """VRawL out -> text VScan
VRawL out -> next VScan""")
# the value pipeline's JsonQuote is per-path: one shared JQv fanned every
# event out to all consumers (op formats fired during sends)
oldjq = """VRawL out -> in JQv
JQv out -> value VOutL
JQv out -> in TbVQ"""
if oldjq in src:
    src = src.replace(oldjq, """VRawL out -> in JQvM
JQvM out -> value VOutL
JQvM out -> in TbVQ""")
oldjq2 = """VRawL out -> in JQv
JQv out -> value VOutL
JQv out -> in TbVQ2"""
if oldjq2 in src:
    src = src.replace(oldjq2, """VRawL out -> in JQvAb
JQvAb out -> in TbVQ2""")
oldjq3 = """VRawL out -> in JQv
JQv out -> value OpBeL"""
if oldjq3 in src:
    src = src.replace(oldjq3, """VRawL out -> in JQvBe
JQvBe out -> value OpBeL""")
oldjq4 = """VRawL out -> in JQv
JQv out -> value OpCoL"""
if oldjq4 in src:
    src = src.replace(oldjq4, """VRawL out -> in JQvCo
JQvCo out -> value OpCoL""")
# the above block got mangled by the TbVQ/TbVQ2 prefix match in the multi
# edit; rewire it to its own JsonQuote instance
oldab = """VRawL out -> in JQvM
JQvM out -> value VOutL
JQvM out -> in TbVQ2
TbVQ2 out -> v2 OpAbFmt
TbVQ2 out -> go OpAbFmt"""
if oldab in src:
    src = src.replace(oldab, """VRawL out -> in JQvAb
JQvAb out -> v2 OpAbFmt
JQvAb out -> in TbVQ2
TbVQ2 out -> go OpAbFmt""")
# the op formats' templates were bare prefixes ({"equals": ) so the value
# piece was ignored; make them full templates with ~1 fed by the piece
oldtpl = """'{"equals": ' -> value OpEqC
'{"above": ' -> value OpAbC
'{"below": ' -> value OpBeC
'{"contains": ' -> value OpCoC
'{"type": ' -> value OpTyC"""
if oldtpl in src:
    src = src.replace(oldtpl, """'{"equals": ~1}' -> value OpEqC
'{"above": ~1}' -> value OpAbC
'{"below": ~1}' -> value OpBeC
'{"contains": ~1}' -> value OpCoC
'{"type": ~1}' -> value OpTyC""")
oldv2 = """TbOpEqKick out -> release VOutL
VOutL out -> v2 OpEqFmt"""
if oldv2 in src:
    src = src.replace(oldv2, """TbOpEqKick out -> release VOutL
VOutL out -> v1 OpEqFmt""")
oldv2b = """JQvAb out -> v2 OpAbFmt"""
if oldv2b in src:
    src = src.replace(oldv2b, """JQvAb out -> v1 OpAbFmt""")
oldv2c = """TbOpBeQ out -> v2 OpBeFmt"""
if oldv2c in src:
    src = src.replace(oldv2c, """TbOpBeQ out -> v1 OpBeFmt""")
oldv2d = """TbOpCoQ out -> v2 OpCoFmt"""
if oldv2d in src:
    src = src.replace(oldv2d, """TbOpCoQ out -> v1 OpCoFmt""")
oldv2e = """TbTypeQ out -> v2 OpTyFmt"""
if oldv2e in src:
    src = src.replace(oldv2e, """TbTypeQ out -> v1 OpTyFmt""")
# --- Send branch: doc-faithful membership, decision, append ----------------
# membership loop: feed the stepPorts accumulator via a state read, not a Bang;
# SeenL releases once per line (at the decision), not per pump
oldmb = """TbSendGo2 out -> text SplitM
TbSendGo2 out -> next SplitM"""
if oldmb in src:
    src = src.replace(oldmb, """TbSendGo2 out -> release StateL
GetStepPorts value -> text SplitM
GetStepPorts value -> next SplitM""")
oldmp = "TbMPump out -> release SeenL"
if oldmp in src:
    src = src.replace(oldmp, "# SeenL releases once per line (at the decision)")
# decision fires once per line: bang from TbMDone, gate open latched from OrClose
oldcb = "OrClose out -> in TbCloseBang"
if oldcb in src:
    src = src.replace(oldcb, "TbMDone out -> in TbCloseBang")
# fresh hasExpect read at line start (settles before the decision)
if "TbSendGo out -> release StateL" not in src:
    src = src.replace("TbSendGo out -> release CaseOpenL", """TbSendGo out -> release CaseOpenL
TbSendGo out -> release StateL""")
# append fires at the VP completion (and after a close at GateKickResume),
# not per OrClose event
oldap = """NotClose out -> open GateKeep
OrClose out -> in NotClose
NotClose out -> open GateKeep"""
# normalise possibly duplicated NotClose block
while "NotClose out -> open GateKeep\nNotClose out -> open GateKeep" in src:
    src = src.replace("NotClose out -> open GateKeep\nNotClose out -> open GateKeep", "NotClose out -> open GateKeep")
oldap2 = """TbCloseBang out -> in GateKeep

# --- Send: the append path -------------------------------------------------------
GateKeep out -> in TbKeepKick"""
if oldap2 in src:
    src = src.replace(oldap2, """# --- Send: the append path -------------------------------------------------------
VPDoneM out -> in TbKeepKick
GateKickResume out -> in TbKeepKick""")
oldnc = """OrClose out -> in NotClose
NotClose out -> open GateKeep"""
if oldnc in src:
    src = src.replace(oldnc, "# append moved to the VP completion (GateKeep removed)")
# port piece via a copy latch (the membership release must not emit the piece)
oldjp = "PVPortL out -> in JQsp"
if oldjp in src:
    src = src.replace(oldjp, "PortPieceL out -> in JQsp")
if "PVPortL out -> value PortPieceL" not in src:
    src = src.replace("TbKeepKick out -> release PVPortL", """PVPortL out -> value PortPieceL
TbKeepKick out -> release PortPieceL""")
# comma gate fires once per append (open settled from the line-start flag read)
oldfg = """GetFirstSend value -> in TbSendGate
TbSendGate out -> in GateFirstSend"""
if oldfg in src:
    src = src.replace(oldfg, "TbKeepKick out -> in GateFirstSend")
# stepPorts accumulate: complete the two-stage Concat and the writer
if "'|' -> left ConcatP2" not in src:
    src = src.replace("'|' -> value PipeC", """'|' -> value PipeC
'|' -> left ConcatP2""")
src2 = "PortPieceL out -> in JQsp"
if "PortPieceL out -> right ConcatP2" not in src:
    src = src.replace("TbKeepKick out -> trigger ColonSpaceC", """TbKeepKick out -> trigger ColonSpaceC
PortPieceL out -> right ConcatP2
ConcatP2 out -> right ConcatP1
ConcatP1 out -> value SetStepPorts
SetStepPorts record -> release StateL
StateL out -> record SetStepPorts""")
if "'stepPorts' -> key SetStepPorts\n" not in src:
    src = src.replace("'stepPorts' -> key GetStepPorts", """'stepPorts' -> key GetStepPorts
'stepPorts' -> key SetStepPorts""", 1)
# R-chain no longer pumps directly; the append's completion (SetFirstSendS) pumps
# (case-init pump via SetFirstGroup stays; only the R-chain's SetFirstGroupR
# must not pump — it is a distinct node)


# --- Staged append: piece order comma/port/': '/value ---------------------
# The port quote adds a pass, so ': ' and the value must fire one stage later.
oldsa = """TbKeepKick out -> release PortPieceL
PortPieceL out -> in JQsp
JQsp out -> in SendsJ
TbKeepKick out -> trigger ColonSpaceC"""
if oldsa in src:
    src = src.replace(oldsa, """PVPortL out -> in JQsp
JQsp out -> value PortQuotedL
PortQuotedL out -> in SendsJ
TbKeepKick out -> release PortQuotedL
TbKeepKick2 out -> release PortPieceL
TbKeepKick out -> in TbKeepKick2""")
oldsb = """TbKeepKick out -> release VOutL
VOutL out -> in SendsJ
TbKeepKick out -> in TbSendGo3"""
if oldsb in src:
    src = src.replace(oldsb, """TbKeepKick2 out -> trigger ColonSpaceC
TbKeepKick2 out -> in TbKeepKick3
TbKeepKick3 out -> release VOutL
VOutL out -> in SendsJ
TbKeepKick3 out -> in TbSendGo3""")
# --- group machinery: Consts were fed Bangs on 'value' with no trigger
# (silent stalls); rewire to the trigger+StrEqual idiom, add record sources
# and StateL releases; op-done must not close steps (GetHasExpect edge out)
oldgh = "GetHasExpect value -> b OrClose"
if oldgh in src:
    src = src.replace(oldgh, "# GetHasExpect no longer drives OrClose (op-done must not close steps)")
oldgcont = "TbGrpCont out -> value GrpSecondTrue"
if oldgcont in src:
    src = src.replace(oldgcont, """TbGrpCont out -> trigger GrpSecondTrue
GrpSecondTrue out -> value GrpSecondTrueB
GrpSecondTrueB match -> value SetGrpSecond""")
oldgnew = """TbGrpNew out -> value GrpPortNew
GrpPortNew out -> value SetGrpPort"""
if oldgnew in src:
    src = src.replace(oldgnew, """EVPortL out -> value GrpPortNew
TbGrpNew out -> trigger GrpPortNew
GrpPortNew out -> value SetGrpPort""")
oldgfk = "TbGrpNewKick out -> value GrpSecondFalseC2"
if oldgfk in src:
    src = src.replace(oldgfk, "TbGrpNewKick out -> trigger GrpSecondFalseC2")
oldgfc = "GrpSecondFalseC out -> value SetGrpSecond"
if oldgfc in src:
    src = src.replace(oldgfc, "GrpSecondFalseC out -> value GrpSecondFalseB")
oldgfc2 = "GrpSecondFalseC2 out -> value SetGrpSecond"
if oldgfc2 in src:
    src = src.replace(oldgfc2, "GrpSecondFalseC2 out -> value GrpSecondFalseB")
oldgfb = "GrpSecondFalseB match -> value SetGrpSecond"
if oldgfb not in src and "GrpSecondTrueB match -> value SetGrpSecond" in src:
    # single conversion point: both false consts share GrpSecondFalseB
    src = src.replace("GrpSecondTrueB match -> value SetGrpSecond", """GrpSecondTrueB match -> value SetGrpSecond
GrpSecondFalseB match -> value SetGrpSecond""")
# record sources: release StateL before each group writer's value trigger,
# and give the writers the current record
if "TbGrpNew out -> release StateL" not in src:
    src = src.replace("TbGrpNew out -> trigger GrpPortNew", """TbGrpNew out -> release StateL
TbGrpNew out -> trigger GrpPortNew""")
if "TbGrpCont out -> release StateL" not in src:
    src = src.replace("TbGrpCont out -> trigger GrpSecondTrue", """TbGrpCont out -> release StateL
TbGrpCont out -> trigger GrpSecondTrue""")
if "TbGrpNewKick out -> release StateL" not in src:
    src = src.replace("TbGrpNewKick out -> trigger GrpSecondFalseC2", """TbGrpNewKick out -> release StateL
TbGrpNewKick out -> trigger GrpSecondFalseC2""")
if "TbGFlushDone out -> release StateL" not in src:
    src = src.replace("TbGFlushDone out -> trigger GrpCloseBrC", """TbGFlushDone out -> release StateL
TbGFlushDone out -> trigger GrpCloseBrC""")
if "StateL out -> record SetGrpPort" not in src:
    src = src.replace("StateL out -> record GetGrpPort", """StateL out -> record GetGrpPort
StateL out -> record SetGrpPort
StateL out -> record SetGrpSecond""")

if "CasesRecL out -> record SetCases" not in src:
    src = src.replace("TbCaseFlush2 out -> release CasesRecL", """TbCaseFlush2 out -> release CasesRecL
CasesRecL out -> record SetCases""")
# new node decls for the bool converters
oldgd = "GrpSecondTrueC(flow/Const)"
if oldgd in src and "GrpSecondTrueB(math/StrEqual)" not in src:
    src = src.replace(oldgd, """GrpSecondTrueC(flow/Const)
GrpSecondTrueB(math/StrEqual)
GrpSecondFalseB(math/StrEqual)""")
# IIPs for the group bool idiom + fix GrpPortEmptyC2's copy-paste IIP
oldiip = "'grpPort' -> value GrpPortEmptyC2"
if oldiip in src:
    src = src.replace(oldiip, """'' -> value GrpPortEmptyC2
'x' -> value GrpSecondTrue
'x' -> expected GrpSecondTrueB
'' -> value GrpSecondFalseC
'' -> value GrpSecondFalseC2
'' -> expected GrpSecondFalseB""")
# op-done: real bool into SetHasExpect (via StrEqual idiom), record round-trip
# through StateL, and no Bang feedback loop (OpDoneM merged TbEAppendDone back
# into itself = livelock)
olddone = """TbOpDone out -> in0 OpDoneM
TbEAppendDone out -> in1 OpDoneM
OpDoneM out -> in TbOpDone2
TbOpDone2 out -> value SetHasExpect
TbOpDone2 out -> value StateL
TbOpDone2 out -> in TbEAppendDone"""
if olddone in src:
    src = src.replace(olddone, """TbOpDone out -> release StateL
TbOpDone out -> in TbOpDone2
TbOpDone2 out -> trigger OpTrueC
OpTrueC out -> value OpTrueB
OpTrueB match -> value SetHasExpect
SetHasExpect record -> value StateL
TbOpDone2 out -> in TbEAppendDone""")
oldom = "OpDoneM(flow/Merge)"
if oldom in src:
    src = src.replace(oldom, """OpTrueC(flow/Const)
OpTrueB(math/StrEqual)""")
oldkey = "'hasExpect' -> key SetHasExpect"
if oldkey in src:
    src = src.replace(oldkey, """'hasExpect' -> key SetHasExpect
'x' -> value OpTrueC
'x' -> expected OpTrueB""", 1)
# --- value pipeline: scan must terminate at the end token, count is per-operand,
# multi/unknown-literal fail loudly instead of re-pumping (livelock) ---
oldpump = """TbVTok out -> trigger VCntKeyC
TbVTok out -> next VScan"""
if oldpump in src:
    src = src.replace(oldpump, "TbVTok out -> trigger VCntKeyC")
# count only non-end tokens (TbVTok fires for the end token too)
oldcnt = "TbVTok out -> trigger VCntKeyC"
if oldcnt in src:
    src = src.replace(oldcnt, "SEend no -> trigger VCntKeyC")
oldrst = "VRawL out -> next VScan"
if oldrst in src:
    src = src.replace(oldrst, """VRawL out -> next VScan
VRawL out -> reset CountV""")
oldmulti = "GateVMulti out -> release VRawL"
if oldmulti in src:
    src = src.replace(oldmulti, "GateVMulti out -> trigger ErrVMultiC")
oldnodes = """TbVMulti(flow/ToBang)
GateVMulti(flow/Gate)
"""
if oldnodes in src:
    src = src.replace(oldnodes, """TbVMulti(flow/ToBang)
GateVMulti(flow/Gate)
ErrVMultiC(flow/Const)
ErrVNoLitC(flow/Const)
""")
oldconst = "'the value is empty' -> value ErrVEmptyC"
if oldconst in src:
    src = src.replace(oldconst, """'the value is empty' -> value ErrVEmptyC
'multiple values in one operand' -> value ErrVMultiC
'unknown literal in operand' -> value ErrVNoLitC""")
olderrm = "ErrVEmptyC out -> in1 ErrM"
if olderrm in src:
    src = src.replace(olderrm, """ErrVEmptyC out -> in1 ErrM
ErrVMultiC out -> in2 ErrM""")
oldnl = "TbVNoLit out -> release VRawL"
if oldnl in src:
    src = src.replace(oldnl, """TbVNoLit out -> trigger ErrVNoLitC
ErrVNoLitC out -> in3 ErrM""")
src = src.replace("JQv(text/JsonQuote)", "JQvM(text/JsonQuote)\nJQvAb(text/JsonQuote)\nJQvBe(text/JsonQuote)\nJQvCo(text/JsonQuote)")
old8 = "TbPVPiece(flow/ToBang)\nTbVPGo(flow/ToBang)"
if old8 in src:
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
if old9 in src:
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
if old9 in src:
    src = src.replace(old9, "Trim out -> value LineB")
old10 = "DispB none -> in TbUnknown"
if old10 in src:
    src = src.replace(old10, """DispA none -> in TbA0
TbA0 out -> release LineB
LineB out -> value DispB
DispB none -> in TbUnknown""")
# new piece latches for the send/VP piece sequencing
oldnd = "GateSendNoCase(flow/Gate)"
if "PortPieceL(flow/Latch)" not in src:
    src = src.replace(oldnd, """PortPieceL(flow/Latch)
RawPieceL(flow/Latch)
QuotePieceL(flow/Latch)
ExpPieceL(flow/Latch)
TbPieceDone(flow/ToBang)
PortQuotedL(flow/Latch)
TbKeepKick2(flow/ToBang)
TbKeepKick3(flow/ToBang)
""" + oldnd)
# SetHasExpect needs the current record latched before its value trigger
# (SetField defaults to an EMPTY map otherwise, wiping the state)
if "StateL out -> record SetHasExpect" not in src:
    src = src.replace("TbOpDone out -> release StateL", """TbOpDone out -> release StateL
StateL out -> record SetHasExpect""")
# The no-expect case-close path must open from the Bool source directly;
# a closed GateExpect never emits so Not(GateExpect.out) never fires.
if "StepsCmp above -> in NotExpect" not in src:
    src = src.replace("GateExpect out -> in NotExpect", "StepsCmp above -> in NotExpect")
# The case close's expect decision (StepsCmp) had no value/threshold wiring
if "GetStepCnt value -> value StepsCmp" not in src:
    src = src.replace("GetStepCnt value -> value StepCntCmp", """GetStepCnt value -> value StepCntCmp
GetStepCnt value -> value StepsCmp
1 -> threshold StepsCmp""")
# EofFlagL is a Latch never released; feed the EOF gates from the Bool source
oldef = """EofFlagL out -> in NotEof
NotEof out -> open GateEofInit
EofFlagL out -> open GateEofSuite"""
if oldef in src:
    src = src.replace(oldef, """EofTrueB match -> in NotEof
NotEof out -> open GateEofInit
EofTrueB match -> open GateEofSuite""")
# The suite object's opening brace; the step comma goes through its gate only
if "TbSC0 out -> trigger CommaStepC" in src:
    src = src.replace("TbSC0 out -> trigger CommaStepC", "# comma fires via GateSComma only")
if "'{' -> value SuiteOpenC" not in src:
    src = src.replace("']}' -> value CasesEndC", """']}' -> value CasesEndC
'{' -> value SuiteOpenC""")
if "SuiteOpenC(flow/Const)" not in src:
    src = src.replace("TopicFmt(text/Format)", "TopicFmt(text/Format)\nSuiteOpenC(flow/Const)")
if "TbTGo out -> trigger SuiteOpenC" not in src:
    src = src.replace("TbTGo out -> go TopicFmt", """TbTGo out -> trigger SuiteOpenC
TbTGo out -> go TopicFmt""")
if "SuiteOpenC out -> in DocJoin" not in src:
    src = src.replace("TopicFmt out -> in DocJoin", """SuiteOpenC out -> in DocJoin
TopicFmt out -> in DocJoin""")
# Case name: trim the leading space from the dispatch rest
if "CNameTrim(text/Trim)" not in src:
    src = src.replace("CNameL(flow/Latch)", "CNameTrim(text/Trim)\nCNameL(flow/Latch)")
    src = src.replace("D1r out1 -> value CNameL", "D1r out1 -> in CNameTrim\nCNameTrim out -> value CNameL")
# The case asserted -> the expect piece: an asserts counter set at op-done,
# Or-ed with the step count at the case close
if "SetAsserted(msg/SetField)" not in src:
    src = src.replace("SetHasExpect(msg/SetField)", """SetHasExpect(msg/SetField)
SetAsserted(msg/SetField)
AsstOneC(flow/Const)
TbAsst(flow/ToBang)
TbAsst2(flow/ToBang)
GateAsst(flow/Gate)
GetAsserts(msg/GetInt)
AssertedCmp(math/Compare)
OrAsserted(logic/Or)""", 1)
    src = src.replace("'hasExpect' -> key SetHasExpect", """'hasExpect' -> key SetHasExpect
'asserts' -> key SetAsserted
'asserts' -> key GetAsserts
1 -> value AsstOneC
0 -> threshold AssertedCmp""", 1)
    src = src.replace("SetHasExpect record -> value StateL", """SetHasExpect record -> value StateL
OpTrueB match -> open GateAsst
OpTrueB match -> in TbAsst
TbAsst out -> in TbAsst2
TbAsst2 out -> trigger AsstOneC
AsstOneC out -> value SetAsserted
SetHasExpect record -> record SetAsserted
SetAsserted record -> value StateL""")
    src = src.replace("StepsCmp above -> in NotExpect", """StepsCmp above -> b OrAsserted
AssertedCmp above -> a OrAsserted
GetAsserts value -> value AssertedCmp
StateL out -> record GetAsserts
OrAsserted out -> open GateExpect
OrAsserted out -> in NotExpect""")
# The expect object wraps the ops in an "out" key: {"out": <ops>}
if "'{\"out\": ' -> value BrO2C" not in src:
    src = src.replace("'{' -> value BrO2C", "'{\"out\": ' -> value BrO2C")
# --- Value pipeline: piece latches replace the release-loop ----------------
# The VP used to release VOutL from every internal path (dispatch, eq op,
# trim loop) so SendsJ got repeated pieces and VOutL<->VtTrim looped.
# Now: QuotePieceL holds the quoted whole, RawPieceL the verbatim token;
# the kind dispatch releases exactly one per VP run; the append (TbKeepKick)
# releases VOutL exactly once per line.
olda = """GateVMulti out -> trigger ErrVMultiC
VRawL out -> in JQvM
JQvM out -> value VOutL
JQvM out -> in TbVQ
TbVQ out -> in0 VPDoneM"""
if olda in src:
    src = src.replace(olda, """GateVMulti out -> release QuotePieceL
VRawL out -> in JQvM
JQvM out -> value QuotePieceL""")
oldb = """TbVJsonKick out -> release VOutL
VOutL out -> in VtTrim
VtTrim out -> value VOutL
VtTrim out -> in TbVTrim
TbVTrim out -> in0 VPDoneM"""
if oldb in src:
    src = src.replace(oldb, """TbVJsonKick out -> release RawPieceL
TokValL out -> in VtTrim
VtTrim out -> value RawPieceL
RawPieceL out -> value VOutL
QuotePieceL out -> value VOutL
RawPieceL out -> in TbPieceDone
QuotePieceL out -> in TbPieceDone
TbPieceDone out -> in TbKeepKick""")
oldc = """SEtrue yes -> in1 VPDoneM
SEfalse yes -> in2 VPDoneM
SEnull yes -> in3 VPDoneM
SEnull no -> in TbVNoLit
TbVNoLit out -> trigger ErrVNoLitC
ErrVNoLitC out -> in3 ErrM"""
if oldc in src:
    src = src.replace(oldc, """SEtrue yes -> release RawPieceL
SEfalse yes -> release RawPieceL
SEnull yes -> release RawPieceL
SEnull no -> in TbVNoLit
TbVNoLit out -> release QuotePieceL""")
oldd = """TbOpEqKick out -> release VOutL
VOutL out -> v1 OpEqFmt"""
if oldd in src:
    src = src.replace(oldd, """TbOpEqKick out -> release ExpPieceL
ExpPieceL out -> v1 OpEqFmt""")
# KndL (the kind-dispatch latch) never had a value source
if "TokKindL out -> value KndL" not in src:
    src = src.replace("TbVKick out -> release KndL", """TbVKick out -> release KndL
TokKindL out -> value KndL""")
# Verbatim piece = the raw operand text itself (Str) for json tokens and
# literals; the Scan token Bytes path via VtTrim cannot convert Bytes->Str
oldvr = """TokValL out -> in VtTrim
VtTrim out -> value RawPieceL"""
if oldvr in src:
    src = src.replace(oldvr, "VRawL out -> value RawPieceL")
open('graphs/recparse2.fbp','w').write(src)
EOF
python3 tools/genchains.py >> graphs/recparse2.fbp
node tools/fbp2json.mjs graphs/recparse2.fbp
python3 tools/portcheck.py
g++ -std=c++17 -g -I src -I build/_deps/arduinojson-src/src \
    -DMICROFLO_NODE_LIMIT=768 -DMICROFLO_EDGE_LIMIT=1024 -DMICROFLO_MESSAGE_LIMIT=8192 \
    tools/recparse.cpp build/libMicroFlo.a -o /tmp/recparse2_g
echo "recparse2 built: /tmp/recparse2_g"
