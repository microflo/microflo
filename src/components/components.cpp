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
// io.hpp lands with the embedded I/O work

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
    ok &= registry.add(&XorMeta, []() -> Component * { return new Xor(); });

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

    // format/*
    ok &= registry.add(&RecordMeta, []() -> Component * { return new Record(); });
    ok &= registry.add(&TableMeta, []() -> Component * { return new Table(); });

    return ok;
}
