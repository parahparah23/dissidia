#pragma once
// Blending the placement of an object (three axis rows and a position row, row vectors as the GE has them) between two
// gameplay frames. Element by element is right while it turns slowly; a fast turn blended that way pulls the object together in
// the middle (a blade that turns 90 degrees in a frame is 71 % of its length there). So every axis that turned gets its length
// back. Following the arc of the whole turn instead was measured against real frames in between (the logic at 120 Hz) and is no
// better: what turns that fast seldom keeps turning about one axis. The renderer (psp_ge_draw.cpp) and the replay's compute
// program (kBlendShader, vk/vkgl_core.cpp) use the same rule, so both ways of drawing a frame agree.

#include <cmath>

/// `m`: the straight blend of `a` and `b` at `t` (0: a, 1: b). `stride` = floats per row (3: GE state, 4: uniform matrices).
inline void psp_turn_axes(float* m, const float* a, const float* b, int stride, float t) {
    for (int k = 0; k < 3; k++) {
        const float* p = a + k * stride; const float* q = b + k * stride; float* o = m + k * stride;
        const float pp = p[0] * p[0] + p[1] * p[1] + p[2] * p[2], qq = q[0] * q[0] + q[1] * q[1] + q[2] * q[2], pq = p[0] * q[0] + p[1] * q[1] + p[2] * q[2];
        if (!(pp > 0.f && qq > 0.f) || (pq > 0.f && pq * pq >= 0.9801f * pp * qq)) continue;   // under 8 degrees: 0.25 % short at most
        const float la = std::sqrt(pp), lb = std::sqrt(qq), l = la + (lb - la) * t, oo = o[0] * o[0] + o[1] * o[1] + o[2] * o[2];
        const float* from = oo > 0.01f * l * l ? o : t < 0.5f ? p : q;   // turned right round: it points where it did at the nearer end
        const float g = l / (from == o ? std::sqrt(oo) : from == p ? la : lb);
        for (int j = 0; j < 3; j++) o[j] = from[j] * g;
    }
}
