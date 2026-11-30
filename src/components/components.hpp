/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2026 Henri Bergius <henri.bergius@iki.fi>
 * MicroFlo may be freely distributed under the MIT license
 *
 * Built-in pure component set registration (doc/modernization.md §8.1):
 * flow/*, logic/*, math/*, msg/*, format/*, io/*. Components are declared
 * in their group headers; this unit is the compiled-in static table.
 */

#ifndef MICROFLO_COMPONENTS_H
#define MICROFLO_COMPONENTS_H

#include "microflo/component.hpp"

// Registers every built-in pure component into @registry.
// Returns false if the registry is too small for the built-in set.
bool registerPureComponents(ComponentRegistry &registry);

#endif // MICROFLO_COMPONENTS_H
