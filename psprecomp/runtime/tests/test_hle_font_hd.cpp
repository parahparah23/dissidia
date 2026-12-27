// Host test for the HD text canvases of the sceFont HLE: includes psp_hle_font.cpp directly, draws glyphs into fake guest
// buffers and asks psp_font_hd_strip() for them, as the texture binder does. Build/run: runtime/tests/run_hle_font_hd.sh
#include "../src/hle/psp_hle_font.cpp"

static float g_scale = 4.0f;
float ge_draw_render_scale() { return g_scale; }
float ge_draw_chosen_scale() { return g_scale; }
void psp_hle_register(const char*, HleFunc) {}

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static std::vector<uint8_t> mem(PSP_MEM_SIZE);
static uint8_t* R = mem.data();
static constexpr int W = 64, H = 16, BPL = W / 2;
static constexpr uint32_t IMG = 0x08800000, A1 = 0x08810000, B1 = 0x08820000;

static uint32_t call(HleFunc fn, uint32_t a0, uint32_t a1 = 0, uint32_t a2 = 0, uint32_t a3 = 0) {
    static recomp_context c;
    c.r[4] = a0; c.r[5] = a1; c.r[6] = a2; c.r[7] = a3;
    fn(R, &c);
    return (uint32_t)c.r[2];
}
// Clears the buffer and draws one character into it, as the game does for each new text.
static void text(uint32_t font, uint32_t buf, char ch, int w = W) {
    std::memset(R + psp_off(buf), 0, w / 2 * H);
    psp_mem_write<uint32_t>(R, IMG, 0);
    psp_mem_write<int32_t>(R, IMG + 4, 0);
    psp_mem_write<int32_t>(R, IMG + 8, 2 * 64);
    psp_mem_write<uint16_t>(R, IMG + 12, w);
    psp_mem_write<uint16_t>(R, IMG + 14, H);
    psp_mem_write<uint16_t>(R, IMG + 16, w / 2);
    psp_mem_write<uint32_t>(R, IMG + 20, buf);
    CHECK(call(h_GetCharGlyphImage, font, ch, IMG) == 0);
}
static bool hd(uint32_t buf) {
    std::vector<uint8_t> cov; int w = 0, h = 0;
    const uint32_t off = psp_off(buf);
    if (!psp_font_hd_strip(R + off, PSP_MEM_SIZE - off, W, H, W, cov, w, h)) return false;
    return w == W * 4 && h == H * 4 && std::any_of(cov.begin(), cov.end(), [](uint8_t v) { return v > 0; });
}

int main() {
    const uint32_t font = call(h_Open, call(h_NewLib, 0), 5);
    text(font, A1, '2');
    CHECK(hd(A1));
    // Two buffers with the same text; one of them gets another text: the other one stays HD, whichever was drawn first.
    text(font, B1, '2');
    text(font, B1, '3');
    CHECK(hd(A1));
    CHECK(hd(B1));
    text(font, B1, '2');
    text(font, A1, '4');
    CHECK(hd(B1));
    // A buffer reused at another size does not hide the other owner of its old text (A1 is the lower address).
    text(font, A1, '7');
    text(font, B1, '7');
    text(font, A1, '7', W * 2);
    CHECK(hd(B1));
    // A text that is in no buffer any more is not found.
    text(font, B1, '5');
    uint32_t C1 = 0x08830000;
    text(font, C1, '2');
    std::vector<uint8_t> copy(R + psp_off(C1), R + psp_off(C1) + BPL * H);
    text(font, C1, '6');
    std::vector<uint8_t> cov; int w, h;
    CHECK(!psp_font_hd_strip(copy.data(), copy.size(), W, H, W, cov, w, h));
    // The render scale goes up, then down, while a text stays: it keeps the scale it was drawn at (read outside the canvas before).
    text(font, C1, '8');
    for (float s : {6.0f, 3.0f}) { g_scale = s; CHECK(hd(C1)); }
    text(font, C1, '8');
    CHECK(!hd(C1));   // drawn again: 3x now
    printf(g_fail ? "%d FAILED\n" : "test_hle_font_hd: all passed\n", g_fail);
    return g_fail != 0;
}
