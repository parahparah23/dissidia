#version 450
layout(local_size_x = 64) in;
layout(set = 0, binding = 0, std430) writeonly buffer Dst { uint d[]; } dst;
layout(set = 0, binding = 1, std430) readonly buffer Src { uint s[]; } src;
layout(push_constant) uniform PC { uint to, from, n, stride, fmask, umask; float t; } pc;
void main() {
    uint i = gl_GlobalInvocationID.x;
    if (i >= pc.n) return;
    uint m = pc.fmask | pc.umask, w = uint(bitCount(m)), a = pc.from + i * 2u * w, to = pc.to + i * pc.stride;
    while (m != 0u) {
        uint bit = uint(findLSB(m)), p = src.s[a], c = src.s[a + w];
        m &= m - 1u; a++;
        if (p == c) dst.d[to + bit] = c;
        else if (((pc.umask >> bit) & 1u) != 0u) dst.d[to + bit] = packUnorm4x8(mix(unpackUnorm4x8(p), unpackUnorm4x8(c), pc.t));
        else dst.d[to + bit] = floatBitsToUint(mix(uintBitsToFloat(p), uintBitsToFloat(c), pc.t));
    }
}
