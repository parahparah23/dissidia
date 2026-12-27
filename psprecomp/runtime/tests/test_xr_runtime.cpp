// Finding the headset software from its manifest (vk/psp_xr_runtime.h).
#include "../src/vk/psp_xr_runtime.h"
#include <cstdio>
#include <cstdlib>
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAILED line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)
using namespace psp_xr;
int main() {
    const std::string steam = R"({"file_format_version": "1.0.0", "runtime": {"VALVE_runtime_is_steamvr": true, "library_path" : "bin\\win64\\vrclient_x64.dll", "name": "SteamVR"}})";
    CHECK(manifest_value(steam, "library_path") == "bin\\win64\\vrclient_x64.dll");
    CHECK(manifest_steamvr(steam) && !manifest_steamvr(R"({"runtime":{"library_path":"/opt/w.so"}})"));
    CHECK(manifest_library(steam, "C:\\Steam\\steamxr_win64.json") == "C:\\Steam\\bin\\win64\\vrclient_x64.dll");
    CHECK(manifest_library(R"({"runtime":{"library_path":"C:\\Program Files\\Oculus\\r.dll"}})", "D:\\x.json") == "C:\\Program Files\\Oculus\\r.dll");
    CHECK(manifest_library(R"({"runtime":{"library_path":"../../../lib/libopenxr_monado.so"}})", "/usr/share/openxr/1/m.json") == "/usr/share/openxr/1/../../../lib/libopenxr_monado.so");
    CHECK(manifest_library(R"({"runtime":{"library_path":"/opt/w.so"}})", "/a/b.json") == "/opt/w.so");
    CHECK(manifest_library(R"({"runtime":{"library_path":"libopenxr_monado.so"}})", "/a/b.json") == "libopenxr_monado.so");
    CHECK(manifest_library("{}", "/a/b.json").empty() && manifest_library(R"({"library_path": 3})", "/a").empty() && manifest_library(R"({"library_path": "cut)", "/a").empty());
    CHECK(manifest_places("/x.json", "/c", "/h", nullptr) == std::vector<std::string>{"/x.json"});
    const auto p = manifest_places("", nullptr, "/h", nullptr);
    CHECK(p.size() == 6 && p[1] == "/h/.config/openxr/1/active_runtime.json" && p[3] == "/etc/xdg/openxr/1/active_runtime.json" && p[5] == "/etc/openxr/1/active_runtime.json");
    CHECK(manifest_places(nullptr, "/c", "/h", "/a::/b").size() == 8);
    std::puts("ok");
}
