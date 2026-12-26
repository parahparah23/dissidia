// Windows: a getenv that remembers its answers.
//
// The C runtime's own getenv takes a lock and compares the name with every variable of the environment, a microsecond or
// more per call. The game's hooks ask for hundreds of debug switches per frame (several of them once per game function),
// which cost up to half of the game thread's time in a battle. This definition is linked before the import library's.
//
// Answers are kept per name for as long as g_psp_env_gen stands still (psp_env_gen.h: bumped by the few places that change a
// variable). The nodes are never freed: one per name and change, a few hundred in all.
#ifdef _WIN32
#include <windows.h>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include "psp_env_gen.h"

namespace {
struct Node { uint32_t hash; unsigned gen; char* value; Node* next; char name[1]; };
constexpr uint32_t kBuckets = 4096;
std::atomic<Node*> g_bucket[kBuckets];
using GetEnv = char* (__cdecl*)(const char*);
char* crt_getenv(const char* name) {
    static const GetEnv real = [] {
        HMODULE m = GetModuleHandleW(L"ucrtbase.dll");
        if (!m) m = LoadLibraryW(L"ucrtbase.dll");
        return m ? reinterpret_cast<GetEnv>(reinterpret_cast<void*>(GetProcAddress(m, "getenv"))) : nullptr;
    }();
    return real ? real(name) : nullptr;
}
}  // namespace

extern "C" char* __cdecl getenv(const char* name) {
    if (!name) return nullptr;
    uint32_t h = 2166136261u;
    const char* p = name;
    for (; *p; ++p) h = (h ^ static_cast<unsigned char>(*p)) * 16777619u;
    const size_t len = static_cast<size_t>(p - name);
    const unsigned gen = g_psp_env_gen.load(std::memory_order_acquire);
    std::atomic<Node*>& b = g_bucket[(h ^ h >> 15) & (kBuckets - 1)];
    Node* head = b.load(std::memory_order_acquire);
    for (Node* n = head; n; n = n->next)
        if (n->hash == h && n->gen == gen && !std::memcmp(n->name, name, len + 1)) return n->value;
    char* v = crt_getenv(name);
    if (Node* n = static_cast<Node*>(std::malloc(sizeof(Node) + len))) {
        n->hash = h; n->gen = gen; n->value = v; std::memcpy(n->name, name, len + 1);
        n->next = head;
        while (!b.compare_exchange_weak(n->next, n, std::memory_order_release, std::memory_order_acquire)) {}
    }
    return v;
}
#endif
