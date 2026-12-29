// Host test for the custom-driver module (psp_gpu_driver): the GitHub release list parser, meta.json, and unpacking an adrenotools
// package (deflate zip) without trusting any path inside it. No network, no Android.
#include "psp_gpu_driver.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>
#include <unistd.h>

using namespace psp_gpu;

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

// zipfile.ZIP_DEFLATED: meta.json, sub/vulkan.ad07xx.so (ELF magic + 800 bytes), ../evil.so
static const unsigned char k_zip[] = {
0x50,0x4b,0x03,0x04,0x14,0x00,0x00,0x00,0x08,0x00,0x05,0x06,0x6c,0x5d,0xb3,0x72,
0x58,0xcb,0x67,0x00,0x00,0x00,0x74,0x00,0x00,0x00,0x09,0x00,0x00,0x00,0x6d,0x65,
0x74,0x61,0x2e,0x6a,0x73,0x6f,0x6e,0xab,0x56,0x2a,0x4e,0xce,0x48,0xcd,0x4d,0x0c,
0x4b,0x2d,0x2a,0xce,0xcc,0xcf,0x53,0xb2,0x32,0xd4,0x51,0xca,0x4b,0xcc,0x4d,0x55,
0xb2,0x52,0x0a,0x49,0x2d,0x2e,0x51,0x08,0x29,0x2d,0xca,0xcb,0x2c,0x50,0xd2,0x51,
0x4a,0x29,0xca,0x2c,0x4b,0x2d,0x82,0x2b,0x53,0x0a,0x2b,0xcd,0xc9,0x4e,0xcc,0x53,
0x30,0xd4,0x33,0xd1,0x33,0x04,0x4a,0xe7,0x66,0xe6,0x39,0x16,0x64,0x2a,0x59,0x19,
0x99,0xeb,0x28,0xe5,0x64,0x26,0x15,0x25,0x16,0x55,0xfa,0x41,0x8c,0x29,0x03,0x2b,
0xd4,0x4b,0x4c,0x31,0x30,0xaf,0xa8,0xd0,0x2b,0xce,0x57,0xaa,0x05,0x00,0x50,0x4b,
0x03,0x04,0x14,0x00,0x00,0x00,0x08,0x00,0x05,0x06,0x6c,0x5d,0xb7,0xc0,0x87,0x25,
0x10,0x00,0x00,0x00,0x24,0x03,0x00,0x00,0x14,0x00,0x00,0x00,0x73,0x75,0x62,0x2f,
0x76,0x75,0x6c,0x6b,0x61,0x6e,0x2e,0x61,0x64,0x30,0x37,0x78,0x78,0x2e,0x73,0x6f,
0xab,0x77,0xf5,0x71,0x4b,0x4c,0x4a,0x4e,0x19,0xc5,0xa3,0x78,0x14,0x63,0xc7,0x00,
0x50,0x4b,0x03,0x04,0x14,0x00,0x00,0x00,0x08,0x00,0x05,0x06,0x6c,0x5d,0x83,0x16,
0xdc,0x8c,0x03,0x00,0x00,0x00,0x01,0x00,0x00,0x00,0x0a,0x00,0x00,0x00,0x2e,0x2e,
0x2f,0x65,0x76,0x69,0x6c,0x2e,0x73,0x6f,0xab,0x00,0x00,0x50,0x4b,0x01,0x02,0x14,
0x03,0x14,0x00,0x00,0x00,0x08,0x00,0x05,0x06,0x6c,0x5d,0xb3,0x72,0x58,0xcb,0x67,
0x00,0x00,0x00,0x74,0x00,0x00,0x00,0x09,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
0x00,0x00,0x00,0x80,0x01,0x00,0x00,0x00,0x00,0x6d,0x65,0x74,0x61,0x2e,0x6a,0x73,
0x6f,0x6e,0x50,0x4b,0x01,0x02,0x14,0x03,0x14,0x00,0x00,0x00,0x08,0x00,0x05,0x06,
0x6c,0x5d,0xb7,0xc0,0x87,0x25,0x10,0x00,0x00,0x00,0x24,0x03,0x00,0x00,0x14,0x00,
0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x80,0x01,0x8e,0x00,0x00,0x00,
0x73,0x75,0x62,0x2f,0x76,0x75,0x6c,0x6b,0x61,0x6e,0x2e,0x61,0x64,0x30,0x37,0x78,
0x78,0x2e,0x73,0x6f,0x50,0x4b,0x01,0x02,0x14,0x03,0x14,0x00,0x00,0x00,0x08,0x00,
0x05,0x06,0x6c,0x5d,0x83,0x16,0xdc,0x8c,0x03,0x00,0x00,0x00,0x01,0x00,0x00,0x00,
0x0a,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x80,0x01,0xd0,0x00,
0x00,0x00,0x2e,0x2e,0x2f,0x65,0x76,0x69,0x6c,0x2e,0x73,0x6f,0x50,0x4b,0x05,0x06,
0x00,0x00,0x00,0x00,0x03,0x00,0x03,0x00,0xb1,0x00,0x00,0x00,0xfb,0x00,0x00,0x00,
0x00,0x00
};

int main() {
    // release list
    {
        const char* js = R"([{"tag_name":"v1","name":"Turnip v26 R8","published_at":"2026-01-08T01:03:08Z","assets":[
            {"name":"Turnip_v26_R8.zip","size":3478359,"browser_download_url":"https://github.com/x/y/releases/download/v1/Turnip_v26_R8.zip"},
            {"name":"notes.txt","size":10,"browser_download_url":"https://github.com/x/y/releases/download/v1/notes.txt"},
            {"name":"huge.zip","size":999999999,"browser_download_url":"https://github.com/x/y/releases/download/v1/huge.zip"},
            {"name":"http.zip","size":10,"browser_download_url":"http://insecure/http.zip"}]},
            {"tag_name":"v0","name":"","published_at":"2025-12-26T01:13:15Z","assets":[
            {"name":"../a b.zip","size":5,"browser_download_url":"https://github.com/x/y/a.zip"}]}])";
        std::vector<Remote> v;
        std::string err;
        CHECK(parse_releases(js, &v, &err));
        CHECK(v.size() == 2);
        if (v.size() == 2) {
            CHECK(v[0].id == "Turnip_v26_R8" && v[0].size == 3478359 && v[0].published == "2026-01-08T01:03:08Z");
            CHECK(v[1].id == "_a_b" || v[1].id == "a_b" || v[1].id.find('/') == std::string::npos);
            CHECK(v[1].id.find("..") == std::string::npos);
        }
        std::vector<Remote> none;
        CHECK(!parse_releases("{\"message\":\"API rate limit exceeded\"}", &none, &err) && err == "API rate limit exceeded");
        CHECK(!parse_releases("[{", &none, &err));
    }
    // curate: variants and newer-generation packages dropped, Turnip first, Qualcomm last, readable names
    {
        auto mk = [](const char* id, const char* date) { Remote r; r.id = id; r.name = id; r.published = date; r.size = 1; return r; };
        std::vector<Remote> v{mk("Qualcomm_840_adpkg", "2026-01-14"), mk("turnip_a8xx", "2026-01-08"), mk("Turnip_v26.0.0_R8", "2026-01-08"),
                              mk("Turnip_v26.0.0_R8_Gmem", "2026-01-08"), mk("Turnip_v26.0.0_R8_Sysmem", "2026-01-08"), mk("Turnip_v26.0.0_R7", "2025-12-26"),
                              mk("Turnip_v26.0.0_R7", "2025-12-26"), mk("Other_driver", "2026-02-01")};
        std::vector<Remote> a = v;
        curate(&a, 7);
        CHECK(a.size() == 4);
        if (a.size() == 4) CHECK(a[0].id == "Turnip_v26.0.0_R8" && a[1].id == "Turnip_v26.0.0_R7" && a[2].id == "Other_driver" && a[3].id == "Qualcomm_840_adpkg");
        if (!a.empty()) CHECK(a[0].name == "Turnip v26.0.0 R8");
        std::vector<Remote> b = v;
        curate(&b, 8);
        CHECK(b.size() == 5);   // a8xx kept on an Adreno 8xx
        std::vector<Remote> c = v;
        curate(&c, 0);
        CHECK(c.size() == 5);   // unknown generation: keep all
    }
    // Gen8 is another name for the 8xx; a maker with many builds leaves room for the others; same day: the later one first
    {
        std::vector<Remote> v;
        for (int i = 0; i < 20; i++) { Remote r; r.id = "Turnip_a" + std::to_string(i); r.repo = "x/a"; r.published = "2026-12-28T" + std::to_string(10 + i % 14) + ":00:00Z"; v.push_back(r); }
        Remote b; b.id = "Turnip_b"; b.repo = "x/b"; b.published = "2025-01-01T00:00:00Z"; v.push_back(b);
        Remote g; g.id = "Turnip_Gen8_V41"; g.repo = "x/b"; g.published = "2026-12-29T00:00:00Z"; v.push_back(g);
        curate(&v, 7);
        CHECK(v.size() == 13 && v.back().id == "Turnip_b" && v[0].id == "Turnip_a13");
    }
    // which drivers a phone is offered
    {
        Gpu a; a.adreno = true; a.vulkan = "adreno";
        CHECK(feeds_for(a).find("K11MCH1/AdrenoToolsDrivers") == 0 && feeds_for(a).find("freesilicon") == std::string::npos);
        Gpu p; p.vulkan = "powervr"; p.soc = "Tensor G5";
        CHECK(feeds_for(p) == "freesilicon/mesa");
        p.soc = "Tensor G6"; CHECK(feeds_for(p) == "freesilicon/mesa");
        p.soc = "MT6855"; CHECK(feeds_for(p).empty());          // an older PowerVR: FreePVR does not run on it
        Gpu m; m.vulkan = "mali"; m.mali = "Mali-G925 12 cores r0p1 0xD830\n";
        CHECK(feeds_for(m) == "adesyaefull/panvk-kbase-android-g925-release");
        m.mali = "Mali-G715 7 cores\n"; CHECK(feeds_for(m).empty());
        CHECK(feeds_for(Gpu{}).empty());
    }
    // Compare Drivers: every driver once, the close ones again the other way round, a crash costs one turn
    {
        Compare c; c.level = 3;
        for (const char* id : {"", "a", "b", "bad"}) { Compared e; e.id = id; c.list.push_back(e); }
        auto run = [&](int i, double f0, double f1) { CHECK(compare_next(c) == i); Compared& e = c.list[size_t(i)]; e.fps[0] += f0; e.fps[1] += f1; e.low = f0 - 5; e.runs++; c.at = i; Compare d; CHECK(compare_load(compare_save(c), &d) && compare_save(d) == compare_save(c)); c = d; };
        CHECK(compare_best(c) == -1);
        run(0, 60, 40); run(1, 57, 52); run(2, 30, 20);
        CHECK(compare_next(c) == 3); c.list[3].failed = true;
        run(1, 63, 50); run(0, 58, 42);
        CHECK(compare_next(c) == -1 && compare_best(c) == 1);          // the same at the player's level, faster one above
        c.list[1].fps[1] = 82; CHECK(compare_best(c) == 0);              // no real difference: the phone's own
        c.list[2].fps[0] = 70; CHECK(compare_best(c) == 2);
        for (auto& e : c.list) e.failed = true;
        CHECK(compare_next(c) == -1 && compare_best(c) == -1);
        Compare one; one.list.push_back({}); one.list[0].runs = 1; one.list[0].fps[0] = 60; CHECK(compare_next(one) == -1);
        for (const char* bad : {"", "3,0,0", "3,9,0|,0,0,0,0,0", "3,0,0|../x,0,0,0,0,0", "3,0,0|a,0,0"}) CHECK(!compare_load(bad, &one));
        std::vector<Remote> v;
        for (auto [id, repo] : {std::pair{"Turnip_9", "x/a"}, {"Turnip_8", "x/a"}, {"other_1", "x/b"}, {"Qualcomm_1", "x/c"}}) { Remote r; r.id = id; r.repo = repo; v.push_back(r); }
        const auto p = compare_picks(v);
        CHECK(p.size() == 2 && p[0].id == "Turnip_9" && p[1].id == "other_1");
    }
    CHECK(short_name("freepvr-volcanic-android-arm64-079c657e.adpkg") == "freepvr-079c657e");
    CHECK(short_name("SyaVK-G925-Kbase-Android-csf-v0.0.5-r1") == "SyaVK-G925-v0.0.5-r1" && short_name("Turnip_v26.0.0_R8") == "Turnip v26.0.0 R8");
    // meta.json
    {
        Installed in;
        CHECK(parse_meta(R"({"name":"N","driverVersion":"V","minApi":27,"libraryName":"vulkan.x.so"})", &in) && in.library == "vulkan.x.so" && in.min_api == 27);
        CHECK(!parse_meta(R"({"name":"N","libraryName":"../x.so"})", &in));
        CHECK(!parse_meta(R"({"name":"N"})", &in));
        CHECK(parse_meta(R"({"name":"\u00e9\ud83d\ude00","libraryName":"a.so"})", &in) && in.name.size() == 6);
    }
    CHECK(sanitize_id("../../etc/passwd") == "_.._etc_passwd" || sanitize_id("../../etc/passwd").find('/') == std::string::npos);
    CHECK(sanitize_id(".hidden") == "hidden");
    // unpack
    {
        char tmpl[] = "/tmp/gpudrvXXXXXX";
        const char* base = mkdtemp(tmpl);
        CHECK(base != nullptr);
        std::string dir = std::string(base) + "/pkg";
        std::vector<uint8_t> z(k_zip, k_zip + sizeof k_zip);
        Installed in;
        std::string err;
        CHECK(unpack_package(z, dir, &in, &err));
        CHECK(in.name == "Test Turnip" && in.library == "vulkan.ad07xx.so");
        FILE* f = std::fopen((dir + "/vulkan.ad07xx.so").c_str(), "rb");
        CHECK(f != nullptr);
        if (f) { char b[8]; CHECK(std::fread(b, 1, 8, f) == 8 && !std::memcmp(b, "\x7f" "ELFabcd", 8)); std::fclose(f); }
        CHECK(access((std::string(base) + "/evil.so").c_str(), F_OK) != 0 && access((dir + "/evil.so").c_str(), F_OK) != 0);   // nothing but meta + library
        // installed() sees it under PSPRECOMP_GPU_DRIVER_DIR
        setenv("PSPRECOMP_GPU_DRIVER_DIR", base, 1);
        auto v = installed();
        CHECK(v.size() == 1 && v[0].id == "pkg" && v[0].name == "Test Turnip");
        CHECK(psp_gpu::remove("pkg"));
        CHECK(installed().empty());
        CHECK(!psp_gpu::remove("../x"));
        // the app's own package: unpacked once, under its name; put back when its library is gone
        const std::string own = std::string(base) + "/" + sanitize_id("Test Turnip"), lib = own + "/vulkan.ad07xx.so";
        CHECK(!bundled() && install_bundled(z, &err) && bundled() && installed().size() == 1 && access(lib.c_str(), F_OK) == 0);
        { FILE* m = std::fopen(lib.c_str(), "ab"); CHECK(m != nullptr); if (m) { std::fputc('x', m); std::fclose(m); } }
        struct stat st; CHECK(install_bundled(z, &err) && stat(lib.c_str(), &st) == 0 && st.st_size == 805);   // the same one is left alone
        unlink(lib.c_str());
        CHECK(install_bundled(z, &err) && stat(lib.c_str(), &st) == 0 && st.st_size == 804);
        CHECK(!install_bundled(std::vector<uint8_t>(100, 0), &err));
        CHECK(psp_gpu::remove(sanitize_id("Test Turnip")));
        // added from a file: named after its meta.json, our copy of the file goes, a damaged one leaves the installed driver alone
        {
            const std::string f = std::string(base) + "/picked.archive";
            auto put = [&](const std::vector<uint8_t>& d) { FILE* o = std::fopen(f.c_str(), "wb"); CHECK(o != nullptr); if (o) { std::fwrite(d.data(), 1, d.size(), o); std::fclose(o); } };
            auto run = [&](bool del) { install_file(f, del); while (status().state == Status::Busy) usleep(1000); return status(); };
            put(z);
            Status st = run(true);
            CHECK(st.state == Status::Done && st.installed_id == "Test_Turnip-Vulkan_1.4.1" && access(f.c_str(), F_OK) != 0);
            CHECK(installed().size() == 1 && installed()[0].id == st.installed_id);
            put(std::vector<uint8_t>(z.begin(), z.begin() + long(z.size() / 2)));
            st = run(false);
            CHECK(st.state == Status::Error && st.installed_id.empty() && installed().size() == 1 && access(f.c_str(), F_OK) == 0);
            unlink(f.c_str());
            CHECK(run(true).state == Status::Error);
            CHECK(psp_gpu::remove("Test_Turnip-Vulkan_1.4.1"));
            Installed d; d.name = "FreePVR \xe2\x80\x94 FreeSilicon.org"; d.version = "27.0.0-devel-079c657e";
            CHECK(file_id(d) == "FreePVR_FreeSilicon.org-27.0.0-devel-079c657e");
            d.name = "../.."; d.version = ""; CHECK(file_id(d).find('/') == std::string::npos && file_id(d)[0] != '.');
        }
        // damaged input
        std::vector<uint8_t> bad = z;
        bad.resize(bad.size() / 2);
        CHECK(!unpack_package(bad, dir + "2", &in, &err));
        CHECK(!unpack_package(std::vector<uint8_t>(100, 0), dir + "3", &in, &err));
        // crash marker
        CHECK(!crashed("pkg"));
        std::string cmd = std::string("rm -rf ") + base;
        if (std::system(cmd.c_str())) {}
    }
    // which chips draw without tiles under Turnip: the big Adreno 7xx (measured on the 740), nothing we have not measured the like of
    CHECK(direct_drawing("Adreno740v2") && direct_drawing("Adreno730") && direct_drawing("Adreno750v1"));
    CHECK(!direct_drawing("Adreno710") && !direct_drawing("Adreno725v1") && !direct_drawing("Adreno660v2") && !direct_drawing("Adreno830") && !direct_drawing("Adreno7") && !direct_drawing(""));
    std::printf(g_fail ? "FAILED (%d)\n" : "OK\n", g_fail);
    return g_fail ? 1 : 0;
}
