// The test list, the CPU and RAM tests, and the score maths.
#include "bench.h"

#include "bench_reference.h"
#include "workloads.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

namespace bench {

// One row per test. The order is the order they run in. The last column is the test's weight in
// its group: all equal, except the card's write test, which counts half as much as each of the
// two read tests (40 / 40 / 20). It is one small write, done once to spare the card, and so the
// least repeatable number of all; the reads are what the storage score is mainly about.
const Spec kSpecs[] = {
    {"cpu_s_lz", "LZ compress", "MB/s", SecCpu, GrpCpuSingle, ref::cpu_s_lz, false, 3.0, 1, 1.0},
    {"cpu_s_sha", "SHA-256", "MB/s", SecCpu, GrpCpuSingle, ref::cpu_s_sha, false, 3.0, 1, 1.0},
    {"cpu_s_sort", "Sort", "M keys/s", SecCpu, GrpCpuSingle, ref::cpu_s_sort, false, 3.0, 2, 1.0},
    {"cpu_s_mandel", "Mandelbrot", "M iter/s", SecCpu, GrpCpuSingle, ref::cpu_s_mandel, false, 3.0, 1, 1.0},
    {"cpu_s_nbody", "N-body", "M pairs/s", SecCpu, GrpCpuSingle, ref::cpu_s_nbody, false, 3.0, 2, 1.0},
    {"cpu_s_chase", "Pointer chase", "M hops/s", SecCpu, GrpCpuSingle, ref::cpu_s_chase, false, 3.0, 2, 1.0},
    {"cpu_m_lz", "LZ compress", "MB/s", SecCpu, GrpCpuMulti, ref::cpu_m_lz, false, 3.0, 1, 1.0},
    {"cpu_m_sha", "SHA-256", "MB/s", SecCpu, GrpCpuMulti, ref::cpu_m_sha, false, 3.0, 1, 1.0},
    {"cpu_m_sort", "Sort", "M keys/s", SecCpu, GrpCpuMulti, ref::cpu_m_sort, false, 3.0, 2, 1.0},
    {"cpu_m_mandel", "Mandelbrot", "M iter/s", SecCpu, GrpCpuMulti, ref::cpu_m_mandel, false, 3.0, 1, 1.0},
    {"cpu_m_nbody", "N-body", "M pairs/s", SecCpu, GrpCpuMulti, ref::cpu_m_nbody, false, 3.0, 2, 1.0},
    {"cpu_m_chase", "Pointer chase", "M hops/s", SecCpu, GrpCpuMulti, ref::cpu_m_chase, false, 3.0, 2, 1.0},
    {"ram_fill", "Fill", "MB/s", SecRam, GrpRam, ref::ram_fill, false, 2.0, 0, 1.0},
    {"ram_copy", "Copy", "MB/s", SecRam, GrpRam, ref::ram_copy, false, 2.0, 0, 1.0},
    {"ram_lat", "Random read", "ns", SecRam, GrpRam, ref::ram_lat, true, 4.0, 1, 1.0},
    {"st_write", "Seq. write", "MB/s", SecStorage, GrpStorage, ref::st_write, false, 4.0, 1, 0.5},
    {"st_read", "Seq. read", "MB/s", SecStorage, GrpStorage, ref::st_read, false, 4.0, 1, 1.0},
    {"st_rand", "Random 4K read", "IOPS", SecStorage, GrpStorage, ref::st_rand, false, 4.0, 0, 1.0},
    {"gpu_fps", "GLES 2 scene", "fps", SecGraphics, GrpGpu, ref::gpu_fps, false, 6.0, 1, 1.0},
    {"g2_fill", "Fills", "fps", SecGraphics, Grp2D, ref::g2_fill, false, 3.0, 1, 1.0},
    {"g2_text", "Text", "fps", SecGraphics, Grp2D, ref::g2_text, false, 3.0, 1, 1.0},
    {"g2_image", "Images", "fps", SecGraphics, Grp2D, ref::g2_image, false, 3.0, 1, 1.0},
    {"g2_alpha", "Alpha", "fps", SecGraphics, Grp2D, ref::g2_alpha, false, 3.0, 1, 1.0},
    {"gp_fill", "Fills", "fps", SecGraphics, GrpPanel, ref::gp_fill, false, 3.0, 1, 1.0},
    {"gp_text", "Text", "fps", SecGraphics, GrpPanel, ref::gp_text, false, 3.0, 1, 1.0},
    {"gp_image", "Images", "fps", SecGraphics, GrpPanel, ref::gp_image, false, 3.0, 1, 1.0},
    {"gp_alpha", "Alpha", "fps", SecGraphics, GrpPanel, ref::gp_alpha, false, 3.0, 1, 1.0},
};
const int kSpecCount = static_cast<int>(sizeof(kSpecs) / sizeof(kSpecs[0]));
const char* const kSectionName[SecCount] = {"CPU", "RAM", "Storage", "Graphics"};
const char* const kGroupName[GrpCount] = {"One core", "Four threads", "Memory", "Card", "2D off-screen", "2D on the panel", "GPU"};

int spec_index(const std::string& id) {
    for (int i = 0; i < kSpecCount; ++i)
        if (id == kSpecs[i].id) return i;
    return -1;
}

Result::Result() : m(static_cast<size_t>(kSpecCount)) {}
Metric& Result::operator[](const char* id) {
    static Metric none;
    const int i = spec_index(id);
    return i < 0 ? none : m[static_cast<size_t>(i)];
}
const Metric* Result::find(const char* id) const {
    const int i = spec_index(id);
    return i < 0 ? nullptr : &m[static_cast<size_t>(i)];
}
bool Result::has_gpu() const {
    const Metric* g = find("gpu_fps");
    return g && g->status == Status::Ok;
}

void Control::at(int index, double fraction) {
    spec.store(index, std::memory_order_relaxed);
    permille.store(static_cast<int>(std::clamp(fraction, 0.0, 1.0) * 1000), std::memory_order_relaxed);
}

double planned_seconds(int from_spec) {
    double s = 0;
    for (int i = std::max(0, from_spec); i < kSpecCount; ++i) s += kSpecs[i].seconds;
    return s;
}

// ---------------------------------------------------------------- helpers

double now_s() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) * 1e-9;
}

std::string read_text(const std::string& path) {
    std::string s;
    if (FILE* f = std::fopen(path.c_str(), "r")) {
        char b[512];
        size_t n;
        while ((n = std::fread(b, 1, sizeof b, f)) > 0 && s.size() < 65536) s.append(b, n);
        std::fclose(f);
    }
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ' || s.back() == '\0')) s.pop_back();
    return s;
}

long mem_available_mb() {
    const std::string t = read_text("/proc/meminfo");
    const size_t at = t.find("MemAvailable:");
    if (at == std::string::npos) return -1;
    return std::atol(t.c_str() + at + 13) / 1024;
}

// Runs a program (no shell) and returns what it printed; "" if it took longer than timeout_s.
std::string run_capture(const std::vector<std::string>& argv, int timeout_s) {
    int fd[2];
    if (argv.empty() || pipe(fd)) return {};
    std::vector<char*> a;
    for (const auto& s : argv) a.push_back(const_cast<char*>(s.c_str()));
    a.push_back(nullptr);
    const pid_t pid = fork();
    if (pid < 0) { close(fd[0]); close(fd[1]); return {}; }
    if (pid == 0) {
        dup2(fd[1], 1);
        const int nul = ::open("/dev/null", O_RDWR);
        if (nul >= 0) { dup2(nul, 0); dup2(nul, 2); }
        close(fd[0]);
        close(fd[1]);
        execvp(a[0], a.data());
        _exit(127);
    }
    close(fd[1]);
    std::string out;
    char buf[4096];
    const double until = now_s() + timeout_s;
    bool timed_out = false;
    for (;;) {
        const double left = until - now_s();
        if (left <= 0) { timed_out = true; break; }
        pollfd p{fd[0], POLLIN, 0};
        const int r = poll(&p, 1, static_cast<int>(left * 1000) + 1);
        if (r < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (r == 0) { timed_out = true; break; }
        const ssize_t n = read(fd[0], buf, sizeof buf);
        if (n <= 0) break;
        out.append(buf, static_cast<size_t>(n));
        if (out.size() > (1u << 20)) break;
    }
    close(fd[0]);
    if (timed_out) kill(pid, SIGKILL);
    int st = 0;
    waitpid(pid, &st, 0);
    return timed_out ? std::string() : out;
}

std::string preflight() {
    const long avail = mem_available_mb();
    if (avail >= 0 && avail < 56) {
        char b[96];
        std::snprintf(b, sizeof b, "Only %ld MB of memory free: close other apps first", avail);
        return b;
    }
    return "";
}

// ---------------------------------------------------------------- CPU

namespace {

struct Kernel {
    virtual ~Kernel() = default;
    virtual void prepare() = 0;      // make the data (not timed)
    virtual bool iterate() = 0;      // one fixed piece of work; false = the answer was wrong
    double work{0};                  // what one iteration counts for, in the test's unit x seconds
    long need_mb{0};                 // memory one copy of the data takes
};

struct LzKernel final : Kernel {
    std::vector<uint8_t> in, packed, out;
    std::vector<uint32_t> table;
    LzKernel() { work = static_cast<double>(work::kLzBytes) / 1e6; need_mb = 4; }
    void prepare() override {
        work::make_text(in, work::kLzBytes, work::kLzSeed);
        packed.assign(work::lz_bound(in.size()), 0);
        out.assign(in.size(), 0);
        table.assign(work::kLzTableSize, 0);
    }
    bool iterate() override {
        const size_t p = work::lz_compress(in.data(), in.size(), packed.data(), packed.size(), table.data());
        if (p != work::kLzPackedSize) return false;
        std::memset(out.data(), 0, 64);
        const size_t n = work::lz_decompress(packed.data(), p, out.data(), out.size());
        return n == in.size() && std::memcmp(in.data(), out.data(), n) == 0;
    }
};

std::string hex(const uint8_t* d, size_t n) {
    static const char* k = "0123456789abcdef";
    std::string s;
    for (size_t i = 0; i < n; ++i) { s += k[d[i] >> 4]; s += k[d[i] & 15]; }
    return s;
}

struct ShaKernel final : Kernel {
    std::vector<uint8_t> data;
    ShaKernel() { work = static_cast<double>(work::kShaBytes) / 1e6; need_mb = 2; }
    void prepare() override { work::make_bytes(data, work::kShaBytes, work::kShaSeed); }
    bool iterate() override {
        uint8_t d[32];
        work::sha256(data.data(), data.size(), d);
        return hex(d, 32) == work::kShaDigest;
    }
};

struct SortKernel final : Kernel {
    std::vector<uint32_t> fresh, a;
    uint64_t sum{0}, x{0};
    SortKernel() { work = static_cast<double>(work::kSortKeys) / 1e6; need_mb = 2; }
    void prepare() override {
        Rng rng(work::kSortSeed);
        fresh.resize(work::kSortKeys);
        for (auto& v : fresh) { v = static_cast<uint32_t>(rng.next() >> 32); sum += v; x ^= v; }
        a = fresh;
    }
    bool iterate() override {
        std::memcpy(a.data(), fresh.data(), fresh.size() * sizeof(uint32_t));
        work::quicksort(a.data(), a.size());
        uint64_t s = a[0], xx = a[0];
        for (size_t i = 1; i < a.size(); ++i) {
            if (a[i - 1] > a[i]) return false;       // in order
            s += a[i];
            xx ^= a[i];
        }
        return s == sum && xx == x;                  // and still the same keys
    }
};

struct MandelKernel final : Kernel {
    MandelKernel() { work = static_cast<double>(work::kMandelTotal) / 1e6; }
    void prepare() override {}
    bool iterate() override { return work::mandelbrot(work::kMandelW, work::kMandelH, work::kMandelMax) == work::kMandelTotal; }
};

struct NBodyKernel final : Kernel {
    NBodyKernel() { work = static_cast<double>(work::kNBodies) * (work::kNBodies - 1) / 2 * work::kNSteps / 1e6; }
    void prepare() override {}
    bool iterate() override {
        const work::NBody o = work::nbody(work::kNBodies, work::kNSteps);
        // physics: the total energy must hold; and the exact bits must be the known ones
        return std::fabs(o.e1 - o.e0) <= 1e-3 * std::fabs(o.e0) && o.bits == work::kNBodyBits;
    }
};

struct ChaseKernel final : Kernel {
    std::vector<uint32_t> next;
    ChaseKernel() { work = static_cast<double>(work::kChaseNodes) / 1e6; need_mb = 8; }
    void prepare() override { work::make_cycle(next, work::kChaseNodes, work::kChaseSeed); }
    // the links form one cycle through every node: after exactly that many hops we are home again
    bool iterate() override { return work::chase(next.data(), 12345, next.size()) == 12345; }
};

std::unique_ptr<Kernel> make_kernel(int which) {
    switch (which) {
        case 0: return std::make_unique<LzKernel>();
        case 1: return std::make_unique<ShaKernel>();
        case 2: return std::make_unique<SortKernel>();
        case 3: return std::make_unique<MandelKernel>();
        case 4: return std::make_unique<NBodyKernel>();
        default: return std::make_unique<ChaseKernel>();
    }
}

constexpr int kThreads = 4;

struct Lane {
    double work{0}, elapsed{0};
    bool wrong{false};
};

// Every thread: make the data, do one untimed iteration (warms the caches and the clock governor
// and checks the answer), wait until all are ready, then repeat the work until the time is up.
void run_kernel(int which, int threads, double seconds, Control& c, int spec, Metric& out) {
    std::mutex mu;
    std::condition_variable cv;
    int ready = 0;
    bool go = false;
    std::vector<Lane> lanes(static_cast<size_t>(threads));
    auto body = [&](int t) {
        Lane& lane = lanes[static_cast<size_t>(t)];
        std::unique_ptr<Kernel> k = make_kernel(which);
        k->prepare();
        if (!k->iterate()) lane.wrong = true;
        {
            std::unique_lock<std::mutex> l(mu);
            ++ready;
            cv.notify_all();
            cv.wait(l, [&] { return go; });
        }
        if (lane.wrong) return;
        const double t0 = now_s();
        double t1 = t0;
        while (!c.cancelled()) {
            if (!k->iterate()) { lane.wrong = true; break; }
            lane.work += k->work;
            t1 = now_s();
            if (t == 0) c.at(spec, (t1 - t0) / seconds);
            if (t1 - t0 >= seconds) break;
        }
        lane.elapsed = t1 - t0;
    };
    std::vector<std::thread> pool;
    for (int t = 0; t < threads; ++t) pool.emplace_back(body, t);
    {
        std::unique_lock<std::mutex> l(mu);
        cv.wait(l, [&] { return ready == threads; });
        go = true;
        cv.notify_all();
    }
    for (auto& th : pool) th.join();
    double rate = 0;
    bool wrong = false;
    for (const Lane& l : lanes) {
        wrong = wrong || l.wrong;
        if (l.elapsed > 0) rate += l.work / l.elapsed;
    }
    if (wrong) { out.status = Status::Failed; out.note = "wrong answer"; out.value = 0; }
    else if (c.cancelled()) { out.status = Status::Cancelled; }
    else if (rate <= 0) { out.status = Status::Failed; out.note = "no work done"; }
    else { out.status = Status::Ok; out.value = rate; }
}

}  // namespace

void run_cpu(Result& r, bool multi, Control& c, double scale) {
    const int base = spec_index(multi ? "cpu_m_lz" : "cpu_s_lz");
    for (int k = 0; k < 6; ++k) {
        const int spec = base + k;
        Metric& m = r.m[static_cast<size_t>(spec)];
        if (c.cancelled()) { m.status = Status::Cancelled; continue; }
        c.at(spec, 0);
        const int threads = multi ? kThreads : 1;
        const long need = make_kernel(k)->need_mb * threads + 8, avail = mem_available_mb();
        if (avail >= 0 && avail < need + 16) {
            m.status = Status::Skipped;
            m.note = "not enough free memory";
            continue;
        }
        run_kernel(k, threads, kSpecs[spec].seconds * scale, c, spec, m);
    }
}

// ---------------------------------------------------------------- RAM

namespace {
struct Pages {            // anonymous memory, touched so that it really exists
    void* p{nullptr};
    size_t n{0};
    explicit Pages(size_t bytes) : n(bytes) {
        p = mmap(nullptr, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p == MAP_FAILED) { p = nullptr; return; }
        std::memset(p, 1, n);
    }
    ~Pages() { if (p) munmap(p, n); }
    Pages(const Pages&) = delete;
    Pages& operator=(const Pages&) = delete;
};
}  // namespace

void run_ram(Result& r, Control& c, double scale) {
    const int i_fill = spec_index("ram_fill"), i_copy = spec_index("ram_copy"), i_lat = spec_index("ram_lat");
    Metric& fill = r.m[static_cast<size_t>(i_fill)];
    Metric& copy = r.m[static_cast<size_t>(i_copy)];
    Metric& lat = r.m[static_cast<size_t>(i_lat)];
    // Standard sizes: two 8 MB blocks for fill / copy, a 16 MB table for the random reads: far
    // beyond the CPU's caches (512 KB) and what its TLB covers (2 MB), yet safe on a device that
    // has 361 MB in all and often only ~100 MB free. With less than three times the table free
    // they are halved until they fit; the result then says so (a smaller table is quicker to
    // walk, so such a run does not compare and the board refuses it).
    size_t block = 8u << 20, table = 16u << 20;
    const long avail = mem_available_mb();
    if (avail >= 0) {
        while (table > (2u << 20) && static_cast<long>(table >> 20) * 3 > avail) {
            table >>= 1;
            block >>= 1;
            r.ctx.ram_scaled = true;
        }
        if (static_cast<long>(table >> 20) * 3 > avail) {
            for (Metric* m : {&fill, &copy, &lat}) { m->status = Status::Skipped; m->note = "not enough free memory"; }
            return;
        }
    }
    {
        Pages a(block), b(block);
        if (!a.p || !b.p) {
            for (Metric* m : {&fill, &copy}) { m->status = Status::Failed; m->note = "could not get the memory"; }
        } else {
            auto* pa = static_cast<uint8_t*>(a.p);
            auto* pb = static_cast<uint8_t*>(b.p);
            const double mb = static_cast<double>(block) / 1e6;
            // fill: the best pass counts (the least disturbed one), as STREAM does
            {
                c.at(i_fill, 0);
                const double t0 = now_s(), secs = kSpecs[i_fill].seconds * scale;
                double best = 0;
                bool ok = true;
                uint8_t v = 0;
                while (!c.cancelled()) {
                    v = static_cast<uint8_t>(v * 31 + 7);
                    const double s = now_s();
                    std::memset(pa, v, block);
                    // the compiler must not drop the fill: read some of it back
                    const double e = now_s();
                    for (size_t k = 0; k < block; k += 4099) ok = ok && pa[k] == v;
                    ok = ok && pa[block - 1] == v;
                    if (e > s) best = std::max(best, mb / (e - s));
                    c.at(i_fill, (e - t0) / secs);
                    if (e - t0 >= secs) break;
                }
                if (c.cancelled()) fill.status = Status::Cancelled;
                else if (!ok) { fill.status = Status::Failed; fill.note = "wrong answer"; }
                else { fill.status = Status::Ok; fill.value = best; }
            }
            {
                c.at(i_copy, 0);
                Rng rng(0xC0FFEEull);
                for (size_t k = 0; k + 8 <= block; k += 8) { const uint64_t x = rng.next(); std::memcpy(pa + k, &x, 8); }
                const double t0 = now_s(), secs = kSpecs[i_copy].seconds * scale;
                double best = 0;
                bool ok = true;
                while (!c.cancelled()) {
                    pa[0] = static_cast<uint8_t>(pa[0] + 1);          // a new source every pass
                    const double s = now_s();
                    std::memcpy(pb, pa, block);
                    const double e = now_s();
                    for (size_t k = 0; k < block; k += 4099) ok = ok && pb[k] == pa[k];
                    ok = ok && pb[block - 1] == pa[block - 1];
                    if (e > s) best = std::max(best, mb / (e - s));
                    c.at(i_copy, (e - t0) / secs);
                    if (e - t0 >= secs) break;
                }
                if (c.cancelled()) copy.status = Status::Cancelled;
                else if (!ok) { copy.status = Status::Failed; copy.note = "wrong answer"; }
                else { copy.status = Status::Ok; copy.value = best; }
            }
        }
    }
    // random reads: follow one cycle of links through the whole table; each read depends on the
    // one before, so nothing can be fetched ahead. Time per read = time / reads. Best pass counts.
    if (c.cancelled()) { lat.status = Status::Cancelled; return; }
    c.at(i_lat, 0);
    std::vector<uint32_t> next;
    const size_t nodes = table / sizeof(uint32_t);
    work::make_cycle(next, nodes, 0x1A7E9Cull);
    const double t0 = now_s(), secs = kSpecs[i_lat].seconds * scale;
    double best = 0;
    bool ok = true;
    // a pass is a whole number of 1/8ths of the cycle, and the walk carries on where it was, so
    // every 8 pieces it must be back where it began
    const size_t piece = nodes / 8;
    uint32_t at = 777;
    int pieces = 0;
    while (!c.cancelled()) {
        const double s = now_s();
        at = work::chase(next.data(), at, piece);
        const double e = now_s();
        ++pieces;
        if (pieces % 8 == 0 && at != 777) ok = false;
        const double ns = (e - s) * 1e9 / static_cast<double>(piece);
        if (ns > 0 && (best == 0 || ns < best)) best = ns;
        c.at(i_lat, (e - t0) / secs);
        if (e - t0 >= secs && pieces >= 8 && pieces % 8 == 0) break;
        if (e - t0 >= secs * 4) break;                              // a very slow machine: stop anyway
    }
    if (c.cancelled()) lat.status = Status::Cancelled;
    else if (!ok) { lat.status = Status::Failed; lat.note = "wrong answer"; }
    else {
        lat.status = Status::Ok;
        lat.value = best;
        if (r.ctx.ram_scaled) {
            char b[64];
            std::snprintf(b, sizeof b, "ran with a %zu MB table", table >> 20);
            lat.note = b;
        }
    }
}

// ---------------------------------------------------------------- scores

double geomean(const std::vector<double>& v) {
    if (v.empty()) return 0;
    double s = 0;
    for (const double x : v) {
        if (!(x > 0) || !std::isfinite(x)) return 0;
        s += std::log(x);
    }
    return std::exp(s / static_cast<double>(v.size()));
}

double geomean(const std::vector<double>& v, const std::vector<double>& weights) {
    if (v.empty() || v.size() != weights.size()) return 0;
    double s = 0, total = 0;
    for (size_t i = 0; i < v.size(); ++i) {
        if (!(v[i] > 0) || !std::isfinite(v[i]) || !(weights[i] > 0)) return 0;
        s += std::log(v[i]) * weights[i];
        total += weights[i];
    }
    return std::exp(s / total);
}

double score_of(const Spec& s, double value) {
    if (!(value > 0) || !(s.reference > 0) || !std::isfinite(value)) return 0;
    return 1000.0 * (s.lower_is_better ? s.reference / value : value / s.reference);
}

// A group needs every one of its tests. The GPU group is the exception: a device without a
// usable GPU stack has no GPU score, and Graphics is then the 2D groups alone. A GPU test that
// ran and failed does break Graphics.
void compute_scores(Result& r) {
    r.scores = Scores();
    std::vector<double> in_group[GrpCount], weight[GrpCount];
    bool group_bad[GrpCount] = {};
    bool gpu_absent = false;
    for (int i = 0; i < kSpecCount; ++i) {
        Metric& m = r.m[static_cast<size_t>(i)];
        m.score = m.status == Status::Ok ? score_of(kSpecs[i], m.value) : 0;
        if (kSpecs[i].group == GrpGpu && m.status == Status::Skipped) { gpu_absent = true; continue; }
        if (m.score > 0) {
            in_group[kSpecs[i].group].push_back(m.score);
            weight[kSpecs[i].group].push_back(kSpecs[i].weight);
        } else {
            group_bad[kSpecs[i].group] = true;
        }
    }
    for (int g = 0; g < GrpCount; ++g) r.scores.group[g] = group_bad[g] ? 0 : geomean(in_group[g], weight[g]);
    r.scores.section[SecCpu] = geomean({r.scores.group[GrpCpuSingle], r.scores.group[GrpCpuMulti]});
    r.scores.section[SecRam] = r.scores.group[GrpRam];
    r.scores.section[SecStorage] = r.scores.group[GrpStorage];
    std::vector<double> gfx = {r.scores.group[Grp2D], r.scores.group[GrpPanel]};
    if (!gpu_absent) gfx.push_back(r.scores.group[GrpGpu]);
    r.scores.section[SecGraphics] = geomean(gfx);
    r.scores.overall = geomean({r.scores.section[SecCpu], r.scores.section[SecRam], r.scores.section[SecStorage],
                                r.scores.section[SecGraphics]});
}

std::string format_value(const Spec& s, double v) {
    char b[48];
    std::snprintf(b, sizeof b, "%.*f", s.decimals, v);
    return b;
}

}  // namespace bench
