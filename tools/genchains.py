#!/usr/bin/env python3
"""Generate the remaining close-chain wiring for graphs/recparse2.fbp.

Encodes the sequencing idioms mechanically:
 - record-mutation chains fire SetFields in order via per-stage value kicks
   (each kick fired by the previous stage's record relay, so the next
   SetField's record latch settles before its value arrives)
 - bool flag values come from per-stage StrEqual sources ({kick}B: Const 'x'
   compared against 'x' -> true, or '' -> false); a shared source would
   re-fire match into every Bool stage on each kick, forming a relay loop
 - comma pieces are Consts triggered by the same kick as the chain
   continuation, comma edge declared first so pieces land before the
   following stage's output
 - kick routing: KickModeL ('1'/'0' Str) read by KickCmp at chain entry,
   gating the end-of-chain route (resume the pump vs case close)

Run:  python3 tools/genchains.py >> graphs/recparse2.fbp
"""
import re

IIPS = {}
NODES = {}
L = []


def I(target, port, lit):
    IIPS[(target, port)] = lit


def N(name, comp):
    NODES[name] = comp


def E(src, sport, tgt, tport):
    L.append(f"{src} {sport} -> {tport} {tgt}")


def D(spec):
    for line in spec.split("\n"):
        line = line.split("#", 1)[0]
        for tok in line.split():
            if not tok:
                continue
            name, comp = tok.rstrip(")").split("(", 1)
            NODES[name] = comp


def gate(src, sport, gate_name, kick_name, then_edges):
    E(src, sport, gate_name, "open")
    E(src, sport, kick_name, "in")
    N(gate_name, "flow/Gate")
    N(kick_name, "flow/ToBang")
    E(kick_name, "out", gate_name, "in")
    for tgt, tport in then_edges:
        E(gate_name, "out", tgt, tport)


def chain(record_src, first_stage, stages, final):
    """Record-mutation chain.
    first_stage: (setNode, valueSrcNode, valuePort)
    stages: (kickName, vspec, setNode, keyIip); vspec ("true",)|("false",)|("int",n)|("str",s)
    final: (tgt, tport) receiving the last SetField's record out."""
    setnames = [first_stage[0]] + [s[2] for s in stages]
    E(record_src, "out", setnames[0], "record")
    E(first_stage[1], first_stage[2], setnames[0], "value")
    I(setnames[0], "key", first_stage[3])
    for i, (kick, vspec, setn, key) in enumerate(stages):
        prev = setnames[i]
        E(prev, "record", kick, "in")
        ksrc = f"{kick}Ks"
        I(ksrc, "value", "x" if vspec[0] in ("true", "false") else str(vspec[1]))
        N(ksrc, "flow/Const")
        E(kick, "out", ksrc, "trigger")
        if vspec[0] in ("true", "false"):
            bsrc = f"{kick}B"
            N(bsrc, "math/StrEqual")
            I(bsrc, "expected", "x" if vspec[0] == "true" else "")
            E(ksrc, "out", bsrc, "value")
            E(bsrc, "match", setn, "value")
        else:
            E(ksrc, "out", setn, "value")
        I(setn, "key", key)
        N(setn, "msg/SetField")
        N(kick, "flow/ToBang")
    for i in range(len(setnames) - 1):
        E(setnames[i], "record", setnames[i + 1], "record")
    E(setnames[-1], "record", final[0], final[1])


def render(skip):
    # node declarations must precede IIP references (fbp validator);
    # edge order in L is pacing-critical and must not change
    lines = [f"{n}({c})" for n, c in sorted(NODES.items()) if n not in skip]
    for (t, p), lit in IIPS.items():
        if lit == "":
            lit = "''"
        elif lit.startswith("'") and lit.endswith("'"):
            pass  # pre-quoted string literal: emit as-is
        elif not lit.isdigit():
            lit = f"'{lit}'"
        lines.append(f"{lit} -> {p} {t}")
    return "\n".join(lines) + "\n" + "\n".join(L) + "\n"


def existing_nodes():
    try:
        src = open("graphs/recparse2.fbp").read()
    except OSError:
        return set()
    return set(re.findall(r'^([A-Za-z0-9_]+)\([^)]+\)$', src, re.M))


def emit():
    D("""
    KickM(flow/Merge) KickModeL(flow/Latch) KickCmp(math/StrEqual) NotKickC(logic/Not)
    GateKickCont(flow/Gate) GateKickResume(flow/Gate)
    TbKickRelease(flow/ToBang) TbKickChainGo(flow/ToBang)
    KickZeroC(flow/Const) KickOneC(flow/Const) KickOneC2(flow/Const)
    TbKickGo1(flow/ToBang) TbKickGo2(flow/ToBang) TbKickGo3(flow/ToBang)
    TrueSrcC(flow/Const) FalseSrcC(flow/Const)
    GateCaseKick(flow/Gate) GateCaseDirect(flow/Gate) GateEofCase(flow/Gate)
    GateEofDirect(flow/Gate) GateEofInit(flow/Gate) GateEofSuite(flow/Gate)
    TbCaseKick2(flow/ToBang) TbCaseDirectKick(flow/ToBang) TbCaseDirect(flow/ToBang) TbEofGo2(flow/ToBang)
    CaseInitM(flow/Merge) CNameL(flow/Latch) InitRecL(flow/Latch)
    EofTrueKs(flow/Const) EofTrueB(math/StrEqual) EofFalseKs(flow/Const)
    EofFalseB(math/StrEqual) EofFlagL(flow/Latch) NotEof(logic/Not)
    TbSC0(flow/ToBang) TbSC1(flow/ToBang) TbSC2(flow/ToBang)
    TbSC3(flow/ToBang) TbSC4(flow/ToBang) TbSC5(flow/ToBang) TbSC6(flow/ToBang)
    GetStepCnt(msg/GetInt) StepCntCmp(math/Compare) GateSComma(flow/Gate)
    CommaStepC(flow/Const) BrO1C(flow/Const) BrC1C(flow/Const) StepsJ(text/Join)
    GetGrpSecond2(msg/GetBool) GrpSecondCmp2(math/Compare) GateGrpBracket2(flow/Gate)
    NotGrpSecond2(logic/Not) GateGrpBare2(flow/Gate) TbGrpRead2(flow/ToBang)
    TbGrpBracket2(flow/ToBang) TbGrpBare2(flow/ToBang) GrpCloseBrC2(flow/Const)
    GrpOpenBrC2(flow/Const) TbGrpCloseGo(flow/ToBang) GateGrpClose(flow/Gate)
    TbGrpDone2(flow/ToBang)
    GateEComma(flow/Gate) CommaStepC2(flow/Const) TbECommaKick(flow/ToBang)
    BrO2C(flow/Const) BrC2C(flow/Const) ExpectsJ2(text/Join)
    TbStepCntKick(flow/ToBang) GetStepCnt2(msg/GetInt) IncOneC(flow/Const)
    StepAdd(math/Add) SetStepCnt(msg/SetField) TbSCDone(flow/ToBang)
    CaseObjJ(text/Join) CaseBrO(flow/Const) CaseNameH(flow/Const) JQcn(text/JsonQuote)
    JQsk(text/JsonQuote) TOFromInt(text/FromInt)
    CnRecL(flow/Latch) TbCaseNameDone(flow/ToBang) SkipRecL(flow/Latch)
    TbCaseSkipGo(flow/ToBang) TbCaseSkipDone(flow/ToBang) SkipVL(flow/Latch)
    CaseSkipH(flow/Const) CaseTOH(flow/Const) TOHdrC(flow/Const) TORecL(flow/Latch) TOL(flow/Latch)
    TbCaseTOGo(flow/ToBang) TbCaseTODone(flow/ToBang)
    CaseInputsH(flow/Const) CaseInClose(flow/Const) CaseExpectH(flow/Const)
    CaseExpClose(flow/Const) CaseBrC(flow/Const) CasesJ(text/Join)
    CasesRecL(flow/Latch) IncOneC2(flow/Const) CaseAdd(math/Add)
    SetCases(msg/SetField) StepsCmp(math/Compare) GateExpect(flow/Gate)
    NotExpect(logic/Not) GateNoExpect(flow/Gate) TbCaseBrCNoEx(flow/ToBang)
    GetCases(msg/GetInt) GetCases2(msg/GetInt)
    TbCaseExpCloseGo(flow/ToBang) TbCaseBrCGo(flow/ToBang) TbCaseInCloseGo(flow/ToBang)
    TbCaseResetDone(flow/ToBang)
    TbCaseFlush(flow/ToBang) TbCaseFlush2(flow/ToBang)
    CaseCommaCmp(math/Compare) GateCaseComma(flow/Gate) TbCaseCommaBang(flow/ToBang)
    TbCaseCommaBang2(flow/ToBang) CaseCommaC(flow/Const)
    GetCaseName(msg/GetStr) GetCaseSkip(msg/GetStr) GetCaseTO(msg/GetInt)
    TbCaseInitGo(flow/ToBang) TbCaseCloseDone(flow/ToBang) TbCaseExpectGo(flow/ToBang)
    TbCaseResetKick(flow/ToBang)
    SetCaseOpenF(msg/SetField) SetCNameE(msg/SetField) CrKickC(flow/Const)
    CaseFalseB(math/StrEqual)
    TbCasePump(flow/ToBang) TbEofCase(flow/ToBang)
    RVS0(flow/Const) SetStepPortsR(msg/SetField)
    # the first state publication initializes the state shape once (the
    # machinery needs real values, not missing, on the fields it reads);
    # flow/Once keys it to the first StateL.out so it works even when the
    # first line is not %rec (RecL1 has nothing to release on line 1)
    TbInitKick2(flow/Once) InitKickC(flow/Const) InitFalseB(math/StrEqual)
    SetInit1(msg/SetField) SetInit2(msg/SetField) SetInit3(msg/SetField)
    SetInit4(msg/SetField) SetInit5(msg/SetField) SetInit6(msg/SetField)
    SetInit7(msg/SetField) SetInit8(msg/SetField) SetInit9(msg/SetField)
    SetInit10(msg/SetField)
    SetInit11(msg/SetField)
    TbI2(flow/ToBang) TbI3(flow/ToBang) TbI4(flow/ToBang) TbI5(flow/ToBang)
    TbI6(flow/ToBang) TbI7(flow/ToBang) TbI8(flow/ToBang) TbI9(flow/ToBang)
    SeenFalseC(flow/Const) SeenFalseB(math/StrEqual)
    FSKickC(flow/Const) FSFalseB(math/StrEqual) SetFirstSendS(msg/SetField)
    """)
    I("KickCmp", "expected", "'1'")
    I("KickZeroC", "value", "'0'")
    I("KickOneC", "value", "'1'")
    I("KickOneC2", "value", "'1'")

    I("StepCntCmp", "threshold", "0")
    I("CommaStepC", "value", ",")
    I("BrO1C", "value", "{")
    I("BrC1C", "value", "}")
    I("GrpSecondCmp2", "threshold", "0")
    I("GrpCloseBrC2", "value", "]")
    I("GrpOpenBrC2", "value", "[")
    I("BrO2C", "value", '{"out": ')
    I("BrC2C", "value", "}")
    I("CaseBrO", "value", "{")
    I("CaseNameH", "value", '"name": ')
    I("CaseSkipH", "value", ',"skip": ')
    I("CaseTOH", "value", ',"timeout": ')
    I("CaseInputsH", "value", ',"inputs": [')
    I("CaseInClose", "value", "]")
    I("CaseExpectH", "value", ',"expect": [')
    I("CaseExpClose", "value", "]")
    I("CaseBrC", "value", "}")
    I("IncOneC", "value", "1")
    I("StepAdd", "b", "1")
    I("IncOneC2", "value", "1")
    I("CaseCommaCmp", "threshold", "0")
    I("CaseCommaC", "value", ",")
    I("CrKickC", "value", "x")
    I("CaseFalseB", "expected", "")
    I("InitKickC", "value", "x")
    I("InitFalseB", "expected", "")
    I("SeenFalseC", "value", "x")
    I("SeenFalseB", "expected", "")
    I("FSKickC", "value", "x")
    I("FSFalseB", "expected", "")
    I("GetCaseName", "key", "cname")
    I("GetCaseSkip", "key", "skip")
    I("GetCaseTO", "key", "timeout")
    I("GetCases", "key", "cases")
    I("GetCases2", "key", "cases")
    I("GetGrpSecond2", "key", "grpSecond")
    I("GetStepCnt", "key", "steps")
    I("GetStepCnt2", "key", "steps")
    I("GetStepPorts2", "key", "stepPorts")
    I("RVS0", "value", "")
    I("SetStepCnt", "key", "steps")
    I("SetCases", "key", "cases")
    I("EofTrueKs", "value", "x")
    I("EofTrueB", "expected", "x")
    I("EofFalseKs", "value", "x")
    I("EofFalseB", "expected", "")
    I("TOHdrC", "value", ',"timeout": ')
    I("CommaStepC2", "value", ",")

    # ---- the kick machinery ------------------------------------------------
    E("KickM", "out", "TbKickRelease", "in")
    E("TbKickRelease", "out", "KickModeL", "release")
    E("KickModeL", "out", "KickCmp", "value")
    E("KickModeL", "out", "TbKickChainGo", "in")
    E("KickCmp", "match", "GateKickCont", "open")
    E("KickCmp", "match", "NotKickC", "in")
    E("NotKickC", "out", "GateKickResume", "open")
    E("TbKickChainGo", "out", "TbSC0", "in")

    # ---- the kick sources: the mode + the kick -----------------------------
    # (a) the send boundary: resume ('0')
    E("GateClose", "out", "KickZeroC", "trigger")
    E("KickZeroC", "out", "KickModeL", "value")
    E("GateClose", "out", "TbKickGo1", "in")
    E("TbKickGo1", "out", "KickM", "in0")
    # (b) the case line: continue ('1')
    E("GateCaseKick", "out", "KickOneC", "trigger")
    E("KickOneC", "out", "KickModeL", "value")
    E("GateCaseKick", "out", "TbKickGo2", "in")
    E("TbKickGo2", "out", "KickM", "in1")
    # (c) the EOF: continue ('1')
    E("TbEofCase", "out", "KickOneC2", "trigger")
    E("KickOneC2", "out", "KickModeL", "value")
    E("TbEofCase", "out", "TbKickGo3", "in")
    E("TbKickGo3", "out", "KickM", "in2")

    # ---- the case line: the fork, the close kick, the init kick ------------
    # The bool flags settle from the per-release record read (declared in the
    # base-read block below), so the line kicks arrive against an up-to-date
    # gate state. The Case: line kicks BOTH paths; only one gate is open.
    E("StateL", "out", "GetCaseOpen", "record")
    E("GetCaseOpen", "value", "GateCaseKick", "open")
    E("GetCaseOpen", "value", "CaseOpenL", "value")
    E("GetCaseOpen", "value", "NotCaseOpen", "in")
    E("NotCaseOpen", "out", "GateCaseDirect", "open")
    E("NotCaseOpen", "out", "GateEofDirect", "open")
    E("GetCaseOpen", "value", "GateEofCase", "open")
    # close-if-open (kick mode 1: the step close runs, then the case close)
    E("D1", "out1", "TbCaseKick2", "in")
    E("TbCaseKick2", "out", "GateCaseKick", "in")
    E("GateCaseKick", "out", "TbKickGo2", "in")
    # init-if-closed (the first Case: line of the sheet)
    E("D1", "out1", "TbCaseDirectKick", "in")
    E("TbCaseDirectKick", "out", "GateCaseDirect", "in")
    E("GateCaseDirect", "out", "TbCaseDirect", "in")
    E("TbCaseDirect", "out", "CaseInitM", "in0")
    # the EOF: close-if-open (the suite assembly comes after the case reset),
    # else release EofL straight away
    E("TbEof", "out", "EofTrueKs", "trigger")
    E("EofTrueKs", "out", "EofTrueB", "value")
    E("EofTrueB", "match", "EofFlagL", "value")
    E("EofFalseKs", "out", "EofFalseB", "value")
    E("EofFalseB", "match", "EofFlagL", "value")
    E("TbEofGo", "out", "TbEofGo2", "in")
    E("TbEofGo2", "out", "GateEofDirect", "in")
    E("TbEofGo2", "out", "GateEofCase", "in")
    E("GateEofDirect", "out", "EofL", "release")
    E("GateEofCase", "out", "TbEofCase", "in")

    # the init chain: the case name rides the D1r rest latch; the record base
    # rides InitRecL (the pre-line state, or the post-reset state from the
    # close path). The init fires only from CaseInitM, never per release.
    E("D1r", "out1", "CNameL", "value")
    E("StateL", "out", "InitRecL", "value")
    E("TbCaseInitGo", "out", "InitRecL", "release")
    E("TbCaseInitGo", "out", "CNameL", "release")
    E("CNameL", "out", "SetCName", "value")
    E("InitRecL", "out", "SetCName", "record")
    E("CaseInitM", "out", "TbCaseInitGo", "in")
    chain("InitRecL", ("SetCName", "CNameL", "out", "cname"), [
        ("TbCVal2", ("true",), "SetCaseOpen", "caseOpen"),
        ("TbCVal3", ("int", 0), "SetSteps", "steps"),
        ("TbCVal4", ("int", 0), "SetAsserts", "asserts"),
        ("TbCVal5", ("true",), "SetFirstSend", "firstSend"),
        ("TbCVal6", ("true",), "SetFirstGroup", "firstGroup"),
    ], final=("StateL", "value"))
    E("SetFirstGroup", "record", "TbCasePump", "in")
    E("TbCasePump", "out", "Src", "next")

    # ---- the step-close chain body -----------------------------------------
    E("StateL", "out", "GetStepCnt", "record")
    E("GetStepCnt", "value", "StepCntCmp", "value")
    # comma fires from the kick release (once per kick, before the braces)
    E("StepCntCmp", "above", "GateSComma", "open")
    E("TbKickRelease", "out", "TbSC0b", "in")
    E("TbSC0b", "out", "GateSComma", "in")
    E("GateSComma", "out", "CommaStepC", "trigger")
    E("CommaStepC", "out", "StepsJ", "in")
    E("TbSC0", "out", "BrO1C", "trigger")
    E("BrO1C", "out", "StepsJ", "in")
    E("TbSC0", "out", "SendsJ", "flush")
    E("SendsJ", "out", "StepsJ", "in")
    E("SendsJ", "done", "TbSC1", "in")
    E("TbSC1", "out", "BrC1C", "trigger")
    E("BrC1C", "out", "StepsJ", "in")
    E("TbSC1", "out", "TbSC2", "in")

    # the open-group close: the ',' piece (per-step group flag), the bracket
    # collapse ([ when the group has a second member), the flush, the close.
    # The flags read the state record (GetBool), not a KeyCount.
    E("StateL", "out", "GetGrpSecond2", "record")
    E("GetGrpSecond2", "value", "GrpSecondCmp2", "value")
    E("GetGrpSecond2", "value", "NotGrpSecond2", "in")
    E("GrpSecondCmp2", "above", "GateGrpBracket2", "open")
    E("GrpSecondCmp2", "above", "GateGrpClose", "open")
    E("NotGrpSecond2", "out", "GateGrpBare2", "open")
    E("TbSC2", "out", "TbGrpRead2", "in")
    E("TbGrpRead2", "out", "TbGrpBracket2", "in")
    E("TbGrpRead2", "out", "TbGrpBare2", "in")
    E("TbGrpBracket2", "out", "GateGrpBracket2", "in")
    E("TbGrpBare2", "out", "GateGrpBare2", "in")
    E("GateGrpBracket2", "out", "GrpOpenBrC2", "trigger")
    E("GrpOpenBrC2", "out", "ExpectsJ", "in")
    E("GateGrpBracket2", "out", "GroupJ", "flush")
    E("GateGrpBare2", "out", "GroupJ", "flush")
    E("GroupJ", "out", "ExpectsJ", "in")
    E("GroupJ", "done", "TbGrpDone2", "in")
    E("TbGrpDone2", "out", "TbGrpCloseGo", "in")
    E("TbGrpCloseGo", "out", "GateGrpClose", "in")
    E("GateGrpClose", "out", "GrpCloseBrC2", "trigger")
    E("GrpCloseBrC2", "out", "ExpectsJ", "in")

    # the expects step close: the ',' between steps (per steps>0, decided at
    # the chain start so it lands before the brace), then the step object.
    E("TbSC0", "out", "TbECommaKick", "in")
    E("TbECommaKick", "out", "GateEComma", "in")
    E("StepCntCmp", "above", "GateEComma", "open")
    E("GateEComma", "out", "CommaStepC2", "trigger")
    E("CommaStepC2", "out", "ExpectsJ2", "in")
    # the step braces gate on hasExpect (recparsefixes wires GateStepOut/
    # GateStepBrC/StepEmptyC); the direct kicks must not fire
    # E("TbSC4", "out", "BrO2C", "trigger")
    E("BrO2C", "out", "ExpectsJ2", "in")
    # E("TbSC4", "out", "ExpectsJ", "flush")  # staged via TbSC4c (hasExpect-gated braces)
    # E("ExpectsJ", "out", "ExpectsJ2", "in")  # StepFmt folds the piece
    E("ExpectsJ", "done", "TbSC5", "in")
    # E("TbSC5", "out", "BrC2C", "trigger")  # gated on hasExpect
    E("BrC2C", "out", "ExpectsJ2", "in")
    E("TbSC5", "out", "TbSC6", "in")

    # the step reset chain + the counter increment + the routing
    E("TbSC6", "out", "RVS0", "trigger")
    chain("StateL", ("SetStepPortsR", "RVS0", "out", "stepPorts"), [
        ("TbR2", ("false",), "SetHasExpectR", "hasExpect"),
        ("TbR3", ("str", ""), "SetGrpPortR", "grpPort"),
        ("TbR4", ("false",), "SetGrpSecondR", "grpSecond"),
        ("TbR5", ("true",), "SetFirstSendR", "firstSend"),
        ("TbR6", ("true",), "SetFirstGroupR", "firstGroup"),
    ], final=("TbStepCntKick", "in"))
    # the record settles before the increment: the fresh record feeds both
    # the step-count read and the SetField base; the kick arrives last
    E("SetFirstGroupR", "record", "SetStepCnt", "record")
    E("SetFirstGroupR", "record", "GetStepCnt2", "record")
    E("SetFirstGroupR", "record", "TbStepCntKick", "in")
    E("TbStepCntKick", "out", "IncOneC", "trigger")
    E("GetStepCnt2", "value", "StepAdd", "a")
    # the increment is constant: latch b via IIP (a runtime trigger fires
    # after a, making the Add compute 0+0 instead of 0+1)
    # E("IncOneC", "out", "StepAdd", "b")  # replaced by IIP
    E("StepAdd", "out", "SetStepCnt", "value")
    E("SetStepCnt", "record", "StateL", "value")
    E("SetStepCnt", "record", "StateL", "release")
    E("SetStepCnt", "record", "TbSCDone", "in")
    E("TbSCDone", "out", "GateKickCont", "in")
    E("TbSCDone", "out", "GateKickResume", "in")

    # ---- the case-close chain ----------------------------------------------
    # Assembly order at CaseObjJ: '{', '"name": ', the quoted name, the
    # optional skip/timeout pieces, ',"inputs": [' + StepsJ flush + ']', the
    # expect piece (when steps>0 or asserted), '}'; then flush into CasesJ.
    # The state reads ride per-close record latches so the pieces fire in
    # order at the kick, not per release.
    E("GateKickCont", "out", "TbCaseCloseDone", "in")
    # the close must NOT pump directly: GateKickResume also kicks the
    # post-close append (TbKeepKick), and the next line may only be released
    # after that append completes — else the expect line's dispatch races the
    # send's VP and cross-latches operands ("above" got the next send's 10).
    # The append's own completion (SetFirstSendS.record) owns the pump.
    E("StateL", "out", "CnRecL", "value")
    E("StateL", "out", "SkipRecL", "value")
    E("StateL", "out", "TORecL", "value")
    E("TbCaseCloseDone", "out", "CaseBrO", "trigger")
    E("CaseBrO", "out", "CaseObjJ", "in")
    E("TbCaseCloseDone", "out", "CaseNameH", "trigger")
    E("CaseNameH", "out", "CaseObjJ", "in")
    E("TbCaseCloseDone", "out", "CnRecL", "release")
    E("CnRecL", "out", "GetCaseName", "record")
    E("GetCaseName", "value", "JQcn", "in")
    E("JQcn", "out", "CaseObjJ", "in")
    E("JQcn", "out", "TbCaseNameDone", "in")
    E("TbCaseNameDone", "out", "SkipRecL", "release")
    E("SkipRecL", "out", "GetCaseSkip", "record")
    E("GetCaseSkip", "value", "SkipVL", "value")
    E("GetCaseSkip", "value", "TbCaseSkipGo", "in")
    E("GetCaseSkip", "missing", "TbCaseSkipDone", "in")
    E("TbCaseSkipGo", "out", "CaseSkipH", "trigger")
    E("CaseSkipH", "out", "CaseObjJ", "in")
    E("TbCaseSkipGo", "out", "SkipVL", "release")
    E("SkipVL", "out", "JQsk", "in")
    E("JQsk", "out", "CaseObjJ", "in")
    E("JQsk", "out", "TbCaseSkipDone", "in")
    E("TbCaseSkipDone", "out", "TORecL", "release")
    E("TORecL", "out", "GetCaseTO", "record")
    E("GetCaseTO", "value", "TOL", "value")
    E("GetCaseTO", "value", "TbCaseTOGo", "in")
    E("GetCaseTO", "missing", "TbCaseTODone", "in")
    E("TbCaseTOGo", "out", "TOHdrC", "trigger")
    E("TOHdrC", "out", "CaseObjJ", "in")
    E("TbCaseTOGo", "out", "TOL", "release")
    E("TOL", "out", "TOFromInt", "in")
    E("TOFromInt", "out", "CaseObjJ", "in")
    E("TOFromInt", "out", "TbCaseTODone", "in")
    E("TbCaseTODone", "out", "CaseInputsH", "trigger")
    E("CaseInputsH", "out", "CaseObjJ", "in")
    E("TbCaseTODone", "out", "StepsJ", "flush")
    E("StepsJ", "out", "CaseObjJ", "in")
    E("StepsJ", "done", "TbCaseInCloseGo", "in")
    E("TbCaseInCloseGo", "out", "CaseInClose", "trigger")
    E("CaseInClose", "out", "CaseObjJ", "in")
    E("CaseInClose", "out", "TbCaseExpectGo", "in")
    E("TbCaseExpectGo", "out", "GateExpect", "in")
    E("StepsCmp", "above", "GateExpect", "open")
    E("GateExpect", "out", "CaseExpectH", "trigger")
    E("CaseExpectH", "out", "CaseObjJ", "in")
    E("GateExpect", "out", "ExpectsJ2", "flush")
    E("ExpectsJ2", "out", "CaseObjJ", "in")
    E("ExpectsJ2", "done", "TbCaseExpCloseGo", "in")
    E("TbCaseExpCloseGo", "out", "CaseExpClose", "trigger")
    E("CaseExpClose", "out", "CaseObjJ", "in")
    E("CaseExpClose", "out", "TbCaseBrCGo", "in")
    E("TbCaseTODone", "out", "TbCaseBrCNoEx", "in")
    E("TbCaseBrCNoEx", "out", "GateNoExpect", "in")
    E("GateExpect", "out", "NotExpect", "in")
    E("NotExpect", "out", "GateNoExpect", "open")
    E("GateNoExpect", "out", "CaseBrC", "trigger")
    E("TbCaseBrCGo", "out", "CaseBrC", "trigger")
    E("CaseBrC", "out", "CaseObjJ", "in")
    E("CaseBrC", "out", "TbCaseFlush", "in")
    E("TbCaseFlush", "out", "CaseObjJ", "flush")
    E("CaseObjJ", "out", "CasesJ", "in")
    E("CaseObjJ", "done", "TbCaseFlush2", "in")
    # the cases counter: b settles first, then the record read, then the add
    E("StateL", "out", "CasesRecL", "value")
    E("TbCaseFlush2", "out", "IncOneC2", "trigger")
    E("CasesRecL", "out", "GetCases", "record")
    E("CasesRecL", "out", "GetCases2", "record")
    E("GetCases", "value", "CaseAdd", "a")
    E("IncOneC2", "out", "CaseAdd", "b")
    E("CaseAdd", "out", "SetCases", "value")
    E("GetCases2", "value", "CaseCommaCmp", "value")
    E("GetCases2", "value", "TbCaseCommaBang", "in")
    E("CaseCommaCmp", "above", "GateCaseComma", "open")
    E("TbCaseCommaBang", "out", "TbCaseCommaBang2", "in")
    E("TbCaseCommaBang2", "out", "GateCaseComma", "in")
    E("GateCaseComma", "out", "CaseCommaC", "trigger")
    E("CaseCommaC", "out", "CasesJ", "in")
    E("SetCases", "record", "StateL", "value")
    E("SetCases", "record", "StateL", "release")
    E("SetCases", "record", "TbCaseResetKick", "in")

    # the case reset: caseOpen=false, cname='' — the entry kick sources a
    # real false bool (CaseFalseB), the record base is the current state
    E("TbCaseResetKick", "out", "CrKickC", "trigger")
    E("CrKickC", "out", "CaseFalseB", "value")
    E("CaseFalseB", "match", "SetCaseOpenF", "value")
    chain("StateL", ("SetCaseOpenF", "CaseFalseB", "match", "caseOpen"), [
        ("TbCr2", ("str", ""), "SetCNameE", "cname"),
    ], final=("TbCaseResetDone", "in"))
    E("EofFlagL", "out", "NotEof", "in")
    E("NotEof", "out", "GateEofInit", "open")
    E("EofFlagL", "out", "GateEofSuite", "open")
    E("GateEofInit", "out", "CaseInitM", "in1")
    E("GateEofSuite", "out", "EofL", "release")

    # the state shape initializes once from the empty-map record (MsgRec.out)
    # before any line pumps; the machinery needs real values, not missing,
    # on the fields it reads. The init chain owns the machine until done:
    # its final pumps the line loop.
    E("MsgRec", "out", "SetInit1", "record")
    E("MsgRec", "out", "TbInitKick2", "in")
    E("TbInitKick2", "out", "InitKickC", "trigger")
    E("InitKickC", "out", "InitFalseB", "value")
    E("InitFalseB", "match", "SetInit1", "value")
    chain("StateL", ("SetInit1", "InitFalseB", "match", "caseOpen"), [
        ("TbI2", ("int", 0), "SetInit2", "steps"),
        ("TbI3", ("int", 0), "SetInit3", "asserts"),
        ("TbI4", ("int", 0), "SetInit4", "cases"),
        ("TbI5", ("str", ""), "SetInit5", "stepPorts"),
        ("TbI6", ("str", ""), "SetInit6", "grpPort"),
        ("TbI7", ("false",), "SetInit7", "grpSecond"),
        ("TbI8", ("true",), "SetInit8", "firstSend"),
        ("TbI9", ("true",), "SetInit9", "firstGroup"),
        ("TbI10", ("false",), "SetInit10", "hasExpect"),
        ("TbI11", ("false",), "SetInit11", "hasFixture"),
    ], final=("StateL", "value"))
    # pump after the FULL init chain (TbI10/TbI11 write the last fields)
    E("SetInit11", "record", "TbCasePump", "in")


    # the membership loop's accumulate needs a false init at the send start
    # (the first send has no seen ports, so the OrSeen never fires)
    E("TbSendGo", "out", "SeenFalseC", "trigger")
    E("SeenFalseC", "out", "SeenFalseB", "value")
    E("SeenFalseB", "match", "SeenL", "value")

    # the send-append completion: the first-send flag := false, then pump
    E("TbSendGo3", "out", "FSKickC", "trigger")
    E("FSKickC", "out", "FSFalseB", "value")
    E("FSFalseB", "match", "SetFirstSendS", "value")
    # the write-back must land BEFORE the pump: the next line's membership
    # reads the fresh firstSend=false to decide the step comma
    E("SetFirstSendS", "record", "StateL", "value")
    E("SetFirstSendS", "record", "StateL", "release")
    # the record source is the append output, not the fan-out (stale records)
    E("SetStepPorts", "record", "SetFirstSendS", "record")
    E("SetFirstSendS", "record", "TbCasePump", "in")


if __name__ == "__main__":
    emit()
    print(render(existing_nodes()))
