// The CPU kernels, exposed one by one so the self-test can check each against known answers.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace bench::work {

// --- LZ: a small LZ77 coder of our own. Stream: a byte b < 0x80 starts a run of b+1 literal
// bytes; a byte b >= 0x80 is a match of (b & 0x7f) + 4 bytes at a 16-bit distance that follows.
size_t lz_bound(size_t n);                                                    // room the output may need
constexpr size_t kLzTableSize = 1u << 15;                                     // entries of the match table
// `table`: kLzTableSize entries of work space (the caller's, so no thread needs a big stack or TLS)
size_t lz_compress(const uint8_t* in, size_t n, uint8_t* out, size_t cap, uint32_t* table);   // 0: out of room
size_t lz_compress(const uint8_t* in, size_t n, uint8_t* out, size_t cap);    // the same, with its own table
size_t lz_decompress(const uint8_t* in, size_t n, uint8_t* out, size_t cap);  // SIZE_MAX: broken stream
void make_text(std::vector<uint8_t>& out, size_t n, uint64_t seed);           // word-like, compressible
void make_bytes(std::vector<uint8_t>& out, size_t n, uint64_t seed);          // plain splitmix64 bytes (LE)

void sha256(const uint8_t* data, size_t n, uint8_t out[32]);

void quicksort(uint32_t* a, size_t n);

// total iterations over a w x h grid of the set's usual window, at most `maxit` per point
uint64_t mandelbrot(int w, int h, int maxit);

struct NBody {
    double e0{0}, e1{0};   // total energy before and after
    uint64_t bits{0};      // the final positions, bit for bit, folded together
    uint64_t pairs{0};     // pair interactions computed
};
NBody nbody(int bodies, int steps);

void make_cycle(std::vector<uint32_t>& next, size_t n, uint64_t seed);   // one cycle through all n (Sattolo)
uint32_t chase(const uint32_t* next, uint32_t start, size_t hops);

// The fixed problem sizes and their known answers (the same on every machine).
constexpr size_t kLzBytes = 1u << 20;
constexpr uint64_t kLzSeed = 0x0B71C0DEull;
extern const size_t kLzPackedSize;            // lz_compress of make_text(kLzBytes, kLzSeed)
constexpr size_t kShaBytes = 2u << 20;
constexpr uint64_t kShaSeed = 0x5EEDull;
extern const char* const kShaDigest;          // of make_bytes(kShaBytes, kShaSeed), hex
constexpr size_t kSortKeys = 250000;
constexpr uint64_t kSortSeed = 0x50F7ull;
constexpr int kMandelW = 256, kMandelH = 192, kMandelMax = 400;
extern const uint64_t kMandelTotal;
constexpr int kNBodies = 96, kNSteps = 100;
extern const uint64_t kNBodyBits;
constexpr size_t kChaseNodes = 2u << 20;      // 8 MB of 32-bit links
constexpr uint64_t kChaseSeed = 0xC4A5Eull;

}  // namespace bench::work
