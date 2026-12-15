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

MicroFlo::SubgraphDef *ComponentRegistry::addSubgraph(const char *name)
{
    if (!name || !name[0] || strlen(name) > MICROFLO_MAX_COMPONENT_NAME) {
        return 0;
    }
    if (subgraphCount_ >= MICROFLO_MAX_SUBGRAPHS) {
        return 0;
    }
    if (find(name) || findSubgraph(name)) {
        return 0; // duplicate component id
    }
    MicroFlo::SubgraphDef &def = subgraphs_[subgraphCount_++];
    memset(&def, 0, sizeof(def));
    strncpy(def.name, name, MICROFLO_MAX_COMPONENT_NAME);
    def.name[MICROFLO_MAX_COMPONENT_NAME] = '\0';
    // Metadata placeholder: valid id, no ports until the loader fills the
    // def from the graph's exported ports
    def.meta.name = def.name;
    def.meta.description = def.description;
    def.meta.inPortCount = 0;
    def.meta.outPortCount = 0;
    def.meta.ports = def.ports;
    return &def;
}

const MicroFlo::ComponentMeta *ComponentRegistry::find(const char *name) const
{
    for (int i = 0; i < count_; i++) {
        if (MicroFlo::componentIdEquals(entries_[i].meta->name, name)) {
            return entries_[i].meta;
        }
    }
    for (int i = 0; i < subgraphCount_; i++) {
        if (MicroFlo::componentIdEquals(subgraphs_[i].name, name)) {
            return &subgraphs_[i].meta;
        }
    }
    return 0;
}

const MicroFlo::SubgraphDef *ComponentRegistry::findSubgraph(const char *name) const
{
    if (!name) {
        return 0;
    }
    for (int i = 0; i < subgraphCount_; i++) {
        if (MicroFlo::componentIdEquals(subgraphs_[i].name, name)) {
            return &subgraphs_[i];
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
