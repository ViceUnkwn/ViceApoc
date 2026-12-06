#pragma once
#include "core/types.h"
// Utility scoring: one score per action, highest wins. TUNE HERE.
std::array<float, N_ACTIONS>  scoreActions(World& w, const Survivor& s, const Percept& p);
std::array<float, N_ZACTIONS> scoreZombie(World& w, const Zombie& z, const ZPercept& p);
