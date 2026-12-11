// The result as JSON (history file, and the body sent to the board) and back.
#include "bench.h"

#include "../view/velvet/json_lite.h"

#include <cmath>
#include <cstdio>
#include <fstream>

#include <unistd.h>

namespace bench {

namespace {

std::string esc(const std::string& s) {
    std::string o;
    for (const char ch : s) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (c == '"' || c == '\\') { o += '\\'; o += ch; }
        else if (c < 0x20 || c >= 0x7f) o += ' ';
        else o += ch;
    }
    return o;
}
std::string num(double v, int decimals = 3) {
    if (!std::isfinite(v)) return "0";
    char b[48];
    std::snprintf(b, sizeof b, "%.*f", decimals, v);
    std::string s = b;
    if (s.find('.') != std::string::npos) {
        while (s.back() == '0') s.pop_back();
        if (s.back() == '.') s.pop_back();
    }
    return s == "-0" ? "0" : s;
}
const char* status_name(Status s) {
    switch (s) {
        case Status::Ok: return "ok";
        case Status::Failed: return "failed";
        case Status::Skipped: return "skipped";
        case Status::Cancelled: return "cancelled";
        default: return "none";
    }
}
Status status_from(const std::string& s) {
    if (s == "ok") return Status::Ok;
    if (s == "failed") return Status::Failed;
    if (s == "skipped") return Status::Skipped;
    if (s == "cancelled") return Status::Cancelled;
    return Status::None;
}
const char* const kSectionKey[SecCount] = {"cpu", "ram", "storage", "graphics"};
const char* const kGroupKey[GrpCount] = {"cpu_single", "cpu_multi", "ram_mem", "storage_card", "gfx_2d", "gfx_panel", "gpu"};

}  // namespace

// Scores go out as whole numbers (what is shown is what is stored); raw values keep 3 decimals.
std::string to_json(const Result& r, const std::string& device, const std::string& nick) {
    std::string j = "{\"v\":1,\"app\":\"" + esc(r.app) + "\"";
    if (!device.empty()) j += ",\"device\":\"" + esc(device) + "\"";
    if (!nick.empty()) j += ",\"nick\":\"" + esc(nick) + "\"";
    j += ",\"when\":" + std::to_string(r.when) + ",\"duration_s\":" + num(r.duration_s, 1);
    j += ",\"scores\":{\"overall\":" + num(std::round(r.scores.overall), 0);
    for (int s = 0; s < SecCount; ++s) j += std::string(",\"") + kSectionKey[s] + "\":" + num(std::round(r.scores.section[s]), 0);
    for (int g = 0; g < GrpCount; ++g) {
        if (g == GrpRam || g == GrpStorage) continue;          // the same as their sections
        if (r.scores.group[g] > 0) j += std::string(",\"") + kGroupKey[g] + "\":" + num(std::round(r.scores.group[g]), 0);
    }
    j += "},\"raw\":{";
    bool first = true;
    for (int i = 0; i < kSpecCount; ++i) {
        const Metric& m = r.m[static_cast<size_t>(i)];
        if (m.status != Status::Ok) continue;
        j += std::string(first ? "" : ",") + "\"" + kSpecs[i].id + "\":" + num(m.value);
        first = false;
    }
    j += "},\"notes\":{";
    first = true;
    for (int i = 0; i < kSpecCount; ++i) {
        const Metric& m = r.m[static_cast<size_t>(i)];
        if (m.status == Status::Ok && m.note.empty()) continue;
        j += std::string(first ? "" : ",") + "\"" + kSpecs[i].id + "\":\"" + status_name(m.status) + (m.note.empty() ? "" : ": " + esc(m.note)) + "\"";
        first = false;
    }
    const Context& c = r.ctx;
    j += "},\"ctx\":{\"temp_before\":" + num(c.temp_before, 1) + ",\"temp_after\":" + num(c.temp_after, 1);
    j += ",\"throttled\":\"" + esc(c.throttled) + "\",\"governor\":\"" + esc(c.governor) + "\",\"max_khz\":" + std::to_string(c.max_khz);
    j += ",\"kernel\":\"" + esc(c.kernel) + "\",\"model\":\"" + esc(c.model) + "\",\"cores\":" + std::to_string(c.cores);
    j += ",\"ram_mb\":" + std::to_string(c.ram_mb) + ",\"avail_mb\":" + std::to_string(c.avail_mb);
    j += ",\"card\":\"" + esc(c.card) + "\",\"card_gb\":" + num(c.card_gb, 1) + ",\"load1\":" + num(c.load1, 2);
    j += std::string(",\"direct_io\":") + (c.direct_io ? "true" : "false") + ",\"gpu\":\"" + esc(c.gpu) + "\"";
    j += ",\"gpu_why\":\"" + esc(c.gpu_why) + "\"";
    j += std::string(",\"ram_scaled\":") + (c.ram_scaled ? "true" : "false");
    j += std::string(",\"on_panel\":") + (c.on_panel ? "true" : "false") + "}}";
    return j;
}

bool from_json(const std::string& text, Result& out) {
    const velvet::J j = velvet::json_parse(text);
    if (j.t != velvet::J::Obj || j["v"].n != 1 || j["scores"].t != velvet::J::Obj || j["raw"].t != velvet::J::Obj) return false;
    out = Result();
    out.app = j["app"].s;
    out.when = static_cast<long>(j["when"].n);
    out.duration_s = j["duration_s"].n;
    for (const auto& kv : j["raw"].o) {
        const int i = spec_index(kv.first);
        if (i < 0) continue;
        out.m[static_cast<size_t>(i)].value = kv.second.n;
        out.m[static_cast<size_t>(i)].status = Status::Ok;
    }
    for (const auto& kv : j["notes"].o) {
        const int i = spec_index(kv.first);
        if (i < 0) continue;
        const std::string& s = kv.second.s;
        const size_t colon = s.find(": ");
        Metric& m = out.m[static_cast<size_t>(i)];
        m.status = status_from(s.substr(0, colon));
        m.note = colon == std::string::npos ? "" : s.substr(colon + 2);
    }
    const velvet::J& c = j["ctx"];
    Context& x = out.ctx;
    x.temp_before = c["temp_before"].n; x.temp_after = c["temp_after"].n;
    x.throttled = c["throttled"].s; x.governor = c["governor"].s; x.max_khz = static_cast<long>(c["max_khz"].n);
    x.kernel = c["kernel"].s; x.model = c["model"].s; x.cores = static_cast<int>(c["cores"].n);
    x.ram_mb = static_cast<long>(c["ram_mb"].n); x.avail_mb = static_cast<long>(c["avail_mb"].n);
    x.card = c["card"].s; x.card_gb = c["card_gb"].n; x.load1 = c["load1"].n;
    x.direct_io = c["direct_io"].b; x.gpu = c["gpu"].s; x.gpu_why = c["gpu_why"].s;
    x.ram_scaled = c["ram_scaled"].b; x.on_panel = c["on_panel"].b;
    // The scores are the ones stored: a later version with other reference numbers must not
    // rewrite what an old run scored. Per-test scores are worked out again from them only for show.
    compute_scores(out);
    const velvet::J& s = j["scores"];
    out.scores.overall = s["overall"].n;
    for (int k = 0; k < SecCount; ++k) out.scores.section[k] = s[kSectionKey[k]].n;
    for (int g = 0; g < GrpCount; ++g) {
        if (g == GrpRam) out.scores.group[g] = out.scores.section[SecRam];
        else if (g == GrpStorage) out.scores.group[g] = out.scores.section[SecStorage];
        else out.scores.group[g] = s[kGroupKey[g]].n;
    }
    return true;
}

std::string history_path() { return default_storage_dir() + "/history.jsonl"; }

std::vector<Result> load_history(const std::string& path) {
    std::vector<Result> out;
    std::ifstream f(path);
    std::string line;
    while (std::getline(f, line)) {
        Result r;
        if (!line.empty() && from_json(line, r)) out.push_back(std::move(r));
    }
    return out;
}

bool append_history(const Result& r, const std::string& path) {
    std::vector<std::string> lines;
    {
        std::ifstream f(path);
        std::string line;
        while (std::getline(f, line))
            if (!line.empty()) lines.push_back(line);
    }
    lines.push_back(to_json(r));
    const size_t from = lines.size() > static_cast<size_t>(kHistoryMax) ? lines.size() - kHistoryMax : 0;
    const std::string tmp = path + ".new";
    {
        std::ofstream f(tmp, std::ios::trunc);
        if (!f) return false;
        for (size_t i = from; i < lines.size(); ++i) f << lines[i] << "\n";
        if (!f.good()) return false;
    }
    return std::rename(tmp.c_str(), path.c_str()) == 0;
}

}  // namespace bench
