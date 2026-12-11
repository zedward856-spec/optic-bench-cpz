// Optic Bench without a screen: every test that needs none (CPU, RAM, card, GPU, and the 2D
// drawing test rendered off-screen), as a table and as the result JSON. For measuring a device
// over ssh; the on-panel 2D test is left out because it would draw over whatever is on screen.
//   optic_bench_cli [--dir DIR] [--quick SCALE] [--runs N] [--no-storage] [--no-gpu] [--no-2d] [--json]
#include "bench/bench.h"
#include "bench/gpu.h"
#include "view/bench/gfx2d.h"

#include "lvgl.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <thread>

using namespace bench;

static uint32_t tick_ms() { return static_cast<uint32_t>(now_s() * 1000.0); }

int main(int argc, char** argv) {
    if (int code = 0; handle_gpu_child(argc, argv, code)) return code;
    std::string dir = default_storage_dir();
    double scale = 1.0;
    int runs = 1;
    bool storage = true, gpu = true, two_d = true, json = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--dir" && i + 1 < argc) dir = argv[++i];
        else if (a == "--quick" && i + 1 < argc) scale = std::atof(argv[++i]);
        else if (a == "--runs" && i + 1 < argc) runs = std::atoi(argv[++i]);
        else if (a == "--no-storage") storage = false;
        else if (a == "--no-gpu") gpu = false;
        else if (a == "--no-2d") two_d = false;
        else if (a == "--json") json = true;
        else { std::fprintf(stderr, "unknown option %s\n", a.c_str()); return 2; }
    }
    if (!(scale >= 0.02 && scale <= 4.0)) scale = 1.0;
    const std::string no = preflight();
    if (!no.empty()) { std::fprintf(stderr, "%s\n", no.c_str()); return 3; }
    if (two_d) {
        lv_init();
        lv_tick_set_cb(tick_ms);
    }
    for (int run = 0; run < runs; ++run) {
        Result r;
        Control c;
        const double t0 = now_s();
        read_context_before(r.ctx, dir);
        run_cpu(r, false, c, scale);
        run_cpu(r, true, c, scale);
        run_ram(r, c, scale);
        if (storage) run_storage(r, dir, c, scale);
        if (gpu) run_gpu(r, c, scale);
        else { r["gpu_fps"].status = Status::Skipped; r.ctx.gpu_why = "left out (--no-gpu)"; }
        if (two_d) {
            gfx::Scene2D scene(nullptr);
            const int first = spec_index("g2_fill");
            for (int s = 0; s < gfx::SceneCount; ++s) {
                scene.begin(s);
                while (scene.seconds() < kSpecs[first + s].seconds * scale) scene.run_for(0.1);
                Metric& m = r.m[static_cast<size_t>(first + s)];
                if (!scene.picture_ok()) { m.status = Status::Failed; m.note = "wrong picture"; }
                else { m.status = Status::Ok; m.value = scene.fps(); }
            }
        }
        read_context_after(r.ctx);
        r.when = static_cast<long>(std::time(nullptr));
        r.duration_s = now_s() - t0;
        compute_scores(r);
        if (json) { std::printf("%s\n", to_json(r).c_str()); std::fflush(stdout); continue; }
        std::printf("Optic Bench %s (headless)  run %d of %d  took %.1f s\n", OPTIC_BENCH_VERSION, run + 1, runs, r.duration_s);
        int group = -1;
        for (int i = 0; i < kSpecCount; ++i) {
            const Metric& m = r.m[static_cast<size_t>(i)];
            if (kSpecs[i].group != group) {
                group = kSpecs[i].group;
                std::printf("-- %s  (score %.0f)\n", kGroupName[group], r.scores.group[group]);
            }
            if (m.status == Status::Ok) std::printf("   %-13s %-16s %12.3f %-9s score %7.1f  %s\n", kSpecs[i].id, kSpecs[i].name, m.value, kSpecs[i].unit, m.score, m.note.c_str());
            else std::printf("   %-13s %-16s %s %s\n", kSpecs[i].id, kSpecs[i].name,
                             m.status == Status::Failed ? "FAILED" : m.status == Status::Skipped ? "skipped" : "not run", m.note.c_str());
        }
        const Context& x = r.ctx;
        std::printf("-- context\n   model %s | kernel %s | %d cores %s %ld kHz\n   RAM %ld MB (%ld free) | card \"%s\" %.1f GB | direct I/O %s\n"
                    "   temp %.1f -> %.1f C | throttled %s | load %.2f | GPU %s%s\n",
                    x.model.c_str(), x.kernel.c_str(), x.cores, x.governor.c_str(), x.max_khz, x.ram_mb, x.avail_mb, x.card.c_str(), x.card_gb,
                    x.direct_io ? "yes" : "NO", x.temp_before, x.temp_after, x.throttled.c_str(), x.load1,
                    x.gpu.empty() ? "none: " : x.gpu.c_str(), x.gpu.empty() ? x.gpu_why.c_str() : "");
        std::printf("-- sections  CPU %.0f  RAM %.0f  Storage %.0f  Graphics %.0f (needs the panel test)  overall %.0f\n\n", r.scores.section[SecCpu],
                    r.scores.section[SecRam], r.scores.section[SecStorage], r.scores.section[SecGraphics], r.scores.overall);
        std::printf("JSON %s\n\n", to_json(r).c_str());
        std::fflush(stdout);
    }
    return 0;
}
