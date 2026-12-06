#pragma once
#include <algorithm>
#include <cmath>
#include <initializer_list>

struct Vec { float x = 0, y = 0, z = 0; };
// World-space squared distance: z is elevation / floor height in meters.
inline float dist2(Vec a, Vec b) {
    float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    return dx * dx + dy * dy + dz * dz;
}
inline float dist2XY(Vec a, Vec b) { float dx = a.x - b.x, dy = a.y - b.y; return dx * dx + dy * dy; }
inline float clamp01(float x) { return std::max(0.f, std::min(1.f, x)); }

// Response curves: turn a raw 0..1 input into "how much do I care".
inline float curveSigmoid(float x, float mid, float k) { return 1.f / (1.f + std::exp(-k * (x - mid))); }
inline float curvePow(float x, float e) { return std::pow(clamp01(x), e); }

// Multiply considerations with a compensation factor so actions with many
// considerations aren't unfairly penalized (Dave Mark's utility-AI trick).
inline float combine(std::initializer_list<float> cs) {
    float prod = 1.f;
    for (float c : cs) prod *= clamp01(c);
    float mod = 1.f - 1.f / (float)cs.size();
    return prod + (1.f - prod) * mod * prod;
}
