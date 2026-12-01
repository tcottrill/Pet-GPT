// Per-machine phosphor persistence: built-in defaults and pet.ini key names.
// Header-only and free of GL so it can be unit-tested.
#pragma once
#include <string>

struct PhosphorDefaults { float persistence, decayMs, tail, tailMs, bloom, bloomSpread, bloomTail, bloomCore; };

// The CBM 8296 row was fitted to a video of the real machine. Every other
// machine, and unknown ids, uses the settings tuned by eye on the PET 4032.
// Persistence and bloom (glow pyramid) share this per-machine table.
inline PhosphorDefaults phosphor_defaults(int modelId)
{
    if (modelId == 96) return { 1.00f, 1300.0f, 0.5f, 3000.0f, 0.35f, 1.0f, 0.6f, 0.0f };   // CBM 8296 (fitted)
    return { 0.04f, 100.0f, 0.0f, 100.0f, 0.05f, 1.0f, 0.096f, 0.0f };
}

// pet.ini [video] key for one persistence knob on one machine, e.g. "mono_persist_ms_m96".
inline std::string phosphor_key(const char* knobName, int modelId)
{
    return std::string(knobName) + "_m" + std::to_string(modelId);
}
