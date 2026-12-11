// The CPU kernels. Plain, portable C++: no intrinsics, no library maths apart from sqrt (which
// IEEE 754 defines exactly), and built with -ffp-contract=off, so every machine gets the same
// answers bit for bit and a wrong one can be told from a slow one.
#include "workloads.h"

#include "bench.h"

#include <cmath>
#include <cstring>

namespace bench::work {

// Known answers. Established on x86-64 and confirmed on the CardputerZero (aarch64); the SHA-256
// digest and the Mandelbrot total were also reproduced with an independent Python program
// (tools/check_answers.py).
const size_t kLzPackedSize = 509486;
const char* const kShaDigest = "5e5a58afe74b7d1dcd4adf37b86b7003bf1d0ac7e3c3c51e9c6904a33639a61f";
const uint64_t kMandelTotal = 4131136;
const uint64_t kNBodyBits = 0xa8f90b364f76c7ebull;

// ---------------------------------------------------------------- data

void make_bytes(std::vector<uint8_t>& out, size_t n, uint64_t seed) {
    out.resize(n);
    Rng rng(seed);
    size_t i = 0;
    while (i < n) {
        uint64_t v = rng.next();
        for (int k = 0; k < 8 && i < n; ++k, v >>= 8) out[i++] = static_cast<uint8_t>(v);
    }
}

void make_text(std::vector<uint8_t>& out, size_t n, uint64_t seed) {
    Rng rng(seed);
    char words[256][10];
    int len[256];
    for (int w = 0; w < 256; ++w) {
        len[w] = 2 + static_cast<int>(rng.below(8));
        for (int k = 0; k < len[w]; ++k) words[w][k] = static_cast<char>('a' + rng.below(26));
    }
    out.clear();
    out.reserve(n + 16);
    while (out.size() < n) {
        const uint32_t pick = rng.below(1000);
        if (pick < 40) {                                   // now and then a few bytes of noise
            const int k = 1 + static_cast<int>(rng.below(6));
            for (int i = 0; i < k; ++i) out.push_back(static_cast<uint8_t>(rng.below(256)));
        } else {
            // a skewed choice: a few words are common, as in real text
            const uint32_t a = rng.below(256), b = rng.below(256);
            const uint32_t w = a < b ? a : b;
            out.insert(out.end(), words[w], words[w] + len[w]);
            out.push_back(pick < 140 ? '\n' : ' ');
        }
    }
    out.resize(n);
}

// ---------------------------------------------------------------- LZ

size_t lz_bound(size_t n) { return n + n / 128 + 16; }

namespace {
inline uint32_t load32(const uint8_t* p) {
    uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}
size_t put_literals(const uint8_t* from, size_t count, uint8_t* out, size_t o, size_t cap) {
    while (count > 0) {
        const size_t run = count < 128 ? count : 128;
        if (o + 1 + run > cap) return SIZE_MAX;
        out[o++] = static_cast<uint8_t>(run - 1);
        std::memcpy(out + o, from, run);
        o += run;
        from += run;
        count -= run;
    }
    return o;
}
}  // namespace

size_t lz_compress(const uint8_t* in, size_t n, uint8_t* out, size_t cap) {
    std::vector<uint32_t> table(kLzTableSize);
    return lz_compress(in, n, out, cap, table.data());
}

size_t lz_compress(const uint8_t* in, size_t n, uint8_t* out, size_t cap, uint32_t* table) {
    constexpr int kHashBits = 15;
    static_assert((1u << kHashBits) == kLzTableSize, "table size");
    std::memset(table, 0xff, kLzTableSize * sizeof(uint32_t));
    size_t i = 0, lit = 0, o = 0;
    while (i + 4 <= n) {
        const uint32_t h = (load32(in + i) * 2654435761u) >> (32 - kHashBits);
        const uint32_t cand = table[h];
        table[h] = static_cast<uint32_t>(i);
        if (cand != 0xffffffffu && i - cand <= 65535 && load32(in + cand) == load32(in + i)) {
            size_t len = 4;
            while (i + len < n && len < 131 && in[cand + len] == in[i + len]) ++len;
            o = put_literals(in + lit, i - lit, out, o, cap);
            if (o == SIZE_MAX || o + 3 > cap) return 0;
            const size_t dist = i - cand;
            out[o++] = static_cast<uint8_t>(0x80 | (len - 4));
            out[o++] = static_cast<uint8_t>(dist & 0xff);
            out[o++] = static_cast<uint8_t>(dist >> 8);
            i += len;
            lit = i;
        } else {
            ++i;
        }
    }
    o = put_literals(in + lit, n - lit, out, o, cap);
    return o == SIZE_MAX ? 0 : o;
}

size_t lz_decompress(const uint8_t* in, size_t n, uint8_t* out, size_t cap) {
    size_t i = 0, o = 0;
    while (i < n) {
        const uint8_t b = in[i++];
        if (b < 0x80) {
            const size_t run = static_cast<size_t>(b) + 1;
            if (i + run > n || o + run > cap) return SIZE_MAX;
            std::memcpy(out + o, in + i, run);
            i += run;
            o += run;
        } else {
            const size_t len = static_cast<size_t>(b & 0x7f) + 4;
            if (i + 2 > n) return SIZE_MAX;
            const size_t dist = static_cast<size_t>(in[i]) | (static_cast<size_t>(in[i + 1]) << 8);
            i += 2;
            if (dist == 0 || dist > o || o + len > cap) return SIZE_MAX;
            const uint8_t* from = out + o - dist;
            for (size_t k = 0; k < len; ++k) out[o + k] = from[k];   // may overlap: byte by byte
            o += len;
        }
    }
    return o;
}

// ---------------------------------------------------------------- SHA-256 (FIPS 180-4)

namespace {
const uint32_t kSha[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
    0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
    0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
    0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
    0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
    0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
inline uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
void sha_block(uint32_t st[8], const uint8_t* p) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i)
        w[i] = (static_cast<uint32_t>(p[i * 4]) << 24) | (static_cast<uint32_t>(p[i * 4 + 1]) << 16) |
               (static_cast<uint32_t>(p[i * 4 + 2]) << 8) | p[i * 4 + 3];
    for (int i = 16; i < 64; ++i) {
        const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = st[0], b = st[1], c = st[2], d = st[3], e = st[4], f = st[5], g = st[6], h = st[7];
    for (int i = 0; i < 64; ++i) {
        const uint32_t t1 = h + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + kSha[i] + w[i];
        const uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    st[0] += a; st[1] += b; st[2] += c; st[3] += d; st[4] += e; st[5] += f; st[6] += g; st[7] += h;
}
}  // namespace

void sha256(const uint8_t* data, size_t n, uint8_t out[32]) {
    uint32_t st[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    size_t i = 0;
    for (; i + 64 <= n; i += 64) sha_block(st, data + i);
    uint8_t tail[128] = {0};
    const size_t rest = n - i;
    if (rest) std::memcpy(tail, data + i, rest);
    tail[rest] = 0x80;
    const size_t total = rest + 9 <= 64 ? 64 : 128;
    const uint64_t bits = static_cast<uint64_t>(n) * 8;
    for (int k = 0; k < 8; ++k) tail[total - 1 - k] = static_cast<uint8_t>(bits >> (8 * k));
    sha_block(st, tail);
    if (total == 128) sha_block(st, tail + 64);
    for (int k = 0; k < 8; ++k) {
        out[k * 4] = static_cast<uint8_t>(st[k] >> 24);
        out[k * 4 + 1] = static_cast<uint8_t>(st[k] >> 16);
        out[k * 4 + 2] = static_cast<uint8_t>(st[k] >> 8);
        out[k * 4 + 3] = static_cast<uint8_t>(st[k]);
    }
}

// ---------------------------------------------------------------- sort

namespace {
inline void swap32(uint32_t& a, uint32_t& b) { const uint32_t t = a; a = b; b = t; }
void insertion(uint32_t* a, size_t n) {
    for (size_t i = 1; i < n; ++i) {
        const uint32_t v = a[i];
        size_t j = i;
        while (j > 0 && a[j - 1] > v) { a[j] = a[j - 1]; --j; }
        a[j] = v;
    }
}
}  // namespace

void quicksort(uint32_t* a, size_t n) {
    while (n > 16) {
        // median of three as the pivot, then Hoare's partition
        const size_t mid = n / 2;
        if (a[mid] < a[0]) swap32(a[mid], a[0]);
        if (a[n - 1] < a[0]) swap32(a[n - 1], a[0]);
        if (a[n - 1] < a[mid]) swap32(a[n - 1], a[mid]);
        const uint32_t pivot = a[mid];
        size_t i = 0, j = n - 1;
        for (;;) {
            while (a[i] < pivot) ++i;
            while (a[j] > pivot) --j;
            if (i >= j) break;
            swap32(a[i], a[j]);
            ++i;
            --j;
        }
        const size_t left = j + 1;                    // [0, left) and [left, n)
        if (left < n - left) {                        // recurse into the smaller half: the stack stays shallow
            quicksort(a, left);
            a += left;
            n -= left;
        } else {
            quicksort(a + left, n - left);
            n = left;
        }
    }
    insertion(a, n);
}

// ---------------------------------------------------------------- floating point

uint64_t mandelbrot(int w, int h, int maxit) {
    uint64_t total = 0;
    for (int py = 0; py < h; ++py) {
        const double ci = -1.2 + 2.4 * py / h;
        for (int px = 0; px < w; ++px) {
            const double cr = -2.2 + 3.2 * px / w;
            double zr = 0, zi = 0;
            int it = 0;
            while (it < maxit) {
                const double r2 = zr * zr, i2 = zi * zi;
                if (r2 + i2 > 4.0) break;
                zi = 2.0 * zr * zi + ci;
                zr = r2 - i2 + cr;
                ++it;
            }
            total += static_cast<uint64_t>(it);
        }
    }
    return total;
}

namespace {
struct Bodies {
    std::vector<double> x, y, z, vx, vy, vz, m;
};
double energy(const Bodies& b) {
    const size_t n = b.m.size();
    double e = 0;
    for (size_t i = 0; i < n; ++i) {
        e += 0.5 * b.m[i] * (b.vx[i] * b.vx[i] + b.vy[i] * b.vy[i] + b.vz[i] * b.vz[i]);
        for (size_t j = i + 1; j < n; ++j) {
            const double dx = b.x[i] - b.x[j], dy = b.y[i] - b.y[j], dz = b.z[i] - b.z[j];
            e -= b.m[i] * b.m[j] / std::sqrt(dx * dx + dy * dy + dz * dz + 0.05);
        }
    }
    return e;
}
}  // namespace

NBody nbody(int bodies, int steps) {
    const size_t n = static_cast<size_t>(bodies);
    Bodies b;
    for (auto* v : {&b.x, &b.y, &b.z, &b.vx, &b.vy, &b.vz, &b.m}) v->assign(n, 0.0);
    Rng rng(0xB0D1E5ull);
    auto unit = [&] { return static_cast<double>(rng.below(2000001)) / 1000000.0 - 1.0; };   // [-1, 1], exact steps
    for (size_t i = 0; i < n; ++i) {
        b.x[i] = unit() * 10; b.y[i] = unit() * 10; b.z[i] = unit() * 10;
        b.vx[i] = unit() * 0.1; b.vy[i] = unit() * 0.1; b.vz[i] = unit() * 0.1;
        b.m[i] = 0.5 + static_cast<double>(rng.below(1000)) / 1000.0;
    }
    NBody out;
    out.e0 = energy(b);
    const double dt = 0.01;
    for (int s = 0; s < steps; ++s) {
        for (size_t i = 0; i < n; ++i) {
            for (size_t j = i + 1; j < n; ++j) {
                const double dx = b.x[j] - b.x[i], dy = b.y[j] - b.y[i], dz = b.z[j] - b.z[i];
                const double d2 = dx * dx + dy * dy + dz * dz + 0.05;   // softened: no blow-ups
                const double inv = 1.0 / (d2 * std::sqrt(d2));
                const double fi = b.m[j] * inv * dt, fj = b.m[i] * inv * dt;
                b.vx[i] += dx * fi; b.vy[i] += dy * fi; b.vz[i] += dz * fi;
                b.vx[j] -= dx * fj; b.vy[j] -= dy * fj; b.vz[j] -= dz * fj;
            }
        }
        for (size_t i = 0; i < n; ++i) {
            b.x[i] += b.vx[i] * dt; b.y[i] += b.vy[i] * dt; b.z[i] += b.vz[i] * dt;
        }
        out.pairs += static_cast<uint64_t>(n) * (n - 1) / 2;
    }
    out.e1 = energy(b);
    for (size_t i = 0; i < n; ++i) {
        for (const double v : {b.x[i], b.y[i], b.z[i]}) {
            uint64_t u;
            std::memcpy(&u, &v, 8);
            out.bits = (out.bits ^ u) * 0x100000001B3ull + (out.bits >> 29);
        }
    }
    return out;
}

// ---------------------------------------------------------------- memory

void make_cycle(std::vector<uint32_t>& next, size_t n, uint64_t seed) {
    next.resize(n);
    for (size_t i = 0; i < n; ++i) next[i] = static_cast<uint32_t>(i);
    Rng rng(seed);
    for (size_t i = n - 1; i > 0; --i) {              // Sattolo: one single cycle through every node
        const size_t j = rng.below(static_cast<uint32_t>(i));
        const uint32_t t = next[i];
        next[i] = next[j];
        next[j] = t;
    }
}

uint32_t chase(const uint32_t* next, uint32_t start, size_t hops) {
    uint32_t at = start;
    for (size_t i = 0; i < hops; ++i) at = next[at];
    return at;
}

}  // namespace bench::work
