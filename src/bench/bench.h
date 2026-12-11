// Optic Bench core: the tests, the scores and the result record. No LVGL in here, so the same
// code runs in the app, in the self-test and in the headless device tool.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace bench {

#ifndef OPTIC_BENCH_VERSION
#define OPTIC_BENCH_VERSION "0.1.0"
#endif

enum class Status { None, Ok, Failed, Skipped, Cancelled };
enum Section { SecCpu, SecRam, SecStorage, SecGraphics, SecCount };
// groups inside a section; a group's score is the geometric mean of its tests
enum Group { GrpCpuSingle, GrpCpuMulti, GrpRam, GrpStorage, Grp2D, GrpPanel, GrpGpu, GrpCount };

struct Spec {
    const char* id;      // "cpu_s_lz": the key in the result's "raw"
    const char* name;    // "LZ compress"
    const char* unit;    // "MB/s"
    Section section;
    Group group;
    double reference;    // the reference unit's raw value (bench_reference.h)
    bool lower_is_better;
    double seconds;      // how long the test is planned to take on the device
    int decimals;        // for showing the raw value
    double weight;       // its share in the group's score (a weighted geometric mean)
};
extern const Spec kSpecs[];
extern const int kSpecCount;
int spec_index(const std::string& id);   // -1: unknown
extern const char* const kSectionName[SecCount];
extern const char* const kGroupName[GrpCount];

struct Metric {
    double value{0};
    double score{0};          // 1000 = the reference unit; 0 = none
    Status status{Status::None};
    std::string note;         // why it failed / was skipped / how it was measured
};

// What the device was like during the run, so a gain can be explained.
struct Context {
    double temp_before{-1}, temp_after{-1};   // deg C, -1: unknown
    std::string throttled;                    // "0x0" as the firmware reports it, "" unknown
    std::string governor;                     // "ondemand"
    long max_khz{0};                          // the CPU's top frequency now (scaling_max_freq)
    std::string kernel;                       // uname -r
    std::string model;                        // "Raspberry Pi Compute Module 0 Rev 1.0"
    int cores{0};
    long ram_mb{0};                           // MemTotal
    long avail_mb{0};                         // MemAvailable when the run began
    std::string card;                         // the card's product name ("SD32G")
    double card_gb{0};
    double load1{-1};                         // 1-minute load average when the run began
    bool direct_io{false};                    // the storage test bypassed the page cache
    std::string gpu;                          // GL_RENDERER of the GPU test, "" if there was none
    std::string gpu_why;                      // why there was no GPU test
    bool ram_scaled{false};                   // the RAM test ran smaller than standard (little free memory)
    bool on_panel{false};                     // the panel test drew on the device's own screen
};

struct Scores {
    double overall{0};
    double section[SecCount]{};
    double group[GrpCount]{};
};

struct Result {
    std::string app{OPTIC_BENCH_VERSION};
    long when{0};              // unix seconds, the run's end
    double duration_s{0};
    std::vector<Metric> m;     // one per kSpecs entry
    Context ctx;
    Scores scores;
    Result();
    Metric& operator[](const char* id);
    const Metric* find(const char* id) const;
    bool complete() const { return scores.overall > 0; }
    bool has_gpu() const;
};

// ---- progress and cancelling
struct Control {
    std::atomic<bool> cancel{false};
    std::atomic<int> spec{-1};        // the test running now (index into kSpecs)
    std::atomic<int> permille{0};     // how far that test is
    void at(int index, double fraction);
    bool cancelled() const { return cancel.load(std::memory_order_relaxed); }
};

// ---- the tests (each fills its metrics; never throws)
// seconds_scale: 1 = the planned durations; the self-test uses a small value to stay quick.
void run_cpu(Result& r, bool multi, Control& c, double seconds_scale = 1.0);
void run_ram(Result& r, Control& c, double seconds_scale = 1.0);
void run_storage(Result& r, const std::string& dir, Control& c, double seconds_scale = 1.0);
void run_gpu(Result& r, Control& c, double seconds_scale = 1.0);
void read_context_before(Context& ctx, const std::string& storage_dir);
void read_context_after(Context& ctx);
// "" if a run may start; else the reason (too little free memory)
std::string preflight();
std::string default_storage_dir();          // ~/.local/share/optic-bench (made if missing)
double planned_seconds(int from_spec = 0);  // the planned time of the tests from this one on

// ---- score maths
double geomean(const std::vector<double>& v);   // 0 if empty or any value <= 0
double geomean(const std::vector<double>& v, const std::vector<double>& weights);
double score_of(const Spec& s, double value);   // 1000 * value / reference (or the inverse)
void compute_scores(Result& r);                 // fills every metric's score, the groups, the sections, overall

// ---- the record: JSON for the history file and for the board
std::string to_json(const Result& r, const std::string& device_id = "", const std::string& nick = "");
bool from_json(const std::string& text, Result& out);
std::string format_value(const Spec& s, double v);

// ---- history (one JSON line per run, the newest last; at most kHistoryMax kept)
constexpr int kHistoryMax = 50;
std::string history_path();
std::vector<Result> load_history(const std::string& path = history_path());
bool append_history(const Result& r, const std::string& path = history_path());

// ---- device identity
std::string sha256_hex(const std::string& data);
// SHA-256(serial + app salt), 64 hex digits. The raw serial never leaves this function.
std::string device_id_from_serial(const std::string& serial);
std::string device_id();                         // from the CPU serial; a stored random id if there is none
std::string board_key(const std::string& device_id);   // what the server stores: a second hash
std::string short_code(const std::string& device_id);  // "7F3A-91C2", from the board key

// ---- small helpers shared by the tests
double now_s();                       // monotonic seconds
long mem_available_mb();              // from /proc/meminfo, -1 unknown
std::string read_text(const std::string& path);   // trimmed, "" if unreadable
std::string run_capture(const std::vector<std::string>& argv, int timeout_s = 5);   // no shell

struct Rng {                          // splitmix64: the same numbers everywhere
    uint64_t s;
    explicit Rng(uint64_t seed) : s(seed) {}
    uint64_t next() {
        uint64_t z = (s += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    uint32_t below(uint32_t n) { return static_cast<uint32_t>((next() >> 32) * static_cast<uint64_t>(n) >> 32); }
};

}  // namespace bench
