// A small costume model built in memory, for the host tests of skin_model.cpp and skins.cpp.
#pragma once
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

using B = std::vector<uint8_t>;
template <class T> void put(B& b, T v) { const auto* p = reinterpret_cast<const uint8_t*>(&v); b.insert(b.end(), p, p + sizeof v); }
B words(std::initializer_list<uint32_t> w) { B b; for (uint32_t v : w) put(b, v); return b; }
B floats(std::initializer_list<float> w) { B b; for (float v : w) put(b, v); return b; }
B cat(std::initializer_list<B> l) { B b; for (auto& x : l) b.insert(b.end(), x.begin(), x.end()); return b; }
B cmd(uint16_t t, const B& p) { B b; put(b, t); put<uint16_t>(b, 0); put<uint32_t>(b, 8 + uint32_t(p.size())); b.insert(b.end(), p.begin(), p.end()); return b; }
B block(uint16_t t, std::string name, const B& body) {
    name.push_back('\0'); while (name.size() % 4) name.push_back('\0');
    const uint32_t hs = 16 + uint32_t(name.size());
    B b; put(b, t); put<uint16_t>(b, uint16_t(hs)); put<uint32_t>(b, hs + uint32_t(body.size())); const bool raw = t == 7 || t == 12; put<uint32_t>(b, raw ? hs + uint32_t(body.size()) : hs); put<uint32_t>(b, raw ? hs + 16 : hs);
    b.insert(b.end(), name.begin(), name.end()); b.insert(b.end(), body.begin(), body.end()); return b;
}
constexpr uint32_t ref(uint32_t type, uint32_t i) { return type << 16 | 1u << 12 | i; }

B gim(int w, int h) {   // one 8888 picture, not swizzled
    B img; for (uint16_t v : {0x30, 0, 3, 0}) put(img, v);
    put<uint16_t>(img, uint16_t(w)); put<uint16_t>(img, uint16_t(h)); while (img.size() < 0x1C) img.push_back(0);
    put<uint32_t>(img, 0x40); while (img.size() < 0x40) img.push_back(0); img.resize(0x40 + size_t(w) * h * 4, 0x55);
    auto blk = [](uint16_t id, const B& body) { B b; put(b, id); put<uint16_t>(b, 0); put<uint32_t>(b, 16 + uint32_t(body.size())); put<uint32_t>(b, 16 + uint32_t(body.size())); put<uint32_t>(b, 16); b.insert(b.end(), body.begin(), body.end()); return b; };
    B f; const char m[16] = {'M', 'I', 'G', '.', '0', '0', '.', '1', 'P', 'S', 'P'}; f.assign(m, m + 16);
    const B pic = blk(3, blk(4, img)); B r; put<uint16_t>(r, 2); put<uint16_t>(r, 0); put<uint32_t>(r, 16 + uint32_t(pic.size())); put<uint32_t>(r, 16); put<uint32_t>(r, 16);
    return cat({f, r, pic});
}
B objx(uint16_t bone) {   // one volume list (section 5) with one volume on that bone
    B vol = words({0}); put<uint16_t>(vol, 0); put(vol, bone); vol.resize(32, 0);
    const B list = cat({words({0, 0, 1, 0}), vol});
    return cat({words({0x01435341, 1, 0, 0}), words({5, 0, 32, uint32_t(list.size())}), list});
}
struct Opt { bool tri = false; /* the triangle has a size */  int bones = 3; float travel = 1.f; float frames = 20.f; uint32_t curve = 0xFFFF; uint16_t index = 2; uint32_t tex = 0; size_t pad = 0; int motions = 2; float other = 5.f; bool trans = true; int size = 16; uint32_t order = 0; uint16_t first = 0; int mesh_bones = 0; float place = 0.f; uint32_t shown = 0; bool blink = false; float rest = 0.f; int spare = 0;  bool empty = false; /* the first curve has no body */ };
// `first_name`: of motion 0; `first_other`: its value where the others have `other`. `nt`: more motions after them, with `nt_travel`.
struct NtOpt { std::string first_name = "_0"; float first_other = -1.f; std::vector<std::string> nt; float nt_travel = 1.f; };
B curve(int dims, std::initializer_list<float> k) { return block(0x000C, "c", cat({words({1, uint32_t(dims), uint32_t(k.size() / (dims + 1)), 0}), floats(k)})); }
// `mesh_bones`: as on the disc, the motions in one model and the mesh in a second one, with that many bones (more than `bones`: a costume's own).
// `spare`: curves that nothing uses, behind the others.
// `rest`: where bone 0, which the motions move, is in the model with the motions.
// `place`: where bone 1 is while no motion moves it; in the second model only, if there is one.
B model(const Opt& o = {}, const NtOpt& x = {}) {
    const auto bone_list = [&](int n, bool draws, bool placed, bool moved) { B bones; for (int i = 0; i < n; i++) {
        const bool t = i == o.bones - 1 && o.trans;
        B k = i && !t ? cmd(0x8041, words({ref(4, 0)})) : B{};
        if (i == 1 && placed && o.place != 0.f) k = cat({k, cmd(0x8048, floats({o.place, 0, 0}))});
        if (i == 0 && moved && o.rest != 0.f) k = cat({k, cmd(0x8048, floats({o.rest, 0, 0}))});
        if (i == 1 && o.shown) k = cat({k, cmd(0x8042, words({o.shown}))});
        if (i == 0 && draws) k = cat({k, cmd(0x8044, words({1, ref(4, 1)})), cmd(0x8045, cat({words({1}), floats({1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1})})), cmd(0x804E, words({ref(5, 0)}))});
        bones = cat({bones, block(4, t ? "trans_include" : "b" + std::to_string(i), k)});
    } return bones; };
    B spare; for (int i = 0; i < o.spare; i++) spare = cat({spare, curve(3, {0, 9, 9, float(i)})});
    B mot; for (int m = 0; m < o.motions + int(x.nt.size()); m++) {
        const std::string name = m >= o.motions ? x.nt[size_t(m - o.motions)] : m ? "_" + std::to_string(m) : x.first_name;
        const float other = m || x.first_other < 0 ? o.other : x.first_other, travel = m >= o.motions ? x.nt_travel : o.travel;
        const uint32_t tb = ref(4, uint32_t(o.bones - 1));
        mot = cat({mot, block(0x000B, name, cat({cmd(0x80B1, floats({0, o.frames})), cmd(0x80B2, floats({30})),
            cmd(0x80B3, words({ref(4, 0), 0x48, 0, 0x000C0000u | 0})), cmd(0x80B3, words({tb, 0x48, 0, 0x000C0000u | (o.curve == 0xFFFF ? 1u : o.curve)})),
            o.blink ? cmd(0x80B3, words({ref(4, 1), 0x42, 0, 0x000C0000u | 0})) : B{},
            o.empty ? block(0x000C, "c", {}) : curve(3, {0, 0, other, 0, 10, 1, other, 1}), curve(3, {0, 0, 0, 0, o.frames, 0, 0, travel}), spare}))});
    }
    // u8 weights x1, float positions: format word weight 1, position 3
    const uint32_t fmt = 3u << 7 | 1u << 9 | 16u << 24; B va = words({fmt, 3, 1, 0}); va.resize(va.size() + 48, 0);
    if (o.tri) for (int i = 0; i < 3; i++) { const float p[3] = {i == 1 ? 1.f : 0.f, i == 2 ? 2.f : 0.f, 0.f}; std::memcpy(&va[16 + size_t(i) * 16 + 4], p, 12); }
    B draw = words({ref(7, 0), 3 | o.order, 3, 1}); for (uint16_t i : {o.first, uint16_t(1), o.index, uint16_t(0)}) put(draw, i);
    const B part = block(5, "p", cat({block(6, "m", cat({cmd(0x8061, words({ref(8, 0)})), cmd(0x8062, words({1, 0})), cmd(0x8066, draw)})), block(7, "a", va)}));
    B img = gim(o.size, 16); img.resize(img.size() + o.pad, 0); img = cat({words({uint32_t(img.size())}), img});
    const B look = cat({part, block(8, "mat", block(9, "l", cmd(0x8091, words({ref(10, o.tex)})))), block(10, "t", cmd(0x8013, img))});
    const B models = !o.mesh_bones ? block(3, "model", cat({bone_list(o.bones, true, true, true), look, mot})) : cat({block(3, "_000", cat({bone_list(o.bones, false, false, true), mot})), block(3, "model-0", cat({bone_list(o.mesh_bones, true, true, false), look}))});
    const char mg[16] = {'O', 'M', 'G', '.', '0', '0', '.', '1', 'P', 'S', 'P'};
    return cat({B(mg, mg + 16), block(2, "file", models)});
}
