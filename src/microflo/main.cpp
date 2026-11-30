/* MicroFlo - Flow-Based Programming for microcontrollers
 * Copyright (c) 2013 Jon Nordby <jononor@gmail.com>
 * MicroFlo may be freely distributed under the MIT license
 *
 * Stub firmware entry point for PlatformIO compile checks of this library.
 * Mirrors microReticulum's src main: only active when building the library
 * project directly (LIBRARY_TEST), never in test builds (PIO_UNIT_TESTING)
 * or in real firmware, which supplies its own setup()/loop().
 */

#if defined(LIBRARY_TEST) && !defined(PIO_UNIT_TESTING)

#ifdef ARDUINO
#include <Arduino.h>

// Weak definitions: when a lib_deps dependency (e.g. microReticulum's own
// LIBRARY_TEST stub) or a real firmware provides strong setup()/loop(),
// those win. Keeps `pio run` compile checks linking without collisions.
void setup() __attribute__((weak));
void loop() __attribute__((weak));

void setup() {
	Serial.begin(115200);
	while (!Serial) {
		if (millis() > 2000) {
			break;
		}
		delay(10);
	}
	delay(2000);

	Serial.print("\nSilly rabbit, MicroFlo is a library!\n\nSee the examples directory for example programs that make use of this library.\n\n");
}
void loop() {
}

#else

#include <stdio.h>

int main(void) {
	printf("\nSilly rabbit, MicroFlo is a library!\n\nSee the examples directory for example programs that make use of this library.\n\n");
	return 0;
}

#endif

#endif

#include "microflo.h"

// Legacy component-factory seam (0.6.x codegen placeholder).
// The 2.0 engine replaces this with the compiled-in string-id component
// registry (doc/modernization.md §6.3); this stub only exists so the
// legacy core links while that migration is in progress.
Component *createComponent(MicroFlo::ComponentId id) {
	(void)id;
	return NULL;
}
