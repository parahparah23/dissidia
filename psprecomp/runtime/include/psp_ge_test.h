#pragma once
#include <cstdint>

/// Run the GE solid-fill self-test: processes a hand-crafted display list in rdram through the full GE pipeline and
/// verifies the output is the expected solid color. Returns true if the center pixel matches.
bool ge_run_self_test(uint8_t* rdram);
