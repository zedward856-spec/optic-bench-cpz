// Storage: how fast the card reads (and, once and small, writes).
//
// One 32 MB test file in the app's own folder. It is written once per run (cards wear out), read
// back in order and at random, and unlinked the moment it is created, so nothing is ever left
// behind, not even after a crash or a kill. Everything goes through O_DIRECT, which skips the
// kernel's page cache: without it the "read" would only time memory. Where the filesystem has
// no O_DIRECT (tmpfs) the test falls back to ordinary I/O plus fsync and dropping the cache, and
// the result says so.
#include "bench.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

namespace bench {

namespace {

constexpr size_t kBlock = 1u << 20;          // sequential I/O in 1 MB pieces
constexpr size_t kFileBlocks = 32;           // 32 MB: the most this app ever writes per run
constexpr size_t kPage = 4096;
constexpr long kMinFreeMb = 200;
constexpr int kRandBatch = 250, kRandBatches = 12;

// What 4K page number `page` of the file holds: its own number, then noise that depends on it.
void fill_page(uint8_t* p, uint64_t page) {
    Rng rng(0x57012A6Eull + page * 0x9E3779B97F4A7C15ull);
    std::memcpy(p, &page, 8);
    for (size_t k = 8; k < kPage; k += 8) {
        const uint64_t v = rng.next();
        std::memcpy(p + k, &v, 8);
    }
}
void fill_block(uint8_t* p, uint64_t block) {
    for (size_t k = 0; k < kBlock / kPage; ++k) fill_page(p + k * kPage, block * (kBlock / kPage) + k);
}

struct Fd {
    int fd{-1};
    ~Fd() { if (fd >= 0) close(fd); }
};
struct Aligned {
    void* p{nullptr};
    explicit Aligned(size_t n) { if (posix_memalign(&p, kPage, n) != 0) p = nullptr; }
    ~Aligned() { std::free(p); }
};

bool full_write(int fd, const uint8_t* p, size_t n, off_t at) {
    while (n > 0) {
        const ssize_t w = pwrite(fd, p, n, at);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return false;
        p += w; n -= static_cast<size_t>(w); at += w;
    }
    return true;
}
bool full_read(int fd, uint8_t* p, size_t n, off_t at) {
    while (n > 0) {
        const ssize_t r = pread(fd, p, n, at);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return false;
        p += r; n -= static_cast<size_t>(r); at += r;
    }
    return true;
}

}  // namespace

std::string default_storage_dir() {
    std::string base;
    if (const char* e = std::getenv("OPTIC_BENCH_DIR"); e && *e) base = e;
    else {
        const char* h = std::getenv("HOME");
        base = std::string(h && *h ? h : "/tmp") + "/.local/share";
        mkdir((std::string(h && *h ? h : "/tmp") + "/.local").c_str(), 0755);
        mkdir(base.c_str(), 0755);
        base += "/optic-bench";
    }
    mkdir(base.c_str(), 0700);
    return base;
}

void run_storage(Result& r, const std::string& dir, Control& c, double scale) {
    const int i_write = spec_index("st_write"), i_read = spec_index("st_read"), i_rand = spec_index("st_rand");
    Metric& mw = r.m[static_cast<size_t>(i_write)];
    Metric& mr = r.m[static_cast<size_t>(i_read)];
    Metric& mx = r.m[static_cast<size_t>(i_rand)];
    auto all = [&](Status s, const std::string& why) {
        for (Metric* m : {&mw, &mr, &mx})
            if (m->status == Status::None) { m->status = s; m->note = why; }
    };
    if (c.cancelled()) { all(Status::Cancelled, ""); return; }
    c.at(i_write, 0);

    struct statvfs vfs;
    if (statvfs(dir.c_str(), &vfs) != 0) { all(Status::Failed, "cannot look at " + dir); return; }
    const long free_mb = static_cast<long>(static_cast<double>(vfs.f_bavail) * static_cast<double>(vfs.f_frsize) / 1048576.0);
    if (free_mb < kMinFreeMb) {
        char b[96];
        std::snprintf(b, sizeof b, "refused: only %ld MB free (needs %ld)", free_mb, kMinFreeMb);
        all(Status::Skipped, b);
        return;
    }

    const std::string path = dir + "/optic-bench-test.tmp";
    unlink(path.c_str());                                   // from a run that lost power mid-way
    Fd f;
    bool direct = true;
    const char* no_direct = std::getenv("OPTIC_BENCH_NO_DIRECT");          // testing: take the fallback path
    if (no_direct && *no_direct == '1') errno = EINVAL;
    else f.fd = open(path.c_str(), O_RDWR | O_CREAT | O_EXCL | O_DIRECT | O_CLOEXEC, 0600);
    if (f.fd < 0 && (errno == EINVAL || errno == EOPNOTSUPP)) {
        direct = false;
        f.fd = open(path.c_str(), O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    }
    if (f.fd < 0) { all(Status::Failed, std::string("cannot make the test file: ") + std::strerror(errno)); return; }
    unlink(path.c_str());                                   // gone from the folder now; the space returns when we close
    r.ctx.direct_io = direct;
    const char* how = direct ? "" : "page cache NOT bypassed (no O_DIRECT here)";

    Aligned buf(kBlock), want(kBlock);
    if (!buf.p || !want.p) { all(Status::Failed, "could not get the memory"); return; }
    auto* b = static_cast<uint8_t*>(buf.p);
    auto* w = static_cast<uint8_t*>(want.p);

    // ---- write, once: 32 MB in order, then fdatasync; the sync is part of the time
    {
        double spent = 0;
        bool ok = true;
        for (size_t k = 0; k < kFileBlocks && ok && !c.cancelled(); ++k) {
            fill_block(b, k);                               // making the data is not timed
            const double s = now_s();
            ok = full_write(f.fd, b, kBlock, static_cast<off_t>(k * kBlock));
            spent += now_s() - s;
            c.at(i_write, static_cast<double>(k + 1) / kFileBlocks);
        }
        if (c.cancelled()) { all(Status::Cancelled, ""); return; }
        const double s = now_s();
        ok = ok && fdatasync(f.fd) == 0;
        spent += now_s() - s;
        if (!ok || spent <= 0) { all(Status::Failed, std::string("write failed: ") + std::strerror(errno)); return; }
        mw.status = Status::Ok;
        mw.value = static_cast<double>(kFileBlocks * kBlock) / 1e6 / spent;
        mw.note = how;
    }
    auto drop_cache = [&] {
        if (!direct) posix_fadvise(f.fd, 0, 0, POSIX_FADV_DONTNEED);
    };

    // ---- sequential read: whole-file passes for the planned time (at least one), every block
    // compared with what was written. The best pass counts.
    {
        c.at(i_read, 0);
        const double t0 = now_s(), secs = kSpecs[i_read].seconds * scale;
        double best = 0;
        bool ok = true, io = true;
        int passes = 0;
        while (!c.cancelled() && ok && io) {
            drop_cache();
            double spent = 0;
            for (size_t k = 0; k < kFileBlocks && ok && io && !c.cancelled(); ++k) {
                const double s = now_s();
                io = full_read(f.fd, b, kBlock, static_cast<off_t>(k * kBlock));
                spent += now_s() - s;
                if (!io) break;
                fill_block(w, k);
                ok = std::memcmp(b, w, kBlock) == 0;
                c.at(i_read, std::min(1.0, (now_s() - t0) / secs));
            }
            if (c.cancelled() || !ok || !io) break;
            ++passes;
            if (spent > 0) best = std::max(best, static_cast<double>(kFileBlocks * kBlock) / 1e6 / spent);
            if (now_s() - t0 >= secs || passes >= 8) break;
        }
        if (c.cancelled()) { all(Status::Cancelled, ""); return; }
        if (!io) { mr.status = Status::Failed; mr.note = std::string("read failed: ") + std::strerror(errno); }
        else if (!ok) { mr.status = Status::Failed; mr.note = "wrong answer: the data read back differs"; }
        else { mr.status = Status::Ok; mr.value = best; mr.note = how; }
    }

    // ---- random 4K reads at fixed pseudo-random places, each checked. They are timed in batches
    // of 250 and the best batch counts (as the best pass does above): one stall caused by
    // something else on the device then costs one batch, not the result.
    {
        c.at(i_rand, 0);
        drop_cache();
        Rng rng(0x4B10C5ull);
        const double t0 = now_s(), secs = kSpecs[i_rand].seconds * scale;
        const uint64_t pages = kFileBlocks * kBlock / kPage;
        double best = 0;
        int batches = 0;
        bool ok = true, io = true;
        while (batches < kRandBatches && ok && io && !c.cancelled()) {
            double spent = 0;
            for (int k = 0; k < kRandBatch && ok && io; ++k) {
                const uint64_t page = rng.below(static_cast<uint32_t>(pages));
                const double s = now_s();
                io = full_read(f.fd, b, kPage, static_cast<off_t>(page * kPage));
                spent += now_s() - s;
                if (!io) break;
                fill_page(w, page);
                ok = std::memcmp(b, w, kPage) == 0;
            }
            if (!ok || !io) break;
            ++batches;
            if (spent > 0) best = std::max(best, static_cast<double>(kRandBatch) / spent);
            const double used = now_s() - t0;
            c.at(i_rand, std::max(static_cast<double>(batches) / kRandBatches, used / (secs * 2)));
            if (used >= secs * 2) break;                    // a slow card: what was done is enough
        }
        if (c.cancelled()) { all(Status::Cancelled, ""); return; }
        if (!io) { mx.status = Status::Failed; mx.note = std::string("read failed: ") + std::strerror(errno); }
        else if (!ok) { mx.status = Status::Failed; mx.note = "wrong answer: the data read back differs"; }
        else if (best <= 0 || batches == 0) { mx.status = Status::Failed; mx.note = "no reads done"; }
        else { mx.status = Status::Ok; mx.value = best; mx.note = how; }
    }
}

}  // namespace bench
