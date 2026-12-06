#pragma once
#include "core/types.h"
void moveToward(Vec& p, Vec target, float speed);
void moveAway(Vec& p, Vec from, float speed);
ActionOutcome act(World& w, int survivorIdx, const Percept& p, float elapsedSeconds = 1.f);
ActionOutcome zact(World& w, int zombieIdx, const ZPercept& p, float elapsedSeconds = 1.f);
