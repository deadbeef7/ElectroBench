// =============================================================================
// ElectroBench -- the Vita's first-launch shader prewarm (see prewarm.cxx).
// =============================================================================
#pragma once

#if defined(ELECTROBENCH_VITA) && defined(__vita__)

#include <SDL2/SDL.h>

namespace prewarm {
// Compiles every shader stage both scenes and the HDR camera need, drawing a
// segmented progress bar, and writes each program to the shader cache. Runs
// once per launch; later calls return immediately.
void Run(SDL_Window *window);
}  // namespace prewarm

#endif  // ELECTROBENCH_VITA && __vita__
