#version 450
layout(local_size_x = 64) in;
struct Job { uint dst; uint n; uint kind; uint pad; vec4 a[4]; vec4 b[4]; };
layout(set = 0, binding = 0, std430) writeonly buffer Dst { vec4 d[]; } dst;
layout(set = 0, binding = 1, std430) readonly buffer Jobs { Job j[]; } jobs;
layout(push_constant) uniform PC { float t; uint n; uint kind; uint projs; mat4 turn; } pc;   // kind 0: the blend; 2..4: the late turn of that kind of job
void main() {
    uint i = gl_GlobalInvocationID.x;
    if (i >= pc.n) return;
    uint to = jobs.j[i].dst, n = jobs.j[i].n, kind = jobs.j[i].kind;
    if (kind >= 2u) {
        bool turns = ((pc.projs >> jobs.j[i].pad) & 1u) != 0u;
        if (pc.kind != (turns ? kind : 0u)) return;
        if (turns) {
            mat4 m;
            for (uint k = 0u; k < 4u; ++k) { vec4 a = jobs.j[i].a[k], b = jobs.j[i].b[k]; m[k] = a + (b - a) * pc.t; }
            for (uint k = 0u; k < 4u; ++k) dst.d[to + k] = m * pc.turn[k];
            return;
        }
    } else if (pc.kind != 0u) return;
    if (kind == 1u) {   // psp_turn_axes (psp_turn.h)
        for (uint k = 0u; k < 3u; ++k) {
            vec3 a = jobs.j[i].a[k].xyz, b = jobs.j[i].b[k].xyz, o = a + (b - a) * pc.t;
            float aa = dot(a, a), bb = dot(b, b), ab = dot(a, b);
            if (aa > 0.0 && bb > 0.0 && !(ab > 0.0 && ab * ab >= 0.9801 * aa * bb)) {
                float la = sqrt(aa), lb = sqrt(bb), l = la + (lb - la) * pc.t, oo = dot(o, o);
                o = oo > 0.01 * l * l ? o * (l / sqrt(oo)) : pc.t < 0.5 ? a * (l / la) : b * (l / lb);
            }
            dst.d[to + k] = vec4(o, 0.0);
        }
        vec3 p = jobs.j[i].a[3].xyz, q = jobs.j[i].b[3].xyz;
        dst.d[to + 3u] = vec4(p + (q - p) * pc.t, 1.0);
        return;
    }
    for (uint k = 0u; k < n; ++k) { vec4 a = jobs.j[i].a[k], b = jobs.j[i].b[k]; dst.d[to + k] = a + (b - a) * pc.t; }
}
