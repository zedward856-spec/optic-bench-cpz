// What the device is and how it was doing: recorded with every result, so that a gain (or a
// loss) can be explained. Also the device's identity for the board.
#include "bench.h"

#include "workloads.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/utsname.h>
#include <thread>
#include <unistd.h>

namespace bench {

namespace {

std::string printable(const std::string& s, size_t max) {
    std::string o;
    for (const char ch : s) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (c >= 32 && c < 127 && c != '"' && c != '\\') o += ch;
    }
    while (!o.empty() && o.back() == ' ') o.pop_back();
    return o.substr(0, max);
}

double cpu_temp() {
    const std::string t = read_text("/sys/class/thermal/thermal_zone0/temp");
    if (t.empty()) return -1;
    return std::atof(t.c_str()) / 1000.0;
}

// The firmware's throttling flags: bit 0 under-voltage now, 1 frequency capped now, 2 throttled
// now, 3 soft temperature limit now; bits 16-19 the same "has happened since boot".
std::string throttled() {
    std::string out = run_capture({"vcgencmd", "get_throttled"}, 3);
    const size_t eq = out.find("0x");
    if (eq != std::string::npos) return printable(out.substr(eq), 12);
    for (const char* p : {"/sys/devices/platform/soc/soc:firmware/get_throttled",
                          "/sys/class/hwmon/hwmon0/in0_lcrit_alarm"}) {
        const std::string v = read_text(p);
        if (v.empty()) continue;
        if (std::strstr(p, "hwmon")) return v == "0" ? "0x0" : "0x1";   // only the under-voltage alarm
        return "0x" + printable(v, 10);
    }
    return "";
}

// The disk a folder lives on: its product name and size, through /sys/dev/block.
void disk_of(const std::string& dir, std::string& name, double& gb) {
    struct stat st;
    if (stat(dir.c_str(), &st) != 0) return;
    char link[96];
    std::snprintf(link, sizeof link, "/sys/dev/block/%u:%u", major(st.st_dev), minor(st.st_dev));
    char* real = realpath(link, nullptr);
    if (!real) return;
    std::string p = real;
    std::free(real);
    if (access((p + "/partition").c_str(), F_OK) == 0) p = p.substr(0, p.rfind('/'));   // a partition: up to its disk
    for (const char* f : {"/device/name", "/device/model"}) {
        name = printable(read_text(p + f), 32);
        if (!name.empty()) break;
    }
    const std::string sectors = read_text(p + "/size");
    if (!sectors.empty()) gb = std::atof(sectors.c_str()) * 512.0 / 1e9;
}

}  // namespace

void read_context_before(Context& ctx, const std::string& storage_dir) {
    ctx.temp_before = cpu_temp();
    ctx.governor = printable(read_text("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor"), 24);
    ctx.max_khz = std::atol(read_text("/sys/devices/system/cpu/cpu0/cpufreq/scaling_max_freq").c_str());
    struct utsname u;
    if (uname(&u) == 0) ctx.kernel = printable(u.release, 48);
    ctx.model = printable(read_text("/proc/device-tree/model"), 60);
    ctx.cores = static_cast<int>(std::thread::hardware_concurrency());
    const std::string mi = read_text("/proc/meminfo");
    const size_t at = mi.find("MemTotal:");
    if (at != std::string::npos) ctx.ram_mb = std::atol(mi.c_str() + at + 9) / 1024;
    ctx.avail_mb = mem_available_mb();
    const std::string la = read_text("/proc/loadavg");
    if (!la.empty()) ctx.load1 = std::atof(la.c_str());
    disk_of(storage_dir, ctx.card, ctx.card_gb);
}

void read_context_after(Context& ctx) {
    ctx.temp_after = cpu_temp();
    ctx.throttled = throttled();
}

// ---------------------------------------------------------------- identity

std::string sha256_hex(const std::string& data) {
    uint8_t d[32];
    work::sha256(reinterpret_cast<const uint8_t*>(data.data()), data.size(), d);
    static const char* k = "0123456789abcdef";
    std::string s;
    for (const uint8_t b : d) { s += k[b >> 4]; s += k[b & 15]; }
    return s;
}

// The salt only makes this id useless to anything but Optic Bench: another program that hashes
// the same serial gets a different value.
std::string device_id_from_serial(const std::string& serial) {
    return sha256_hex(serial + ":optic-bench:device-id:v1:9f1c6a0d");
}

std::string board_key(const std::string& id) { return sha256_hex("optic-bench-board:v1:" + id); }

std::string short_code(const std::string& id) {
    std::string k = board_key(id).substr(0, 8);
    std::transform(k.begin(), k.end(), k.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return k.substr(0, 4) + "-" + k.substr(4, 4);
}

std::string device_id() {
    std::string serial;
    if (const char* e = std::getenv("OPTIC_BENCH_FAKE_SERIAL"); e && *e) serial = e;            // PC testing
    if (serial.empty()) {
        const std::string info = read_text("/proc/cpuinfo");
        size_t at = info.find("\nSerial");
        if (at != std::string::npos) {
            at = info.find(':', at);
            const size_t end = info.find('\n', at);
            if (at != std::string::npos) serial = printable(info.substr(at + 1, end == std::string::npos ? end : end - at - 1), 64);
            while (!serial.empty() && serial.front() == ' ') serial.erase(serial.begin());
        }
    }
    if (serial.empty()) serial = printable(read_text("/sys/firmware/devicetree/base/serial-number"), 64);
    if (serial.find_first_not_of('0') == std::string::npos) serial.clear();                     // "0000000000000000" is no serial
    if (!serial.empty()) return device_id_from_serial(serial);
    // No serial (a PC): a random id, made once and kept. It identifies this install, nothing else.
    const std::string path = default_storage_dir() + "/install-id";
    std::string id = read_text(path);
    if (id.size() == 64 && id.find_first_not_of("0123456789abcdef") == std::string::npos) return id;
    uint8_t rnd[32] = {0};
    if (FILE* f = std::fopen("/dev/urandom", "rb")) {
        const size_t got = std::fread(rnd, 1, sizeof rnd, f);
        (void)got;
        std::fclose(f);
    }
    id = sha256_hex(std::string(reinterpret_cast<const char*>(rnd), sizeof rnd) + ":optic-bench:install");
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd >= 0) {
        const ssize_t w = ::write(fd, id.data(), id.size());
        (void)w;
        ::close(fd);
    }
    return id;
}

}  // namespace bench
