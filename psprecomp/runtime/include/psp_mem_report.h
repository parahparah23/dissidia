// What the process uses of the machine's memory, for the log, the performance overlay and tests.
#pragma once
#include <atomic>
#include <cstdint>

namespace psp_mem {

struct Use {                 // bytes, -1 = not known on this system
    int64_t resident = -1;   // in RAM now
    int64_t own = -1;        // without files and libraries, paged out or not. Windows counts all that was committed, Linux only what was touched
    int64_t peak = -1;       // the most that was resident so far
};
Use use();
int64_t system_ram(int64_t* available = nullptr);   // bytes of RAM in this machine, 0 = unknown

// What one big owner holds ("rollback", "menu pictures"): shown in the [MEM] line while not 0. The reference stays valid, so look it up once.
std::atomic<int64_t>& owner(const char* name);

// Prints "[MEM] <when>: resident 497 MB, own 1513 MB, peak 540 MB | rollback 84 MB, ...". For fixed moments (a scene starts or ends): it takes
// tens of microseconds. PSPRECOMP_MEM_LOG=<seconds> also prints a line that often, PSPRECOMP_MEM_MAP=1 adds the largest regions to every line.
void log(const char* when);

}  // namespace psp_mem
