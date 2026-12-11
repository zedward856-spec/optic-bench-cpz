// Optic Bench self-test: every workload against known answers, the score maths, the result
// JSON, the history file, the id hashing, and a quick pass of every screenless test.
//   optic_bench_selftest            run the checks (exit 0 = all passed)
//   optic_bench_selftest --answers  print the workloads' answers (to set the constants)
#include "bench/bench.h"
#include "bench/board.h"
#include "bench/gpu.h"
#include "bench/workloads.h"
#include "view/velvet/json_lite.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <string>
#include <thread>
#include <cctype>
#include <sys/stat.h>
#include <unistd.h>

using namespace bench;

namespace {

int g_checks = 0, g_failed = 0;
void check(bool ok, const char* what, const char* file, int line) {
    ++g_checks;
    if (!ok) {
        ++g_failed;
        std::printf("FAIL %s:%d  %s\n", file, line, what);
    }
}
#define CHECK(x) check((x), #x, __FILE__, __LINE__)
#define SECTION(name) std::printf("== %s\n", name)

std::string hex(const uint8_t* d, size_t n) {
    static const char* k = "0123456789abcdef";
    std::string s;
    for (size_t i = 0; i < n; ++i) { s += k[d[i] >> 4]; s += k[d[i] & 15]; }
    return s;
}
std::string sha(const std::string& s) {
    uint8_t d[32];
    work::sha256(reinterpret_cast<const uint8_t*>(s.data()), s.size(), d);
    return hex(d, 32);
}
bool lz_round_trip(const std::vector<uint8_t>& in, size_t* packed_size = nullptr) {
    std::vector<uint8_t> packed(work::lz_bound(in.size())), out(in.size() + 1);
    const size_t p = work::lz_compress(in.data(), in.size(), packed.data(), packed.size());
    if (packed_size) *packed_size = p;
    if (p == 0 && !in.empty()) return false;
    const size_t n = work::lz_decompress(packed.data(), p, out.data(), in.size());
    return n == in.size() && std::memcmp(in.data(), out.data(), n) == 0;
}
int files_in(const std::string& dir) {
    int n = 0;
    if (DIR* d = opendir(dir.c_str())) {
        while (dirent* e = readdir(d))
            if (std::strcmp(e->d_name, ".") && std::strcmp(e->d_name, "..")) ++n;
        closedir(d);
    }
    return n;
}

Result reference_result() {          // every test exactly at its reference value
    Result r;
    for (int i = 0; i < kSpecCount; ++i) {
        r.m[static_cast<size_t>(i)].status = Status::Ok;
        r.m[static_cast<size_t>(i)].value = kSpecs[i].reference;
    }
    return r;
}

void answers() {
    std::vector<uint8_t> text, bytes;
    work::make_text(text, work::kLzBytes, work::kLzSeed);
    std::vector<uint8_t> packed(work::lz_bound(text.size()));
    std::printf("kLzPackedSize = %zu\n", work::lz_compress(text.data(), text.size(), packed.data(), packed.size()));
    work::make_bytes(bytes, work::kShaBytes, work::kShaSeed);
    uint8_t d[32];
    work::sha256(bytes.data(), bytes.size(), d);
    std::printf("kShaDigest = %s\n", hex(d, 32).c_str());
    std::printf("kMandelTotal = %llu\n", static_cast<unsigned long long>(work::mandelbrot(work::kMandelW, work::kMandelH, work::kMandelMax)));
    const work::NBody nb = work::nbody(work::kNBodies, work::kNSteps);
    std::printf("kNBodyBits = 0x%016llxull  (energy %.12g -> %.12g, drift %.3g)\n", static_cast<unsigned long long>(nb.bits), nb.e0, nb.e1,
                std::fabs((nb.e1 - nb.e0) / nb.e0));
    std::printf("device_id_from_serial(\"00000000deadbeef\") = %s\n", device_id_from_serial("00000000deadbeef").c_str());
}

}  // namespace

int main(int argc, char** argv) {
    if (int code = 0; handle_gpu_child(argc, argv, code)) return code;
    if (argc > 1 && std::strcmp(argv[1], "--answers") == 0) { answers(); return 0; }

    SECTION("SHA-256 against the standard's test vectors");
    CHECK(sha("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(sha("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(sha("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") == "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    CHECK(sha(std::string(1000000, 'a')) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    CHECK(sha(std::string(55, 'x')) != sha(std::string(56, 'x')));      // the padding boundary
    CHECK(sha(std::string(64, 'x')).size() == 64);
    {
        std::vector<uint8_t> bytes;
        work::make_bytes(bytes, work::kShaBytes, work::kShaSeed);
        uint8_t d[32];
        work::sha256(bytes.data(), bytes.size(), d);
        CHECK(hex(d, 32) == work::kShaDigest);
    }

    SECTION("LZ: what goes in comes out");
    {
        std::vector<uint8_t> v;
        size_t p = 0;
        work::make_text(v, work::kLzBytes, work::kLzSeed);
        CHECK(lz_round_trip(v, &p));
        CHECK(p == work::kLzPackedSize);
        CHECK(p < v.size() * 3 / 4);                                     // it really compresses text
        work::make_bytes(v, 300000, 7);
        CHECK(lz_round_trip(v, &p));                                     // noise: grows a little, still exact
        CHECK(p >= v.size() && p <= work::lz_bound(v.size()));
        v.assign(200000, 0);
        CHECK(lz_round_trip(v, &p));                                     // one long run: overlapping copies
        CHECK(p < 6000);
        for (size_t n : {0u, 1u, 3u, 4u, 5u, 127u, 128u, 129u, 255u, 256u, 257u, 4096u}) {
            work::make_text(v, n, n + 1);
            CHECK(lz_round_trip(v));
        }
        // broken streams are refused, never read or written out of bounds
        uint8_t out[64];
        const uint8_t bad_dist[] = {0x00, 'a', 0x80, 0x09, 0x00};       // a match that reaches before the start
        CHECK(work::lz_decompress(bad_dist, sizeof bad_dist, out, sizeof out) == SIZE_MAX);
        const uint8_t zero_dist[] = {0x00, 'a', 0x80, 0x00, 0x00};
        CHECK(work::lz_decompress(zero_dist, sizeof zero_dist, out, sizeof out) == SIZE_MAX);
        const uint8_t cut[] = {0x05, 'a', 'b'};                         // promises 6 literals, has 2
        CHECK(work::lz_decompress(cut, sizeof cut, out, sizeof out) == SIZE_MAX);
        const uint8_t big[] = {0x00, 'a', 0xff, 0x01, 0x00};            // 131 bytes into a 64-byte buffer
        CHECK(work::lz_decompress(big, sizeof big, out, sizeof out) == SIZE_MAX);
        const uint8_t fine[] = {0x00, 'a', 0x80, 0x01, 0x00};           // "a" + 4 more of it
        CHECK(work::lz_decompress(fine, sizeof fine, out, sizeof out) == 5 && std::memcmp(out, "aaaaa", 5) == 0);
        uint8_t tiny[4];
        CHECK(work::lz_compress(reinterpret_cast<const uint8_t*>("abcdefgh"), 8, tiny, sizeof tiny) == 0);   // no room: says so
    }

    SECTION("sort");
    {
        auto sorted_ok = [](std::vector<uint32_t> a) {
            uint64_t sum = 0, x = 0;
            for (uint32_t v : a) { sum += v; x ^= v; }
            work::quicksort(a.data(), a.size());
            uint64_t s2 = 0, x2 = 0;
            for (size_t i = 0; i < a.size(); ++i) {
                if (i && a[i - 1] > a[i]) return false;
                s2 += a[i];
                x2 ^= a[i];
            }
            return s2 == sum && x2 == x;
        };
        Rng rng(1);
        for (size_t n : {0u, 1u, 2u, 3u, 15u, 16u, 17u, 18u, 33u, 100u, 1000u, 65537u}) {
            std::vector<uint32_t> a(n);
            for (auto& v : a) v = static_cast<uint32_t>(rng.next());
            CHECK(sorted_ok(a));
            for (auto& v : a) v = static_cast<uint32_t>(rng.below(4));    // many equal keys
            CHECK(sorted_ok(a));
        }
        std::vector<uint32_t> up(5000), down(5000), same(5000, 9);
        for (uint32_t i = 0; i < 5000; ++i) { up[i] = i; down[i] = 5000 - i; }
        CHECK(sorted_ok(up));
        CHECK(sorted_ok(down));
        CHECK(sorted_ok(same));
        std::vector<uint32_t> edge = {0xffffffffu, 0, 0x80000000u, 1, 0xffffffffu, 0};
        work::quicksort(edge.data(), edge.size());
        CHECK(edge[0] == 0 && edge[1] == 0 && edge[2] == 1 && edge[3] == 0x80000000u && edge[5] == 0xffffffffu);
    }

    SECTION("floating point");
    CHECK(work::mandelbrot(1, 1, 10) == 1);                    // the corner point escapes after one step
    CHECK(work::mandelbrot(2, 2, 50) == 55);                   // small grids: the totals tools/check_answers.py's
    CHECK(work::mandelbrot(4, 4, 30) == 155);                  // independent Python code gives
    CHECK(work::mandelbrot(work::kMandelW, work::kMandelH, work::kMandelMax) == work::kMandelTotal);
    {
        const work::NBody a = work::nbody(work::kNBodies, work::kNSteps), b = work::nbody(work::kNBodies, work::kNSteps);
        CHECK(a.bits == b.bits);                               // the same every time
        CHECK(a.bits == work::kNBodyBits);                     // and the same on every machine
        CHECK(std::fabs(a.e1 - a.e0) <= 1e-3 * std::fabs(a.e0));
        CHECK(a.pairs == static_cast<uint64_t>(work::kNBodies) * (work::kNBodies - 1) / 2 * work::kNSteps);
        CHECK(work::nbody(8, 50).bits != work::nbody(8, 51).bits);
    }

    SECTION("pointer chase: one cycle through every node");
    for (size_t n : {2u, 3u, 10u, 1000u, 65536u}) {
        std::vector<uint32_t> next;
        work::make_cycle(next, n, 99);
        std::vector<char> seen(n, 0);
        uint32_t at = 0;
        size_t steps = 0;
        do { seen[at] = 1; at = next[at]; ++steps; } while (at != 0 && steps <= n);
        bool all = steps == n;
        for (char c : seen) all = all && c;
        CHECK(all);
        CHECK(work::chase(next.data(), 1, n) == 1);
        CHECK(n < 3 || work::chase(next.data(), 1, n - 1) != 1);
    }

    SECTION("score maths");
    CHECK(std::fabs(geomean({4, 9}) - 6) < 1e-9);
    CHECK(std::fabs(geomean({1000}) - 1000) < 1e-9);
    CHECK(geomean({}) == 0 && geomean({5, 0}) == 0 && geomean({5, -1}) == 0);
    {
        const Spec up{"x", "x", "u", SecCpu, GrpCpuSingle, 50.0, false, 1, 1, 1.0}, down{"y", "y", "ns", SecRam, GrpRam, 80.0, true, 1, 1, 1.0};
        CHECK(std::fabs(score_of(up, 50) - 1000) < 1e-9 && std::fabs(score_of(up, 75) - 1500) < 1e-9);
        CHECK(std::fabs(score_of(down, 80) - 1000) < 1e-9 && std::fabs(score_of(down, 40) - 2000) < 1e-9 && std::fabs(score_of(down, 160) - 500) < 1e-9);
        CHECK(score_of(up, 0) == 0 && score_of(up, -3) == 0 && score_of(up, std::nan("")) == 0);
        Result r = reference_result();
        compute_scores(r);
        CHECK(std::fabs(r.scores.overall - 1000) < 1e-6);
        for (int s = 0; s < SecCount; ++s) CHECK(std::fabs(r.scores.section[s] - 1000) < 1e-6);
        for (int g = 0; g < GrpCount; ++g) CHECK(std::fabs(r.scores.group[g] - 1000) < 1e-6);
        // twice as fast on one core: the CPU section is the geometric mean of the two groups
        Result fast = reference_result();
        for (int i = 0; i < kSpecCount; ++i)
            if (kSpecs[i].group == GrpCpuSingle) fast.m[static_cast<size_t>(i)].value *= 2;
        compute_scores(fast);
        CHECK(std::fabs(fast.scores.group[GrpCpuSingle] - 2000) < 1e-6);
        CHECK(std::fabs(fast.scores.section[SecCpu] - 1000 * std::sqrt(2.0)) < 1e-6);
        CHECK(std::fabs(fast.scores.overall - 1000 * std::pow(2.0, 1.0 / 8)) < 1e-6);
        CHECK(std::fabs(fast.scores.section[SecRam] - 1000) < 1e-6);
        // storage: the two reads count 40% each, the one small write 20%
        Result card = reference_result();
        card["st_write"].value *= 32;                          // 32^0.2 = 2
        compute_scores(card);
        CHECK(std::fabs(card.scores.section[SecStorage] - 2000) < 1e-6);
        card = reference_result();
        card["st_read"].value *= 32;                           // 32^0.4 = 4
        compute_scores(card);
        CHECK(std::fabs(card.scores.section[SecStorage] - 4000) < 1e-6);
        CHECK(std::fabs(geomean({2, 8}, {1, 1}) - 4) < 1e-9 && std::fabs(geomean({16, 1}, {1, 3}) - 2) < 1e-9);
        CHECK(geomean({2, 8}, {1}) == 0 && geomean({2, 0}, {1, 1}) == 0 && geomean({2, 8}, {1, 0}) == 0);
        // a lower latency is a higher score
        Result quick = reference_result();
        quick["ram_lat"].value /= 2;
        compute_scores(quick);
        CHECK(std::fabs(quick.scores.section[SecRam] - 1000 * std::cbrt(2.0)) < 1e-6);
        // no GPU on the device: Graphics is the two 2D groups, and the run is still complete
        Result nogpu = reference_result();
        nogpu["gpu_fps"].status = Status::Skipped;
        nogpu["g2_fill"].value *= 16;                         // one of four off-screen scenes x16 = group x2
        compute_scores(nogpu);
        CHECK(!nogpu.has_gpu() && nogpu.complete());
        CHECK(std::fabs(nogpu.scores.group[Grp2D] - 2000) < 1e-6);
        CHECK(std::fabs(nogpu.scores.section[SecGraphics] - 1000 * std::sqrt(2.0)) < 1e-6);
        // a GPU test that ran and gave a wrong picture is a failure, not a missing score
        Result badgpu = reference_result();
        badgpu["gpu_fps"].status = Status::Failed;
        compute_scores(badgpu);
        CHECK(badgpu.scores.section[SecGraphics] == 0 && !badgpu.complete());
        // a wrong answer anywhere: that section has no score, and there is no overall score
        Result wrong = reference_result();
        wrong["cpu_m_sort"].status = Status::Failed;
        compute_scores(wrong);
        CHECK(wrong.scores.group[GrpCpuMulti] == 0 && wrong.scores.section[SecCpu] == 0 && wrong.scores.overall == 0);
        CHECK(std::fabs(wrong.scores.section[SecRam] - 1000) < 1e-6 && !wrong.complete());
        Result skipped = reference_result();
        skipped["st_read"].status = Status::Skipped;          // e.g. the card was too full
        compute_scores(skipped);
        CHECK(skipped.scores.section[SecStorage] == 0 && skipped.scores.overall == 0);
    }
    CHECK(planned_seconds() > 60 && planned_seconds() < 150);     // the plan itself is under three minutes
    CHECK(std::fabs(planned_seconds(kSpecCount - 1) - kSpecs[kSpecCount - 1].seconds) < 1e-9);
    CHECK(spec_index("st_rand") >= 0 && spec_index("nope") == -1);
    {
        bool unique = true;
        for (int i = 0; i < kSpecCount; ++i)
            for (int k = i + 1; k < kSpecCount; ++k) unique = unique && std::strcmp(kSpecs[i].id, kSpecs[k].id) != 0;
        CHECK(unique);
        CHECK(format_value(kSpecs[spec_index("cpu_s_sort")], 1.23456) == "1.23");
        CHECK(format_value(kSpecs[spec_index("st_rand")], 1234.56) == "1235");
    }

    SECTION("result JSON");
    {
        Result r = reference_result();
        for (size_t i = 0; i < r.m.size(); ++i) r.m[i].value = 10.0 + static_cast<double>(i) * 1.125;
        r["gpu_fps"].status = Status::Skipped;
        r["gpu_fps"].note = "libgbm.so.1 is not installed";
        r["st_read"].note = "page cache NOT bypassed";
        r.when = 1795000000;
        r.duration_s = 104.26;
        r.ctx.temp_before = 51.5; r.ctx.temp_after = 63.25; r.ctx.throttled = "0x50000"; r.ctx.governor = "ondemand";
        r.ctx.max_khz = 1000000; r.ctx.kernel = "6.18.39+rpt-rpi-v8"; r.ctx.model = "Raspberry Pi Compute Module 0 Rev 1.0";
        r.ctx.cores = 4; r.ctx.ram_mb = 361; r.ctx.avail_mb = 131; r.ctx.card = "SD\"32\\G"; r.ctx.card_gb = 31.3; r.ctx.load1 = 0.42;
        r.ctx.direct_io = true; r.ctx.gpu_why = "libgbm.so.1 is not installed"; r.ctx.on_panel = true;
        compute_scores(r);
        const std::string local = to_json(r), sent = to_json(r, std::string(64, 'a'), "tester_01");
        CHECK(local.find("\"device\"") == std::string::npos && local.find("\"nick\"") == std::string::npos);
        const velvet::J j = velvet::json_parse(sent);
        CHECK(j.t == velvet::J::Obj && j["v"].n == 1 && j["app"].s == OPTIC_BENCH_VERSION);
        CHECK(j["device"].s == std::string(64, 'a') && j["nick"].s == "tester_01");
        CHECK(j["scores"]["overall"].n == std::round(r.scores.overall) && j["scores"]["overall"].n > 0);
        CHECK(j["scores"]["cpu"].n == std::round(r.scores.section[SecCpu]));
        CHECK(j["scores"]["cpu_single"].n == std::round(r.scores.group[GrpCpuSingle]));
        CHECK(j["scores"]["gpu"].t == velvet::J::Null);                       // no GPU score: the key is absent
        CHECK(j["raw"]["cpu_s_lz"].n == 10.0 && std::fabs(j["raw"]["ram_lat"].n - r["ram_lat"].value) < 1e-9);
        CHECK(j["raw"]["gpu_fps"].t == velvet::J::Null);
        CHECK(static_cast<int>(j["raw"].o.size()) == kSpecCount - 1);
        CHECK(j["ctx"]["throttled"].s == "0x50000" && j["ctx"]["max_khz"].n == 1000000 && j["ctx"]["direct_io"].b);
        CHECK(j["ctx"]["card"].s == "SD\"32\\G");                               // quotes and backslashes survive
        CHECK(j["ctx"]["temp_after"].n == 63.3 || j["ctx"]["temp_after"].n == 63.2);
        // nothing that names the machine: only these keys exist
        const char* const allowed[] = {"temp_before", "temp_after", "throttled", "governor", "max_khz", "kernel", "model", "cores", "ram_mb",
                                       "avail_mb", "card", "card_gb", "load1", "direct_io", "gpu", "gpu_why", "ram_scaled", "on_panel"};
        bool only = true;
        for (const auto& kv : j["ctx"].o) {
            bool known = false;
            for (const char* a : allowed) known = known || kv.first == a;
            only = only && known;
        }
        CHECK(only && j["ctx"].o.size() == 18);
        char host[256] = {0};
        gethostname(host, sizeof host - 1);
        CHECK(std::strlen(host) < 3 || sent.find(host) == std::string::npos);
        Result back;
        CHECK(from_json(local, back));
        CHECK(back.when == r.when && back.app == r.app && std::fabs(back.duration_s - 104.3) < 1e-9);
        CHECK(back.scores.overall == std::round(r.scores.overall) && back.scores.section[SecStorage] == std::round(r.scores.section[SecStorage]));
        CHECK(back["cpu_m_chase"].status == Status::Ok && std::fabs(back["cpu_m_chase"].value - r["cpu_m_chase"].value) < 1e-9);
        CHECK(back["gpu_fps"].status == Status::Skipped && back["gpu_fps"].note == "libgbm.so.1 is not installed");
        CHECK(back["st_read"].status == Status::Ok && back["st_read"].note == "page cache NOT bypassed");
        CHECK(back.ctx.kernel == r.ctx.kernel && back.ctx.card == r.ctx.card && back.ctx.on_panel && !back.ctx.ram_scaled && !back.has_gpu());
        CHECK(to_json(back) == local);                                           // stable: a second trip changes nothing
        Result junk;
        CHECK(!from_json("", junk) && !from_json("{}", junk) && !from_json("[1,2]", junk) && !from_json("{\"v\":2,\"scores\":{},\"raw\":{}}", junk));
    }

    SECTION("history file");
    {
        char tmpl[] = "/tmp/optic-bench-selftest-XXXXXX";
        const std::string dir = mkdtemp(tmpl) ? tmpl : "/tmp";
        const std::string path = dir + "/history.jsonl";
        CHECK(load_history(path).empty());
        Result r = reference_result();
        compute_scores(r);
        for (int i = 0; i < kHistoryMax + 5; ++i) {
            r.when = 1700000000 + i;
            CHECK(append_history(r, path));
        }
        const std::vector<Result> h = load_history(path);
        CHECK(static_cast<int>(h.size()) == kHistoryMax);
        CHECK(!h.empty() && h.front().when == 1700000005 && h.back().when == 1700000000 + kHistoryMax + 4);
        CHECK(!h.empty() && h.back().scores.overall == 1000);
        if (FILE* f = std::fopen(path.c_str(), "a")) { std::fputs("this is not json\n\n", f); std::fclose(f); }
        CHECK(static_cast<int>(load_history(path).size()) == kHistoryMax);      // a damaged line is skipped
        unlink(path.c_str());
        rmdir(dir.c_str());
    }

    SECTION("device identity");
    {
        // the value an independent program gives: tools/check_answers.py (Python's hashlib)
        const std::string id = device_id_from_serial("00000000deadbeef");
        CHECK(id == "4761a7959474195716aa4d6033578f4ea2b7eb05967b671723500e458661a3ab");
        CHECK(id.size() == 64 && id.find("deadbeef") == std::string::npos);
        CHECK(device_id_from_serial("00000000deadbeee") != id);
        const std::string key = board_key(id), code = short_code(id);
        CHECK(key.size() == 64 && key != id);
        CHECK(key == sha("optic-bench-board:v1:" + id));
        CHECK(code.size() == 9 && code[4] == '-');
        std::string up = key.substr(0, 8);
        for (char& c : up) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        CHECK(code == up.substr(0, 4) + "-" + up.substr(4));
        setenv("OPTIC_BENCH_FAKE_SERIAL", "00000000deadbeef", 1);
        CHECK(device_id() == id);
        unsetenv("OPTIC_BENCH_FAKE_SERIAL");
        CHECK(nick_ok("") && nick_ok("abc") && nick_ok("a_b_c_0123456789_xyz") && !nick_ok("ab") && !nick_ok("a_b_c_0123456789_xyzz"));
        CHECK(!nick_ok("Abc") && !nick_ok("a b") && !nick_ok("abc!") && !nick_ok("\xc3\xa9t\xc3\xa9"));
    }

    SECTION("a quick pass of every screenless test");
    {
        char tmpl[] = "optic-bench-selftest-XXXXXX";       // in the current folder: a real filesystem, not tmpfs
        const char* made = mkdtemp(tmpl);
        const std::string dir = made ? made : ".";
        Result r;
        Control c;
        read_context_before(r.ctx, dir);
        run_cpu(r, false, c, 0.05);
        run_cpu(r, true, c, 0.05);
        run_ram(r, c, 0.1);
        run_storage(r, dir, c, 0.1);
        read_context_after(r.ctx);
        for (int i = 0; i < kSpecCount; ++i) {
            if (kSpecs[i].section == SecGraphics) continue;
            const Metric& m = r.m[static_cast<size_t>(i)];
            if (m.status != Status::Ok || !(m.value > 0)) std::printf("   %s: status %d %s\n", kSpecs[i].id, static_cast<int>(m.status), m.note.c_str());
            CHECK(m.status == Status::Ok && m.value > 0);
        }
        CHECK(files_in(dir) == 0);                           // the test file is gone
        CHECK(r.ctx.cores > 0 && r.ctx.ram_mb > 0 && !r.ctx.kernel.empty());
        std::printf("   storage: %s; card \"%s\" %.1f GB\n", r.ctx.direct_io ? "O_DIRECT" : "buffered fallback", r.ctx.card.c_str(), r.ctx.card_gb);
        // no O_DIRECT (old tmpfs, some network filesystems): the test must still run, and say
        // that the cache was not bypassed
        {
            setenv("OPTIC_BENCH_NO_DIRECT", "1", 1);
            Result t;
            run_storage(t, dir, c, 0.05);
            unsetenv("OPTIC_BENCH_NO_DIRECT");
            CHECK(t["st_read"].status == Status::Ok && t["st_rand"].status == Status::Ok && t["st_write"].status == Status::Ok);
            CHECK(!t.ctx.direct_io && t["st_read"].note.find("NOT bypassed") != std::string::npos);
            CHECK(files_in(dir) == 0);
        }
        // a folder that is not there: failed, not a score
        Result nodir;
        run_storage(nodir, dir + "/does-not-exist", c, 0.05);
        CHECK(nodir["st_write"].status == Status::Failed && nodir["st_read"].status == Status::Failed);
        // cancelled before it starts: nothing runs, nothing is left
        Control stop;
        stop.cancel = true;
        Result none;
        const double t0 = now_s();
        run_cpu(none, false, stop, 1.0);
        run_cpu(none, true, stop, 1.0);
        run_ram(none, stop, 1.0);
        run_storage(none, dir, stop, 1.0);
        run_gpu(none, stop, 1.0);
        CHECK(now_s() - t0 < 2.0);
        CHECK(none["cpu_s_lz"].status == Status::Cancelled && none["cpu_m_chase"].status == Status::Cancelled);
        CHECK(none["st_read"].status == Status::Cancelled && none["gpu_fps"].status == Status::Cancelled);
        compute_scores(none);
        CHECK(!none.complete());
        CHECK(files_in(dir) == 0);
        if (made) rmdir(dir.c_str());
        // cancelled in the middle: stops within a moment
        Control mid;
        Result half;
        std::thread stopper([&] { usleep(300000); mid.cancel = true; });
        const double t1 = now_s();
        run_cpu(half, true, mid, 5.0);
        stopper.join();
        CHECK(now_s() - t1 < 3.0);
    }

    std::printf("\n%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
