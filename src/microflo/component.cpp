/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 * MicroFlo may be freely distributed under the MIT license
 */

#include "component.hpp"
#include <string.h>

namespace MicroFlo {

bool componentIdEquals(const char *a, const char *b)
{
    if (!a || !b) {
        return false;
    }
    return strcmp(a, b) == 0;
}

int componentIdLength(const char *id)
{
    return id ? (int)strlen(id) : 0;
}

} // namespace MicroFlo

bool ComponentRegistry::add(const MicroFlo::ComponentMeta *meta, ComponentFactory factory)
{
    if (!meta || !factory || count_ >= MICROFLO_MAX_COMPONENTS) {
        return false;
    }
    if (find(meta->name)) {
        return false; // duplicate name
    }
    entries_[count_].meta = meta;
    entries_[count_].factory = factory;
    count_++;
    return true;
}

const MicroFlo::ComponentMeta *ComponentRegistry::find(const char *name) const
{
    for (int i = 0; i < count_; i++) {
        if (MicroFlo::componentIdEquals(entries_[i].meta->name, name)) {
            return entries_[i].meta;
        }
    }
    return 0;
}

MicroFlo::PortId MetaComponent::portIndex(const char *name) const
{
    for (int i = 0; i < meta_->inPortCount + meta_->outPortCount; i++) {
        if (MicroFlo::componentIdEquals(meta_->ports[i].name, name)) {
            return (MicroFlo::PortId)i;
        }
    }
    return -1;
}
