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
    # the close's resume must not re-fire the append: the send's own VP path
    # appends; the close's step-close chain flushes SendsJ at the boundary
    src = src.replace(oldap2, """# --- Send: the append path -------------------------------------------------------
VPDoneM out -> in TbKeepKick""")
oldnc = """OrClose out -> in NotClose
NotClose out -> open GateKeep"""
if oldnc in src:
    src = src.replace(oldnc, "# append moved to the VP completion (GateKeep removed)")
# port piece: the quote latches early (at the membership release); PortPieceL
# feeds only the stepPorts Concat, released once per append
if "PVPortL out -> value PortPieceL" not in src:
    src = src.replace("TbKeepKick out -> release PVPortL", """PVPortL out -> value PortPieceL
PortPieceL out -> in JQsp""")
if "JQsp out -> value PortQuotedL" not in src:
    src = src.replace("JQsp out -> in SendsJ", "JQsp out -> value PortQuotedL", 1)
if "TbKeepKick2 out -> release PortPieceL" not in src:
    src = src.replace("TbKeepKick out -> trigger ColonSpaceC", """TbKeepKick2 out -> release PortPieceL
TbKeepKick out -> in TbKeepKick2""")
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
# The EVS pump must fire after the text latches: D1 outruns D1r, so pump
# from D1r (same event as the text latch, text edge first)
oldEVS = """D1r out3 -> text EVS
D1 out3 -> next EVS
D1 out3 -> in TbEVReset"""
if oldEVS in src:
    src = src.replace(oldEVS, """D1r out3 -> text EVS
D1r out3 -> next EVS
D1 out3 -> in TbEVReset""")
# EVFlagCntL starts unlatched so the first expect field's release emits nothing
if "0 -> value EVFlagCntL" not in src:
    src = src.replace("0 -> threshold EVFlagCmp", """0 -> threshold EVFlagCmp
0 -> value EVFlagCntL""")
# The port/payload gates must pass the split field, not the pump bang
oldGP = """TbEVFBang out -> in GateEVPort
TbEVFBang out -> in GateEVPay
TbEVFBang out -> next EVS"""
if oldGP in src:
    src = src.replace(oldGP, """EVS field -> in GateEVPort
EVS field -> in GateEVPay
TbEVFBang out -> next EVS""")
# Expect port/payload split: replace the count-latch race with a per-line
# Toggle (mirrors the send path's TogglePVR machinery)
oldCnt = """EVS field -> in TbEVF
TbEVF out -> release EVFlagCntL
EVFlagCntL out -> value EVFlagCmp
EVFlagCntL out -> in TbEVFBang
EVFlagCmp equal -> open GateEVPort
EVFlagCmp above -> open GateEVPay
GateEVPort out -> value EVPortL
GateEVPort out -> in TbEVPortTaken
TbEVPortTaken out -> trigger EVTakenKeyC
EVTakenKeyC out -> key CountEVTaken
CountEVTaken count -> value EVFlagCntL"""
if oldCnt not in src:
    oldCnt = """EVS field -> in TbEVF
TbEVF out -> release EVFlagCntL
EVFlagCntL out -> value EVFlagCmp
EVFlagCntL out -> in TbEVFBang
EVS field -> in GateEVPort
EVS field -> in GateEVPay
TbEVFBang out -> next EVS
EVFlagCmp equal -> open GateEVPort
EVFlagCmp above -> open GateEVPay
GateEVPort out -> value EVPortL
GateEVPort out -> in TbEVPortTaken
TbEVPortTaken out -> trigger EVTakenKeyC
EVTakenKeyC out -> key CountEVTaken
CountEVTaken count -> value EVFlagCntL"""
if oldCnt in src:
    src = src.replace(oldCnt, """EVS field -> in TbEVF
TbEVF out -> in ToggleEVR
TbEVFBang out -> next EVS
EVS field -> in GateEVPort
EVS field -> in GateEVPay
ToggleEVR out -> open GateEVPay
NotEVRMode out -> open GateEVPort
GateEVPort out -> value EVPortL""")
    src = src.replace("TbEVReset out -> trigger EVEmpC", """TbEVReset out -> trigger EVEmpC
TbEVReset out -> trigger EVFalseC
EVFalseC out -> value EVFalseB
EVFalseB match -> start ToggleEVR""")
    src = src.replace("GateEVPort(flow/Gate)", """ToggleEVR(logic/Toggle)
NotEVRMode(logic/Not)
EVFalseC(flow/Const)
EVFalseB(math/StrEqual)
GateEVPort(flow/Gate)""")
    src = src.replace("'' -> value EVEmpC", """'' -> value EVEmpC
'' -> value EVFalseC
'' -> expected EVFalseB""")
# The literal chain must fire only when the ident kind releases TokValL
# (per-token release made it fire for every token, incl. json)
oldLC = """SEtrue yes -> in1 VPDoneM
SEfalse yes -> in2 VPDoneM
SEnull yes -> in3 VPDoneM
SEnull no -> in TbVNoLit
TbVNoLit out -> trigger ErrVNoLitC
ErrVNoLitC out -> in3 ErrM"""
if oldLC in src:
    src = src.replace(oldLC, """SEtrue yes -> release RawPieceL
SEfalse yes -> release RawPieceL
SEnull yes -> release RawPieceL
SEnull no -> in TbVNoLit
TbVNoLit out -> release QuotePieceL""")
if "SEend no -> release TokValL" in src:
    src = src.replace("SEend no -> release TokValL", "# TokValL releases only inside the ident path now")
# --- Op dispatch: chain the three Dispatch stages by rest, default after all ---
olddsp = """DispOp1 index -> in TbOpP1
DispOp1 index -> index DOp1
TbOpP1 out -> release OpRestL1
DispOp1 rest -> value OpRestL1
OpRestL1 out -> value DispOp2
DispOp1 none -> value OpRestL2
DispOp1 none -> in TbOpNoneKick
TbOpNoneKick out -> value DispOp2
DispOp2 index -> in TbOpP2
DispOp2 index -> index DOp2
TbOpP2 out -> release OpRestL2
DispOp2 none -> in TbOpNoneKick
TbOpNoneKick out -> release OpNoneL
OpRestL2 out -> value SEbracket
OpNoneL out -> value SEbracket"""
if olddsp in src:
    src = src.replace(olddsp, """DispOp1 index -> index DOp1
DispOp1 rest -> value DispOp2
DispOp2 index -> index DOp2
DispOp2 rest -> value DispOp3
DispOp3 index -> index DOp3
DispOp3 rest -> value SEbracket""")
    src = src.replace("'equals |approx |above |below ' -> table DispOp1", """'equals |approx |above |below ' -> table DispOp1
'type |contains |haveKeys |includeKeys ' -> table DispOp2
'noterror|envelope |path ' -> table DispOp3""")
    src = src.replace("DispOp2(text/Dispatch)", """DispOp2(text/Dispatch)
DispOp3(text/Dispatch)""")
if "DOp3(flow/Demux)" not in src:
    src = src.replace("DOp2(flow/Demux)", "DOp2(flow/Demux)\nDOp3(flow/Demux)")
# Remove the legacy per-op Format machinery now that GenOpFmt handles all ops
oldle = """OpEqC out -> template OpEqFmt
GateEquals out -> in TbOpEqKick
TbOpEqKick out -> release ExpPieceL
ExpPieceL out -> v1 OpEqFmt
TbOpEqKick out -> go OpEqFmt
OpEqFmt out -> in GroupJ
OpEqFmt out -> in TbOpDone"""
if oldle in src:
    src = src.replace(oldle, "# the shared GenOpFmt replaces the legacy per-op formats")
for old in ["GateEquals out -> template OpEqFmt",
            "OpAbC out -> template OpAbFmt", "OpBeC out -> template OpBeFmt",
            "OpCoC out -> template OpCoFmt", "OpTyC out -> template OpTyFmt"]:
    src = src.replace(old, "# legacy template edge removed")
for old in ["OpAbFmt out -> in GroupJ", "OpAbFmt out -> in TbOpDone",
            "OpBeFmt out -> in GroupJ", "OpBeFmt out -> in TbOpDone",
            "OpCoFmt out -> in GroupJ", "OpCoFmt out -> in TbOpDone",
            "OpTyFmt out -> in GroupJ", "OpTyFmt out -> in TbOpDone",
            "ApproxFmt out -> in GroupJ"]:
    src = src.replace(old, "")
# the old kick relays feeding the removed formats
for old in ["TbVQ2 out -> go OpAbFmt", "TbOpBeQ out -> go OpBeFmt",
            "TbTypeQ out -> go OpTyFmt", "TbOpCoQ out -> go OpCoFmt",
            "TbOpEqKick out -> release ExpPieceL", "ExpPieceL out -> v1 OpEqFmt",
            "TbOpEqKick out -> go OpEqFmt"]:
    src = src.replace(old, "# legacy kick removed")
# EOF flag: a latched Bool read at every case reset (not just at EOF)
if "TbCaseResetDone out -> release EofFlagL" not in src:
    src = src.replace("EofTrueB match -> value EofFlagL", """EofTrueB match -> value EofFlagL
EofFalseB match -> value EofFlagL
TbCaseResetDone out -> release EofFlagL""")
    src = src.replace("EofTrueB match -> in NotEof", """EofFlagL out -> in NotEof
EofFlagL out -> open GateEofInit
EofFlagL out -> open GateEofSuite""")
if "TbInitKick2 out -> trigger EofFalseKs" not in src:
    src = src.replace("EofTrueB match -> value EofFlagL", """EofTrueB match -> value EofFlagL
TbInitKick2 out -> trigger EofFalseKs
TbCaseResetDone out -> trigger EofFalseKs
EofFalseKs out -> value EofFalseB
EofFalseB match -> value EofFlagL""")
if "TbResetRelay(flow/ToBang)" not in src:
    src = src.replace("NotEof(logic/Not)", "TbResetRelay(flow/ToBang)\nNotEof(logic/Not)")
while "TbCaseResetDone out -> in GateEofInit\nTbCaseResetDone out -> in GateEofSuite" in src:
    src = src.replace("TbCaseResetDone out -> in GateEofInit\nTbCaseResetDone out -> in GateEofSuite", "")
if "TbCaseResetDone out -> in TbResetRelay" not in src:
    src = src.replace("TbCaseResetDone out -> release EofFlagL", """TbCaseResetDone out -> release EofFlagL
TbCaseResetDone out -> in TbResetRelay
TbResetRelay out -> in GateEofInit
TbResetRelay out -> in GateEofSuite""")
if "TbResetRelay2(flow/ToBang)" not in src:
    src = src.replace("TbResetRelay(flow/ToBang)", "TbResetRelay(flow/ToBang)\nTbResetRelay2(flow/ToBang)")
    src = src.replace("TbResetRelay out -> in GateEofInit\nTbResetRelay out -> in GateEofSuite", """TbResetRelay out -> in TbResetRelay2
TbResetRelay2 out -> in GateEofInit
TbResetRelay2 out -> in GateEofSuite""")
if "TbResetRelay2(flow/ToBang)" not in src:
    src = src.replace("TbResetRelay(flow/ToBang)", "TbResetRelay(flow/ToBang)\nTbResetRelay2(flow/ToBang)")
    src = src.replace("TbResetRelay out -> in GateEofInit\nTbResetRelay out -> in GateEofSuite", """TbResetRelay out -> in TbResetRelay2
TbResetRelay2 out -> in GateEofInit
TbResetRelay2 out -> in GateEofSuite""")
# The VP runs on the dispatch rest (the operand after the op, or the whole
# payload when none); the Demuxes route the operand to the op kickers
if "DispOp3 rest -> value VRawL" not in src:
    src = src.replace("EVPayL out -> value VRawL", "DispOp3 rest -> value VRawL")
    src = src.replace("DispOp2 rest -> value DispOp3", """DispOp1 rest -> in DOp1
DispOp2 rest -> in DOp2
DispOp2 rest -> value DispOp3
DispOp3 rest -> in DOp3""")
# The dispatch chain proceeds only when no op matched
for old in ["DispOp1 rest -> value DispOp2", "DispOp2 rest -> value DispOp3"]:
    src = src.replace(old, "")
if "DispOp1 none -> value DispOp2" not in src:
    src = src.replace("DispOp1 index -> index DOp1", """DispOp1 index -> index DOp1
DispOp1 none -> value DispOp2
DispOp2 none -> value DispOp3""")
# The none path must carry the rest through a latch, not a Bang
for n in ["DispOp1", "DispOp2", "DispOp3"]:
    src = src.replace(f"{n} none -> value DispOp2", f"# chain via rest latch below")
src = src.replace("DispOp1 none -> value DispOp3", "# chain via rest latch below")
src = src.replace("DispOp2 none -> value DispOp3", "# chain via rest latch below")
if "Rest1L(flow/Latch)" not in src:
    src = src.replace("DOp3(flow/Demux)", """Rest1L(flow/Latch)
Rest2L(flow/Latch)
Rest3L(flow/Latch)
DOp3(flow/Demux)""")
    src = src.replace("DispOp1 index -> index DOp1", """DispOp1 rest -> value Rest1L
DispOp1 none -> release Rest1L
Rest1L out -> value DispOp2
DispOp1 index -> index DOp1""")
    src = src.replace("DispOp2 index -> index DOp2", """DispOp2 rest -> value Rest2L
DispOp2 none -> release Rest2L
Rest2L out -> value DispOp3
DispOp2 index -> index DOp2""")
    src = src.replace("DispOp3 index -> index DOp3", """DispOp3 rest -> value Rest3L
DispOp3 none -> release Rest3L
Rest3L out -> value SEbracket
DispOp3 index -> index DOp3""")
    src = src.replace("DispOp3 rest -> value SEbracket", "# SEbracket fed via Rest3L")
if "TbNone1(flow/ToBang)" not in src:
    src = src.replace("Rest3L(flow/Latch)", """Rest3L(flow/Latch)
TbNone1(flow/ToBang)
TbNone2(flow/ToBang)
TbNone3(flow/ToBang)""")
    src = src.replace("DispOp1 none -> release Rest1L", "DispOp1 none -> in TbNone1\nTbNone1 out -> release Rest1L")
    src = src.replace("DispOp2 none -> release Rest2L", "DispOp2 none -> in TbNone2\nTbNone2 out -> release Rest2L")
    src = src.replace("DispOp3 none -> release Rest3L", "DispOp3 none -> in TbNone3\nTbNone3 out -> release Rest3L")
# --- Op routes: latch the operand into VRawL and kick the VP per route;
# safe out-of-range Demux index at each expect line start kills stale routes
if "IdxSafeC(flow/Const)" not in src:
    src = src.replace("DOp3(flow/Demux)", """DOp3(flow/Demux)
IdxSafeC(flow/Const)""")
    src = src.replace("'' -> value EVEmpC", """'' -> value EVEmpC
99 -> value IdxSafeC""")
    src = src.replace("TbEVReset out -> trigger EVEmpC", """TbEVReset out -> trigger EVEmpC
TbEVReset out -> trigger IdxSafeC
IdxSafeC out -> index DOp1
IdxSafeC out -> index DOp2
IdxSafeC out -> index DOp3""")
# above: replace the legacy kick relays with operand latch + VP kick
oldAb = """DOp1 out2 -> release VRawL
OpRestL1 out -> value VRawL
DOp1 out2 -> in TbAbKick
TbAbKick out -> release OpRestL1
OpRestL1 out -> in TbAbKick2
TbAbKick2 out -> release VRawL
OpRestL1 out -> value VRawL
DOp1 out2 -> in TbAbGo
TbAbGo out -> release OpSelL
TbAbGo out -> trigger OpAbC
# legacy template edge removed
VRawL out -> value VRawL2
VRawL2 out -> in TbVPGo2
TbVPGo2 out -> release VRawL
VRawL out -> in JQvAb
JQvAb out -> v1 OpAbFmt
JQvAb out -> in TbVQ2
# legacy kick removed"""
if oldAb in src:
    src = src.replace(oldAb, """DOp1 out2 -> value VRawL
DOp1 out2 -> in TbAbGo
TbAbGo out -> trigger OpAbC
OpAbC out -> value OpNameL
DOp1 out2 -> in TbVPGo""")
# below
oldBe = """DOp1 out3 -> in TbOpBeGo
TbOpBeGo out -> trigger OpBeC
OpBeC out -> value OpNameL
OpRestL1 out -> value OpBeKickL
TbOpBeKick out -> release OpBeKickL
OpBeKickL out -> value VRawL
TbOpBeGo out -> release OpSelL
VRawL out -> in JQvBe
JQvBe out -> value OpBeL
TbOpBeQ out -> v1 OpBeFmt
# legacy kick removed"""
if oldBe in src:
    src = src.replace(oldBe, """DOp1 out3 -> value VRawL
DOp1 out3 -> in TbOpBeGo
TbOpBeGo out -> trigger OpBeC
OpBeC out -> value OpNameL
DOp1 out3 -> in TbVPGo""")
# type
oldTy = """DOp2 out0 -> in TbTypeKick
TbTypeKick out -> trigger OpTyC
OpTyC out -> value OpNameL
TbTypeKick out -> release OpRestL2
OpRestL2 out -> in TypeQuote
TypeQuote out -> value OpTyL
TbTypeQ out -> v1 OpTyFmt
# legacy kick removed"""
if oldTy in src:
    src = src.replace(oldTy, """DOp2 out0 -> value VRawL
DOp2 out0 -> in TbTypeKick
TbTypeKick out -> trigger OpTyC
OpTyC out -> value OpNameL
DOp2 out0 -> in TbVPGo""")
# contains
oldCo = """DOp2 out1 -> in TbOpCoGo
TbOpCoGo out -> trigger OpCoC
OpCoC out -> value OpNameL
OpRestL2 out -> value OpCoKickL
TbOpCoKick out -> release OpCoKickL
OpCoKickL out -> value VRawL
TbOpCoGo out -> release VRawL
VRawL out -> in JQvCo
JQvCo out -> value OpCoL
TbOpCoQ out -> v1 OpCoFmt
# legacy kick removed"""
if oldCo in src:
    src = src.replace(oldCo, """DOp2 out1 -> value VRawL
DOp2 out1 -> in TbOpCoGo
TbOpCoGo out -> trigger OpCoC
OpCoC out -> value OpNameL
DOp2 out1 -> in TbVPGo""")
# approx: drop the stale VRawL release (the operand goes to ApproxDelim only)
src = src.replace("DOp1 out1 -> release VRawL\nOpRestL1 out -> value VRawL\nDOp1 out1 -> in TbApproxKick",
                  "DOp1 out1 -> in TbApproxKick")
# approx: the operand latch never had a value edge and the delimiter was
# never latched; the epsilon needs a second Split field with parity-selective
# release (Toggle flips FALSE/TRUE per field), and the go fires from the
# epsilon release instead of a third next kick's done
oldApprox = """DOp1 out1 -> in TbApproxKick
TbApproxKick out -> release OpRestL1
OpRestL1 out -> text ApproxDelim
TbApproxKick out -> next ApproxDelim
ApproxDelim field -> value AppVL
ApproxDelim field -> in TbAppF
TbAppF out -> release AppVL
AppVL out -> v1 ApproxFmt
ApproxDelim field -> value AppEL
ApproxDelim field -> in TbAppF2
TbAppF2 out -> release AppEL
AppEL out -> v2 ApproxFmt
ApproxDelim done -> in TbAppGo
TbAppGo out -> go ApproxFmt"""
if oldApprox in src:
    src = src.replace(oldApprox, """DOp1 out1 -> value OpRestL1
DOp1 out1 -> in TbApproxKick
TbApproxKick out -> release OpRestL1
OpRestL1 out -> text ApproxDelim
' +' -> delim ApproxDelim
OpRestL1 out -> text ApproxDelimE
OpRestL1 out -> in TbSplitGo
TbSplitGo out -> next ApproxDelim
ApproxDelim field -> v1 ApproxFmt
ApproxDelim field -> delim ApproxDelimE
ApproxDelim field -> in TbFieldB
TbFieldB out -> in TbNext2
TbNext2 out -> next ApproxDelimE
ApproxDelimE field -> in TrimE
'/ +/-' -> chars TrimE
TrimE out -> v2 ApproxFmt
TrimE out -> in TbAppGo
TbAppGo out -> go ApproxFmt""")
    src = src.replace("TbAppF2(flow/ToBang)", """TbFieldB(flow/ToBang)
ApproxDelimE(text/Split)
TrimE(text/Trim)
TbNext2(flow/ToBang)
TbSplitGo(flow/ToBang)""")
if "DOp1 out0 -> value VRawL" not in src:
    src = src.replace("DOp1 out2 -> value VRawL", """DOp1 out0 -> value VRawL
DOp1 out0 -> in TbEqKick
TbEqKick out -> trigger OpEqC
OpEqC out -> value OpNameL
DOp1 out0 -> in TbVPGo
DOp1 out2 -> value VRawL""")
    src = src.replace("TbApproxKick(flow/ToBang)", "TbApproxKick(flow/ToBang)\nTbEqKick(flow/ToBang)")
    # the equals op's orphan Format (superseded by the shared GenOpFmt)
    src = src.replace("OpEqC out -> template OpEqFmt\n", "")
    src = src.replace("OpEqFmt out -> in GroupJ\n", "")
# approx piece must reach the group join like every other op's piece
if "ApproxFmt out -> in GroupJ" not in src:
    src = src.replace("ApproxFmt out -> in TbOpDone", """ApproxFmt out -> in GroupJ
ApproxFmt out -> in TbOpDone""")
# none path: the VP kicks from the equals default (after the operand settles),
# never from the raw payload release
oldNone = "DispOp3 rest -> value VRawL\nEVPayL out -> in TbVPGo"
if oldNone in src:
    src = src.replace(oldNone, """DispOp3 rest -> value VRawL
GateEquals out -> in TbVPGo""")
# The chained kind check fed SEident.value a Bang; route the kind through a
# release-latch so SEident evaluates on the kind string, only when not json
if "KndIdentL(flow/Latch)" not in src:
    src = src.replace("KndL(flow/Latch)", "KndL(flow/Latch)\nKndIdentL(flow/Latch)")
    src = src.replace("SEjson no -> value SEident", """SEjson no -> release KndIdentL
KndL out -> value KndIdentL
KndIdentL out -> value SEident""")
# The literal-chain fallthrough quotes the token instead of erroring
oldFall = """SEnull no -> in TbVNoLit
TbVNoLit out -> trigger ErrVNoLitC
ErrVNoLitC out -> in3 ErrM"""
if oldFall in src:
    src = src.replace(oldFall, """SEnull no -> in TbVNoLit
TbVNoLit out -> release QuotePieceL""")
while "'unknown literal in operand' -> value ErrVNoLitC" in src:
    src = src.replace("'unknown literal in operand' -> value ErrVNoLitC", "")
# The go must fire after the piece latch settles (VOutL.out lands one pass
# after the release), so relay it through one extra stage
if "TbOpKick2(flow/ToBang)" not in src:
    src = src.replace("TbOpKick(flow/ToBang)", "TbOpKick(flow/ToBang)\nTbOpKick2(flow/ToBang)")
    src = src.replace("TbOpKick out -> go GenOpFmt", """TbOpKick out -> in TbOpKick2
TbOpKick2 out -> go GenOpFmt""")
# Blank/comment lines complete via TbUnknownRelay; pump the next line
if "TbUnknownRelay out -> in TbCasePump" not in src:
    src = src.replace("RecL3 out -> in TbUnknownRelay", """RecL3 out -> in TbUnknownRelay
TbUnknownRelay out -> in TbCasePump""")
# The expect line-start block must keep the EVPortL release (the group
# machinery keys off it); an earlier rewrite of this fan-out dropped it
if "TbECaseGo out -> release EVPortL" not in src:
    src = src.replace("TbECaseGo out -> trigger SendFalseC", """TbECaseGo out -> release EVPortL
TbECaseGo out -> trigger SendFalseC""")
# The toggle start must be FALSE (port mode first): the false-bool idiom
# needs value 'x' vs expected '' (an empty-vs-empty StrEqual is TRUE)
if "'x' -> value EVFalseC" not in src:
    src = src.replace("'' -> value EVFalseC", "'x' -> value EVFalseC")
# Delay the expect payload's first split field until the toggle start settles
if "TbEVPump2(flow/ToBang)" not in src:
    src = src.replace("TbEVF2(flow/ToBang)", """TbEVPump1(flow/ToBang)
TbEVPump2(flow/ToBang)
TbEVPump3(flow/ToBang)
TbEVF2(flow/ToBang)""")
    src = src.replace("D1r out3 -> next EVS", """D1r out3 -> in TbEVPump1
TbEVPump1 out -> in TbEVPump2
TbEVPump2 out -> in TbEVPump3
TbEVPump3 out -> next EVS""")
# The line-start reset must also re-latch the port/payload gate opens
# (the Toggle only emits on flips, not on start)
if "EVFalseB match -> in NotEVRMode" not in src:
    src = src.replace("EVFalseB match -> start ToggleEVR", """EVFalseB match -> start ToggleEVR
EVFalseB match -> in NotEVRMode""")
if "ToggleEVR out -> in NotEVRMode" not in src:
    src = src.replace("ToggleEVR out -> open GateEVPay", """ToggleEVR out -> open GateEVPay
ToggleEVR out -> in NotEVRMode""")
# The group decision must not re-release EVPayL (the dispatch already ran
# from the first release; the re-release double-runs it)
if "TbOpGo out -> release EVPayL" in src:
    src = src.replace("TbOpGo out -> release EVPayL", "# dispatch runs once per line now")
# The per-suite case comma must precede the case object in CasesJ: fire the
# comma decision at the close start (CasesRecL holds the PRE-close count)
oldCC = """StateL out -> value CasesRecL
TbCaseFlush2 out -> trigger IncOneC2
TbCaseFlush2 out -> release CasesRecL
CasesRecL out -> record SetCases
CasesRecL out -> record GetCases
CasesRecL out -> record GetCases2
GetCases value -> a CaseAdd
IncOneC2 out -> b CaseAdd
CaseAdd out -> value SetCases
GetCases2 value -> value CaseCommaCmp
GetCases2 value -> in TbCaseCommaBang
CaseCommaCmp above -> open GateCaseComma
TbCaseCommaBang out -> in TbCaseCommaBang2
TbCaseCommaBang2 out -> in GateCaseComma
GateCaseComma out -> trigger CaseCommaC
CaseCommaC out -> in CasesJ"""
newCC = """StateL out -> value CasesRecL
TbCaseCloseDone out -> release CasesRecL
CasesRecL out -> record GetCases2
GetCases2 value -> value CaseCommaCmp
GetCases2 value -> in TbCaseCommaBang
CaseCommaCmp above -> open GateCaseComma
TbCaseCommaBang out -> in TbCaseCommaBang2
TbCaseCommaBang2 out -> in GateCaseComma
GateCaseComma out -> trigger CaseCommaC
CaseCommaC out -> in CasesJ
TbCaseFlush2 out -> trigger IncOneC2
TbCaseFlush2 out -> release CasesRecL
CasesRecL out -> record SetCases
CasesRecL out -> record GetCases
GetCases value -> a CaseAdd
IncOneC2 out -> b CaseAdd
CaseAdd out -> value SetCases"""
if oldCC in src:
    src = src.replace(oldCC, newCC)
if "SetStepPorts record -> value StateL" not in src:
    src = src.replace("SetStepPorts record -> release StateL", """SetStepPorts record -> value StateL
SetStepPorts record -> release StateL""")
# The close decision must only fire during send-line processing: the
# membership loop spuriously runs on every StateL release (blank lines,
# op-dones), and closing there resets stepPorts and emits stray steps.
# Gate TbCloseBang behind SendLineL, read at decision time; clear the flag
# at every line start via TbLineDone.
if "LineFalseC(flow/Const)" not in src:
    src = src.replace("SendTrueC(flow/Const)", """SendTrueC(flow/Const)
LineFalseC(flow/Const)
LineFalseB(math/StrEqual)
GateSDec(flow/Gate)
TbMDoneRelay(flow/ToBang)
TbMDoneRelay2(flow/ToBang)""")
    src = src.replace("'x' -> value SendTrueC", """'x' -> value SendTrueC
'x' -> value LineFalseC
'' -> expected LineFalseB""")
    src = src.replace("TbLineDone out -> release StateL", """TbLineDone out -> release StateL
TbLineDone out -> trigger LineFalseC
LineFalseC out -> value LineFalseB
LineFalseB match -> value SendLineL""")
    src = src.replace("TbMDone out -> in TbCloseBang", """TbMDone out -> release SendLineL
SendLineL out -> open GateSDec
TbMDone out -> in TbMDoneRelay
TbMDoneRelay out -> in TbMDoneRelay2
TbMDoneRelay2 out -> in GateSDec
GateSDec out -> in TbCloseBang""")
# Case reset: clear the step machinery (stepPorts, hasExpect, grpPort,
# grpSecond) before the case init reads the state
if "SetStepPortsE(msg/SetField)" not in src:
    src = src.replace("SetCNameE(msg/SetField)", """SetCNameE(msg/SetField)
SetStepPortsE(msg/SetField)
SetHasExpectE(msg/SetField)
SetGrpPortE(msg/SetField)
SetGrpSecondE(msg/SetField)
HasExpFalseC(flow/Const)
HasExpFalseB(math/StrEqual)
GrpSecFalseC(flow/Const)
GrpSecFalseB(math/StrEqual)""", 1)
    src = src.replace("'cname' -> key SetCNameE", """'cname' -> key SetCNameE
'stepPorts' -> key SetStepPortsE
'hasExpect' -> key SetHasExpectE
'grpPort' -> key SetGrpPortE
'grpSecond' -> key SetGrpSecondE
'' -> value SetStepPortsE
'' -> value SetGrpPortE
'x' -> value HasExpFalseC
'' -> expected HasExpFalseB
'x' -> value GrpSecFalseC
'' -> expected GrpSecFalseB""")
    src = src.replace("TbCaseResetDone out -> in GateEofInit", """TbCaseResetDone out -> release StateL
StateL out -> record SetStepPortsE
'' -> value SetStepPortsE
SetStepPortsE record -> record SetHasExpectE
TbCaseResetDone out -> trigger HasExpFalseC
HasExpFalseC out -> value HasExpFalseB
HasExpFalseB match -> value SetHasExpectE
SetHasExpectE record -> record SetGrpPortE
'' -> value SetGrpPortE
SetGrpPortE record -> record SetGrpSecondE
TbCaseResetDone out -> trigger GrpSecFalseC
GrpSecFalseC out -> value GrpSecFalseB
GrpSecFalseB match -> value SetGrpSecondE
SetGrpSecondE record -> value StateL
SetGrpSecondE record -> release StateL
TbCaseResetDone out -> in GateEofInit""")
src = src.replace("SetGrpSecondE(msg/SetField)", """SetGrpSecondE(msg/SetField)
StepPortsEmptyC(flow/Const)
GrpPortEmptyEC(flow/Const)""")
src = src.replace("'' -> value SetStepPortsE", "")
src = src.replace("'' -> value SetGrpPortE", "")
src = src.replace("TbCaseResetDone out -> release StateL", """TbCaseResetDone out -> release StateL
TbCaseResetDone out -> trigger StepPortsEmptyC
StepPortsEmptyC out -> value SetStepPortsE
TbCaseResetDone out -> trigger GrpPortEmptyEC
GrpPortEmptyEC out -> value SetGrpPortE""")
src = src.replace("TbCaseFlush2 out -> release CasesRecL", "# count read once, at the close start")
# CaseAdd's increment is constant: latch it via IIP instead of a late kick
src = src.replace("IncOneC2 out -> b CaseAdd", "")
src = src.replace("TbCaseFlush2 out -> trigger IncOneC2", "# increment via IIP")
if "1 -> b CaseAdd" not in src:
    src = src.replace("'cases' -> key SetCases", """'cases' -> key SetCases
1 -> b CaseAdd""")
if "StrEqM match -> a OrSeen" not in src:
    src = src.replace("StrEqM yes -> a OrSeen", "StrEqM match -> a OrSeen")
# The R-chain's own state writes re-run the membership loop with the seen
# latch still set -> the close fires again forever. Clear SeenL when the
# step close completes.
if "SeenClrC(flow/Const)" not in src:
    src = src.replace("TbR6B(math/StrEqual)", """SeenClrC(flow/Const)
SeenClrB(math/StrEqual)
TbR6B(math/StrEqual)""")
    src = src.replace("'x' -> value OpTrueC", """'x' -> value OpTrueC
'x' -> value SeenClrC
'' -> expected SeenClrB""")
    src = src.replace("TbSCDone out -> in GateKickCont", """TbSCDone out -> trigger SeenClrC
SeenClrC out -> value SeenClrB
SeenClrB match -> value SeenL
TbSCDone out -> in GateKickCont""")
# The close decision fires once per send line: a pending latch armed at the
# membership read, disarmed at the close kick, gating TbMDone's bang.
if "MemPendingL(flow/Latch)" not in src:
    src = src.replace("LineFalseC(flow/Const)", """LineFalseC(flow/Const)
MemArmC(flow/Const)
MemArmB(math/StrEqual)
MemPendingL(flow/Latch)
MemFalseC(flow/Const)
MemFalseB(math/StrEqual)""")
    src = src.replace("'x' -> value LineFalseC", """'x' -> value LineFalseC
'x' -> value MemArmC
'x' -> expected MemArmB
'x' -> value MemFalseC
'' -> expected MemFalseB""")
    src = src.replace("TbSendGo2 out -> release StateL", """TbSendGo2 out -> release StateL
TbSendGo2 out -> trigger MemArmC
MemArmC out -> value MemArmB
MemArmB match -> value MemPendingL""")
    src = src.replace("TbMDone out -> release SendLineL", """TbMDone out -> release MemPendingL
MemPendingL out -> open GateSDec
TbMDone out -> release SendLineL""")
    src = src.replace("TbCloseBang out -> in GateClose", """TbCloseBang out -> trigger MemFalseC
MemFalseC out -> value MemFalseB
MemFalseB match -> value MemPendingL
TbCloseBang out -> in GateClose""")
src = src.replace("SendLineL out -> open GateSDec", "# close decision keyed on MemPendingL alone")
# Disarm the close-pending flag at every line completion (not only at the
# close kick): no-close send lines and expect/blank lines must not close.
if "TbLineDone out -> trigger MemFalseC" not in src:
    src = src.replace("TbLineDone out -> trigger LineFalseC", """TbLineDone out -> trigger LineFalseC
TbLineDone out -> trigger MemFalseC""")
# Clear the seen latch at every line start (stale 'seen' fires the close
# on lines that never matched)
if "TbLineDone out -> trigger SeenClrC" not in src:
    src = src.replace("TbLineDone out -> trigger MemFalseC", """TbLineDone out -> trigger MemFalseC
TbLineDone out -> trigger SeenClrC""")
# The membership loop must run once per send line: pump it from the read
# kick via relays (the text settles first), not from every StateL release.
oldpump2 = """GetStepPorts value -> text SplitM
GetStepPorts value -> next SplitM"""
if oldpump2 in src:
    src = src.replace(oldpump2, "GetStepPorts value -> text SplitM")
if "TbMemPump1(flow/ToBang)" not in src:
    src = src.replace("TbEVPump1(flow/ToBang)", """TbMemPump1(flow/ToBang)
TbMemPump2(flow/ToBang)
TbMemPump3(flow/ToBang)
TbEVPump1(flow/ToBang)""")
    src = src.replace("TbSendGo2 out -> trigger MemArmC", """TbSendGo2 out -> in TbMemPump1
TbMemPump1 out -> in TbMemPump2
TbMemPump2 out -> in TbMemPump3
TbMemPump3 out -> next SplitM
TbSendGo2 out -> trigger MemArmC""")
# Close-vs-append: when the close kicks, the direct append (at the VP
# completion) must not fire; the post-close append (GateKickResume ->
# TbKeepKick) owns it. Serial gates: Not(CloseL) then SendLineL.
if "CloseL(flow/Latch)" not in src:
    src = src.replace("MemFalseC(flow/Const)", """MemFalseC(flow/Const)
CloseL(flow/Latch)
CloseGoC(flow/Const)
CloseGoB(math/StrEqual)
NotCloseGo(logic/Not)
GateKeepBlock(flow/Gate)
TbPieceDone3(flow/ToBang)
TbPieceDone4(flow/ToBang)""")
    src = src.replace("'x' -> value MemFalseC", """'x' -> value MemFalseC
'x' -> value CloseGoC
'x' -> expected CloseGoB""")
    src = src.replace("TbCloseBang out -> trigger MemFalseC", """GateClose out -> trigger CloseGoC
CloseGoC out -> value CloseGoB
CloseGoB match -> value CloseL""")
    src = src.replace("LineFalseB match -> value SendLineL", """LineFalseB match -> value SendLineL
LineFalseB match -> value CloseL""")
    src = src.replace("TbPieceDone out -> release SendLineL", """TbPieceDone out -> release CloseL
TbPieceDone out -> release SendLineL""")
    src = src.replace("TbPieceDone2 out -> in GateKeepSend", """TbPieceDone2 out -> in TbPieceDone3
TbPieceDone3 out -> in TbPieceDone4
TbPieceDone4 out -> in GateKeepBlock
CloseL out -> in NotCloseGo
NotCloseGo out -> open GateKeepBlock
GateKeepBlock out -> in GateKeepSend""")
# The step comma fires once per close, not once per count read
while "StepCntCmp above -> in TbSC0b" in src:
    src = src.replace("StepCntCmp above -> in TbSC0b", "# comma bang from the close start below")
if "TbSC0 out -> in TbSC0b" not in src:
    src = src.replace("TbSC0 out -> flush SendsJ", """TbSC0 out -> in TbSC0b
TbSC0 out -> flush SendsJ""")
# Base-graph copy: the comma bang fires from the kick release (once per
# kick, before the braces), not from the count reads
while "StepCntCmp above -> in TbSC0b" in src:
    src = src.replace("StepCntCmp above -> in TbSC0b", "StepCntCmp above -> open GateSComma")
while "TbSC0 out -> in TbSC0b" in src:
    src = src.replace("TbSC0 out -> in TbSC0b", "TbKickRelease out -> in TbSC0b")
# The group-port latch must land in the state (the write-back + release)
if "SetGrpPort record -> value StateL" not in src:
    src = src.replace("SetGrpPort record -> record SetGrpSecond", """SetGrpPort record -> value StateL
SetGrpPort record -> release StateL
SetGrpPort record -> record SetGrpSecond""")
    src = src.replace("SetGrpSecond record -> value StateL", "")
if "SetGrpSecond record -> value StateL" not in src and "SetGrpSecondE record -> value StateL" not in src:
    src = src.replace("GrpSecondFalseB match -> value SetGrpSecond", """GrpSecondFalseB match -> value SetGrpSecond
SetGrpSecond record -> value StateL
SetGrpSecond record -> release StateL""")
    src = src.replace("GrpSecondTrueB match -> value SetGrpSecond", """GrpSecondTrueB match -> value SetGrpSecond
SetGrpSecond record -> value StateL
SetGrpSecond record -> release StateL""")
# Bracket gates open on the group-second Bool, not a Bang from TbGrpRead
while "TbGrpRead out -> open GateGrpBracket" in src:
    src = src.replace("TbGrpRead out -> open GateGrpBracket", "GrpSecondCmp above -> open GateGrpBracket")
while "TbGrpRead2 out -> open GateGrpBracket2" in src:
    src = src.replace("TbGrpRead2 out -> open GateGrpBracket2", "GrpSecondCmp2 above -> open GateGrpBracket2")
# Brackets wrap only 2+ ops (doc: '[' if second): threshold 1, not 0
while "0 -> threshold GrpSecondCmp2" in src:
    src = src.replace("0 -> threshold GrpSecondCmp2", "1 -> threshold GrpSecondCmp2")
while "0 -> threshold GrpSecondCmp" in src:
    src = src.replace("0 -> threshold GrpSecondCmp", "1 -> threshold GrpSecondCmp")
# False-init consts must carry 'x' (empty-vs-empty StrEqual is TRUE)
for _n in ["GrpSecondFalseC", "GrpSecondFalseC2"]:
    src = src.replace(f"'' -> value {_n}", f"'x' -> value {_n}")
while "1 -> threshold GrpSecondCmp2" in src:
    src = src.replace("1 -> threshold GrpSecondCmp2", "0 -> threshold GrpSecondCmp2")
while "1 -> threshold GrpSecondCmp" in src:
    src = src.replace("1 -> threshold GrpSecondCmp", "0 -> threshold GrpSecondCmp")
# GrpContC (the group continuation piece ', ') never latched a value
if "',' -> value GrpContC" not in src:
    src = src.replace("',' -> value CommaStepC2", """',' -> value CommaStepC2
',' -> value GrpContC""", 1)
# Expect-object assembly waits for the group close: bracketed path
# continues after the ']' lands; bare path via a relay gated on the state's
# grpSecond flag (NOT-second).
if "GateGrpBare4(flow/Gate)" not in src:
    src = src.replace("TbGrpCloseGo(flow/ToBang)", """TbGrpBareRelay(flow/ToBang)
TbGrpBareRelay2(flow/ToBang)
GateGrpBare4(flow/Gate)
TbGrpCloseGo(flow/ToBang)""")
    src = src.replace("NotGrpSecond2 out -> open GateGrpBare2", """NotGrpSecond2 out -> open GateGrpBare2
NotGrpSecond2 out -> open GateGrpBare4""")
    src = src.replace("TbGrpDone2 out -> in TbGrpCloseGo", """TbGrpDone2 out -> in TbGrpBareRelay
TbGrpBareRelay out -> in TbGrpBareRelay2
TbGrpBareRelay2 out -> in GateGrpBare4
GateGrpBare4 out -> in TbSC4
TbGrpDone2 out -> in TbGrpCloseGo""")
    src = src.replace("GrpCloseBrC2 out -> in ExpectsJ", """GrpCloseBrC2 out -> in ExpectsJ
GrpCloseBrC2 out -> in TbSC4""")
while "TbGrpDone2 out -> in TbSC4" in src:
    src = src.replace("TbGrpDone2 out -> in TbSC4", "")
# a step with no expect lines must emit {} — not an invalid {"out": } — so
# the step braces gate on hasExpect (GetHasExpect was an orphan read)
if "GetHasExpect value -> open GateStepOut" not in src:
    src = src.replace("TbSC4 out -> trigger BrO2C", """TbSC4 out -> in TbSC4b
TbSC4 out -> in GateStepEmpty
GetHasExpect value -> in NotHasExpect
NotHasExpect out -> open GateStepEmpty
GateStepEmpty out -> trigger StepEmptyC
StepEmptyC out -> in ExpectsJ2
TbSC4b out -> in GateStepOut
GetHasExpect value -> open GateStepOut
TbSC4b out -> in TbSC4c
TbSC4c out -> flush ExpectsJ
GateStepOut out -> trigger BrO2C""")
    src = src.replace("TbSC5 out -> trigger BrC2C", """TbSC5 out -> in GateStepBrC
GetHasExpect value -> open GateStepBrC
GateStepBrC out -> trigger BrC2C""")
    src = src.replace("TbSC4 out -> flush ExpectsJ", "# flush staged via TbSC4b")
    src = src.replace("BrC2C(flow/Const)", """BrC2C(flow/Const)
GateStepOut(flow/Gate)
GateStepBrC(flow/Gate)
GateStepEmpty(flow/Gate)
NotHasExpect(logic/Not)
TbSC4b(flow/ToBang)
TbSC4c(flow/ToBang)
StepEmptyC(flow/Const)""")
    src = src.replace("'}' -> value BrC2C", """'}' -> value BrC2C
'{}' -> value StepEmptyC""")
    src = src.replace("TbSC5 out -> trigger BrC2C\nBrC2C out -> in ExpectsJ2", "BrC2C out -> in ExpectsJ2")
# --- Fixture: line -------------------------------------------------------
# The degenerate single-process fixture expands Name(Component) to the
# INPORT/OUTPORT header + the process line; the data string keeps literal
# backslash-n (the JSON-escaped form), so no real newlines ever flow.
# The piece latches at fixture time and slots into DocJoin between the
# topic and the cases-open bracket, gated on the hasFixture state flag.
if "D2 out1 -> in TbFixKick2" not in src:
    src = src.replace("'Topic:|Fixture:|Skip:|Timeout:' -> table DispB", """'Topic:|Fixture:|Skip:|Timeout:' -> table DispB
TSSpaceF(text/StartsWith)
SplitF(text/Split)
OnceN(flow/Once)
TrimC(text/Trim)
FixFmt(text/Format)
FixWrap(text/Format)
FixPieceL(flow/Latch)
TbFixKick2(flow/ToBang)
TbFixKick3(flow/ToBang)
TbFixGo(flow/ToBang)
TbFixGo2(flow/ToBang)
TbFieldB(flow/ToBang)
TbNext2(flow/ToBang)
TbFixSet(flow/ToBang)
FixTrueC(flow/Const)
StrFixB(math/StrEqual)
SetFixSeen(msg/SetField)
GetFixSeen(msg/GetBool)
TbFixDone(flow/ToBang)
FixLineM(flow/Merge)
TbFixRel(flow/ToBang)
GateFixQ(flow/Gate)
GateNoFixQ(flow/Gate)
NotFixQ(logic/Not)
' ' -> prefix TSSpaceF
'(' -> delim SplitF
')' -> chars TrimC
'INPORT=~1.in:in\\nOUTPORT=~1.out:out\\n~1(~2)' -> template FixFmt
',"fixture": {"type": "fbp", "data": "~1"}' -> template FixWrap
'hasFixture' -> key SetFixSeen
'hasFixture' -> key GetFixSeen
'x' -> value FixTrueC
'x' -> expected StrFixB
D2r out1 -> value TSSpaceF
TSSpaceF rest -> text SplitF
D2 out1 -> in TbFixKick2
TbFixKick2 out -> in TbFixKick3
TbFixKick3 out -> next SplitF
SplitF field -> in OnceN
OnceN out -> v1 FixFmt
SplitF field -> in TrimC
TrimC out -> v2 FixFmt
SplitF field -> in TbFieldB
TbFieldB out -> in TbNext2
TbNext2 out -> next SplitF
SplitF done -> in TbFixGo
TbFixGo out -> go FixFmt
TbFixGo out -> in TbFixGo2
TbFixGo2 out -> go FixWrap
TbFixGo2 out -> in TbFixDone
FixFmt out -> v1 FixWrap
FixWrap out -> value FixPieceL
D2 out1 -> in TbFixSet
TbFixSet out -> trigger FixTrueC
FixTrueC out -> value StrFixB
StrFixB match -> value SetFixSeen
StateL out -> record SetFixSeen
SetFixSeen record -> value StateL
SetFixSeen record -> release StateL
StateL out -> record GetFixSeen
TbFixDone out -> in1 FixLineM
TbFixDone out -> in TbCasePump
FixLineM out -> in2 LineDoneM
TopicFmt out -> in TbFixRel
TbFixRel out -> in GateFixQ
GetFixSeen value -> open GateFixQ
GetFixSeen value -> in NotFixQ
NotFixQ out -> open GateNoFixQ
TbFixRel out -> in GateNoFixQ
GateFixQ out -> release FixPieceL
GateNoFixQ out -> in TbTQ
FixPieceL out -> in DocJoin
FixPieceL out -> in TbTQ""")
    src = src.replace("TopicFmt out -> in TbTQ", "# routed through the fixture gates")
    src = src.replace("SetFirstSendS record -> in2 LineDoneM", "SetFirstSendS record -> in0 FixLineM")
# the init pump must fire after the FULL init chain — the SetInit9 pump
# lets the topic line clobber the state with a stale pre-init record
while "SetInit9 record -> in TbCasePump" in src:
    src = src.replace("SetInit9 record -> in TbCasePump", "# init pump moved to SetInit11 (chain end)")
# the step piece's prefix is the expect port (the group's port), not a
# hardcoded "out": component datasheets expect on ports like count/missing.
# The port is read from the state at the step close (before the R-chain
# resets it); a step with no expects still emits {}.
# the step piece: one Format '{"~1": ~2}' with v1 = the quoted expect port
# (JQeL, latched per expect line, untouched by the R-chain reset) and v2 =
# the step's op pieces; the empty-expect path still emits {}
# the send pieces: one entry per send (EntryJ), then SendsJ joins the
# entries with ',' — the sep handles the between-entry commas without the
# gate-delayed CommaSendC (whose const fired one pass after the port piece,
# landing commas inside the port entry)
if "PortQuotedL out -> in EntryJ" not in src:
    src = src.replace("GateFirstSend out -> trigger CommaSendC\nCommaSendC out -> in SendsJ", "# commas via SendsJ sep (CommaSendC retired)")
    src = src.replace("PortQuotedL out -> in SendsJ", "PortQuotedL out -> in EntryJ")
    src = src.replace("ColonSpaceC out -> in SendsJ", "ColonSpaceC out -> in EntryJ")
    src = src.replace("GateSendPiece out -> in SendsJ", """GateSendPiece out -> in EntryJ
GateSendPiece out -> in TbEntryFlush
TbEntryFlush out -> flush EntryJ
EntryJ out -> in SendsJ""")
    src = src.replace("SendsJ(text/Join)", "SendsJ(text/Join)\nEntryJ(text/Join)\nTbEntryFlush(flow/ToBang)")
    src = src.replace("',' -> value CommaSendC", "',' -> sep SendsJ")
# the membership loop must pump AFTER the send-flag latch (SendTrueB.match)
# with the fresh stepPorts text: the old relay chain raced the StateL fan-out
if "SendTrueB match -> in TbMemPump4" not in src:
    while "TbMemPump3 out -> next SplitM" in src:
        src = src.replace("TbMemPump3 out -> next SplitM", "# membership pumps from the send flag (below)")
    src = src.replace("TbSendGo2 out -> in TbMemPump1", "# membership pump entry retired")
    src = src.replace("TbMemPump1 out -> in TbMemPump2", "")
    src = src.replace("TbMemPump2 out -> in TbMemPump3", "")
    src = src.replace("SendTrueB match -> value SendLineL", """SendTrueB match -> value SendLineL
MemArmB match -> open GateMemPump
MemArmB match -> in TbMemPump4
TbMemPump4 out -> in GateMemPump
GateMemPump out -> next SplitM""")
    src = src.replace("TbMemPump1(flow/ToBang)", "TbMemPump4(flow/ToBang)\nGateMemPump(flow/Gate)")
if "StepFmt(text/Format)" not in src:
    src = src.replace("'{\"out\": ' -> value BrO2C", "'{' -> value BrO2C")
    src = src.replace("GenOpFmt(text/Format)", "GenOpFmt(text/Format)\nStepFmt(text/Format)\nTbPortKick(flow/ToBang)\nTbPortKick2(flow/ToBang)")
    src = src.replace("'{\"~1\": ~2}' -> template GenOpFmt", "'{\"~1\": ~2}' -> template GenOpFmt\n'{~1: ~2}' -> template StepFmt", 1)
    src = src.replace("JQeL(flow/Latch)", "JQeL(flow/Latch)")
    src = src.replace("JQe out -> value JQeL", "JQe out -> value JQeL")
    src = src.replace("GetHasExpect value -> open GateStepOut", "GetHasExpect value -> open GateStepOut\nGateStepOut out -> in TbPortKick\nTbPortKick out -> release JQeL\nTbPortKick out -> in TbPortKick2\nTbPortKick2 out -> go StepFmt")
    src = src.replace("ExpectsJ out -> in ExpectsJ2", "ExpectsJ out -> v2 StepFmt\nStepFmt out -> in ExpectsJ2\nJQeL out -> v1 StepFmt")
    
    src = src.replace("GateStepOut out -> trigger BrO2C", "")
    src = src.replace("BrO2C out -> in ExpectsJ2", "")
    src = src.replace("TbSC5 out -> in GateStepBrC", "# suffix folded into StepFmt template")
    src = src.replace("TbSC5 out -> trigger BrC2C", "")
    src = src.replace("GateStepBrC out -> trigger BrC2C", "")
    src = src.replace("BrC2C out -> in ExpectsJ2", "")
    src = src.replace("'}' -> value BrC2C", "")
while "GateStepOut out -> trigger BrO2C" in src:
    src = src.replace("GateStepOut out -> trigger BrO2C", "")
while "BrO2C out -> in ExpectsJ2" in src:
    src = src.replace("BrO2C out -> in ExpectsJ2", "")
while "BrC2C out -> in ExpectsJ2" in src:
    src = src.replace("BrC2C out -> in ExpectsJ2", "")
while "GateStepBrC out -> trigger BrC2C" in src:
    src = src.replace("GateStepBrC out -> trigger BrC2C", "")
while "'}' -> value BrC2C" in src:
    src = src.replace("'}' -> value BrC2C", "")
# the membership loop: the OrSeen's b (SeenL.out) only latches at the
# decision release, so multi-field stepPorts lose the seen flag. A
# logic/Sticky accumulates the match across the loop's fields; TbMDone
# clears it for the next line.
if "StrEqM match -> value SeenAcc" not in src:
    src = src.replace("StrEqM match -> a OrSeen", "StrEqM match -> value SeenAcc")
    src = src.replace("OrSeen out -> value SeenL", "SeenAcc out -> value SeenL\nTbMDone out -> clear SeenAcc")
    src = src.replace("OrSeen(logic/Or)", "SeenAcc(logic/Sticky)")
    src = src.replace("SeenL out -> b OrSeen", "")
# EOF sequencing: Src.done fires when the LINE BUFFER empties, which can
# happen while the last line's op is still processing. Route the EOF kick
# through line completions gated on the done-flag so it fires only once
# the last line's machinery has finished.
# final sweep: remove any direct EOF-gate kicks reintroduced by later edits
while "TbCaseResetDone out -> in GateEofInit\nTbCaseResetDone out -> in GateEofSuite" in src:
    src = src.replace("TbCaseResetDone out -> in GateEofInit\nTbCaseResetDone out -> in GateEofSuite", "")
open('graphs/recparse2.fbp','w').write(src)