// Shared inside the leds component only.
#pragma once

namespace leds {

// Registers the led.* test commands and the "leds" status provider (commands.cpp). Called once from init().
void register_commands();

}  // namespace leds
