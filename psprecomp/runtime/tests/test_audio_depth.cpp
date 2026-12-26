// Unit tests for psp_audio_depth.h: the rules one by one, then half an hour of a modelled queue (device callbacks, the
// game's mixer thread with blocks of 512 frames, stalls of that thread) against the fixed depth.
#include "hle/psp_audio_depth.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>

static int g_checks = 0, g_failures = 0;
#define CHECK(c) do { g_checks++; if (!(c)) { g_failures++; std::printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static void play(AudioDepth& d, double seconds, double left) { for (double t = 0; t < seconds * 1000.0; t += 10.0) d.callback(10.0, left, true, false); }

// One half hour. The device takes `dev` ms at a time, every `dev` ms on average (its own clock ticks every 10 ms). The
// mixer thread fills the queue up to the depth, a block of 11.6 ms at a time, `cost` ms of work each; every `every` ms it
// stands still for up to `stall` ms.
struct Result { int underruns; double depth; };
static Result run(bool adapt, double dev, double cost, double every, double stall, unsigned seed) {
    constexpr double kBlock = 512.0 / 44.1, kEnd = 30.0 * 60.0 * 1000.0;
    std::mt19937 rng(seed); std::uniform_real_distribution<double> u(0.0, 1.0);
    AudioDepth d; double queue = 0.0, mixer_free = 0.0, owed = 0.0, next_stall = every, sum = 0.0; int under = 0, n = 0; bool primed = false;
    for (double t = 10.0; t < kEnd; t += 10.0) {
        while (true) {   // the mixer thread up to now
            const double target = adapt ? d.ms() : AudioDepth::kStart;
            if (queue > target) { mixer_free = std::max(mixer_free, t); break; }
            double begin = mixer_free;
            if (begin >= next_stall) { begin += stall * (0.7 + 0.3 * u(rng)); next_stall = begin + every * (0.5 + u(rng)); mixer_free = begin; }
            if (begin + cost > t) break;
            mixer_free = begin + cost; queue += kBlock;
        }
        for (owed += 10.0; owed >= dev; owed -= dev) {   // the device
            if (!primed) { if (queue >= 2 * kBlock) primed = true; else continue; }
            const bool dry = queue < dev; if (dry) { under++; primed = false; }
            queue = std::max(0.0, queue - dev);
            if (adapt) d.callback(dev, queue, true, dry);
        }
        sum += adapt ? d.ms() : AudioDepth::kStart; n++;
    }
    return {under, sum / n};
}

int main() {
    {   // down only when enough was left all the time, and slowly
        AudioDepth d; CHECK(d.ms() == 64);
        play(d, 9.9, 30.0); CHECK(d.ms() == 64);
        play(d, 0.2, 30.0); CHECK(d.ms() == 60);
        play(d, 60.0, 11.0); CHECK(d.ms() == 60);        // too little left: stays
        play(d, 500.0, 30.0); CHECK(d.ms() == AudioDepth::kLeast);
    }
    {   // one low point in a window is enough to stay
        AudioDepth d; play(d, 5.0, 30.0); d.callback(10.0, 3.0, true, false); play(d, 5.1, 30.0); CHECK(d.ms() == 64);
        play(d, 10.1, 30.0); CHECK(d.ms() == 60);
    }
    {   // silence (no producer) is no proof
        AudioDepth d; for (int i = 0; i < 100; i++) { play(d, 5.0, 30.0); d.callback(10.0, 0.0, false, false); } CHECK(d.ms() == 64);
    }
    {   // an underrun: up at once, and never back to that depth
        AudioDepth d; play(d, 45.0, 30.0); CHECK(d.ms() == 48);
        CHECK(d.callback(10.0, 0.0, true, true)); CHECK(d.ms() == 64);
        play(d, 1000.0, 30.0); CHECK(d.ms() == 56);
        CHECK(d.callback(10.0, 0.0, true, true)); play(d, 1000.0, 30.0); CHECK(d.ms() == 64);
        CHECK(!d.callback(10.0, 0.0, true, true)); CHECK(d.ms() == 64);
    }
    {   // an underrun at the fixed depth (a long stall) forbids nothing
        AudioDepth d; CHECK(!d.callback(10.0, 0.0, true, true)); play(d, 500.0, 30.0); CHECK(d.ms() == AudioDepth::kLeast);
    }
    {   // a load: the fixed depth, then quickly back to what was held before, but no further
        AudioDepth d; play(d, 45.0, 30.0); CHECK(d.ms() == 48);
        d.hold(); CHECK(d.ms() == 64);
        play(d, 3.1, 30.0); CHECK(d.ms() == 52);
        play(d, 5.0, 30.0); CHECK(d.ms() == 52);         // 48 was tried for 5 s only: the long window again
        play(d, 6.0, 30.0); CHECK(d.ms() == 48);
    }
    struct Case { const char* name; double cost, every, stall; } cases[] = {
        {"a fast machine", 0.5, 1e9, 0}, {"small delays (up to 8 ms, 3 a second)", 1.0, 300, 8}, {"15 ms stalls every 2 s", 1.5, 2000, 15},
        {"30 ms stalls every 5 s", 1.5, 5000, 30}, {"45 ms stalls every minute", 1.5, 60000, 45}, {"30 ms stalls every 5 min", 1.5, 300000, 30}, {"90 ms stalls every 30 s", 1.5, 30000, 90}};
    std::printf("half an hour of play, underruns and average depth:\n");
    for (const Case& c : cases) for (const double dev : {1024.0 / 44.1, 512.0 / 44.1}) {
        int fu = 0, au = 0; double ad = 0.0, most = 0.0; constexpr int N = 20;
        for (unsigned s = 0; s < N; s++) { const Result f = run(false, dev, c.cost, c.every, c.stall, s), a = run(true, dev, c.cost, c.every, c.stall, s); fu += f.underruns; au += a.underruns; ad += a.depth; most = std::max(most, double(a.underruns - f.underruns)); CHECK(a.underruns <= f.underruns + 5 + f.underruns / 4); }
        std::printf("  %-40s device %4.1f ms: fixed %5.1f, adapted %5.1f (at most %2.0f more), depth %4.1f ms\n", c.name, dev, double(fu) / N, double(au) / N, most, ad / N);
    }
    std::printf("audio depth: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
