/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 * MicroFlo may be freely distributed under the MIT license
 */

#include "components.hpp"

#include "flow.hpp"
#include "logic.hpp"
#include "math.hpp"
#include "msg.hpp"
#include "format.hpp"
#include "io.hpp"
#include "text.hpp"

bool registerPureComponents(ComponentRegistry &registry)
{
    bool ok = true;
    using namespace MicroFlo::Components;

    // flow/*
    ok &= registry.add(&GateMeta, []() -> Component * { return new Gate(); });
    ok &= registry.add(&SwitchMeta, []() -> Component * { return new Switch(); });
    ok &= registry.add(&DemuxMeta, []() -> Component * { return new Demux(); });
    ok &= registry.add(&MergeMeta, []() -> Component * { return new Merge(); });
    ok &= registry.add(&SplitMeta, []() -> Component * { return new Split(); });
    ok &= registry.add(&LatchMeta, []() -> Component * { return new Latch(); });
    ok &= registry.add(&OnceMeta, []() -> Component * { return new Once(); });
    ok &= registry.add(&DropRepeatMeta, []() -> Component * { return new DropRepeat(); });
    ok &= registry.add(&ToBangMeta, []() -> Component * { return new ToBang(); });
    ok &= registry.add(&ConstMeta, []() -> Component * { return new Const(); });

    // logic/*
    ok &= registry.add(&NotMeta, []() -> Component * { return new Not(); });
    ok &= registry.add(&AndMeta, []() -> Component * { return new And(); });
    ok &= registry.add(&OrMeta, []() -> Component * { return new Or(); });
    ok &= registry.add(&StickyMeta, []() -> Component * { return new Sticky(); });
    ok &= registry.add(&XorMeta, []() -> Component * { return new Xor(); });
    ok &= registry.add(&ToggleMeta, []() -> Component * { return new Toggle(); });

    // math/*
    ok &= registry.add(&CompareMeta, []() -> Component * { return new Compare(); });
    ok &= registry.add(&InRangeMeta, []() -> Component * { return new InRange(); });
    ok &= registry.add(&StrEqualMeta, []() -> Component * { return new StrEqual(); });
    ok &= registry.add(&AddMeta, []() -> Component * { return new Add(); });
    ok &= registry.add(&SubMeta, []() -> Component * { return new Sub(); });
    ok &= registry.add(&ClampMeta, []() -> Component * { return new Clamp(); });
    ok &= registry.add(&CountMeta, []() -> Component * { return new Count(); });

    // msg/*
    ok &= registry.add(&GetIntMeta, []() -> Component * { return new GetInt(); });
    ok &= registry.add(&GetStrMeta, []() -> Component * { return new GetStr(); });
    ok &= registry.add(&GetBoolMeta, []() -> Component * { return new GetBool(); });
    ok &= registry.add(&GetBytesMeta, []() -> Component * { return new GetBytes(); });
    ok &= registry.add(&SetFieldMeta, []() -> Component * { return new SetField(); });
    ok &= registry.add(&PackListMeta, []() -> Component * { return new PackList(); });
    ok &= registry.add(&KeyCountMeta, []() -> Component * { return new KeyCount(); });
    ok &= registry.add(&MsgRecordMeta, []() -> Component * { return new MsgRecord(); });

    // format/*
    ok &= registry.add(&RecordMeta, []() -> Component * { return new Record(); });
    ok &= registry.add(&TableMeta, []() -> Component * { return new Table(); });

    // text/*
    ok &= registry.add(&TextLinesMeta, []() -> Component * { return new TextLines(); });
    ok &= registry.add(&TextSplitMeta, []() -> Component * { return new TextSplit(); });
    ok &= registry.add(&TextScanMeta, []() -> Component * { return new TextScan(); });
    ok &= registry.add(&TextTrimMeta, []() -> Component * { return new TextTrim(); });
    ok &= registry.add(&TextStartsWithMeta, []() -> Component * { return new TextStartsWith(); });
    ok &= registry.add(&TextConcatMeta, []() -> Component * { return new TextConcat(); });
    ok &= registry.add(&TextFromIntMeta, []() -> Component * { return new TextFromInt(); });
    ok &= registry.add(&TextToIntMeta, []() -> Component * { return new TextToInt(); });
    ok &= registry.add(&TextJoinMeta, []() -> Component * { return new TextJoin(); });
    ok &= registry.add(&TextCutMeta, []() -> Component * { return new TextCut(); });
    ok &= registry.add(&DequoteMeta, []() -> Component * { return new TextDequote(); });
    ok &= registry.add(&JsonQuoteMeta, []() -> Component * { return new TextJsonQuote(); });
    ok &= registry.add(&DispatchMeta, []() -> Component * { return new TextDispatch(); });
    ok &= registry.add(&PairMeta, []() -> Component * { return new TextPair(); });
    ok &= registry.add(&FieldsMeta, []() -> Component * { return new TextFields(); });
    ok &= registry.add(&PickMeta, []() -> Component * { return new TextPick(); });
    ok &= registry.add(&ReplaceMeta, []() -> Component * { return new TextReplace(); });
    ok &= registry.add(&FormatMeta, []() -> Component * { return new TextFormat(); });

    // io/* (retained from microflo-core for standalone use)
    ok &= registry.add(&DigitalReadMeta, []() -> Component * { return new DigitalRead(); });
    ok &= registry.add(&DigitalWriteMeta, []() -> Component * { return new DigitalWrite(); });
    ok &= registry.add(&AnalogReadMeta, []() -> Component * { return new AnalogRead(); });
    ok &= registry.add(&PwmWriteMeta, []() -> Component * { return new PwmWrite(); });
    ok &= registry.add(&TimerMeta, []() -> Component * { return new Timer(); });

    return ok;
}
