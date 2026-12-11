// Optic Bench: the reference unit. A score of 1000 means "as fast as this device".
//
// ONE place for every reference number. Each is the raw result of that test on the reference
// unit, in the test's own unit. tools/set-reference.py rewrites this file from a result (a line
// of the app's history file, or the JSON line the headless runner prints): run the benchmark on
// the reference device, then
//     tools/set-reference.py result.json "where the numbers come from"
//
// PROVENANCE-BEGIN
// One run in the app (0.1.1) on the developer's own Kickstarter CardputerZero, 2026-11-26, idle (1-minute load 0.48), 62 -> 69 C, on the device's own panel.
// Set 2026-11-27 from a result of app 0.1.1: Raspberry Pi Compute Module 0 Rev 1.0, kernel 6.18.39+rpt-rpi-v8,
// governor ondemand at 1000 MHz, 62.3 -> 68.8 C, throttling flags 0x20000, load 0.48, card "SD" 31.3 GB.
// PROVENANCE-END
#pragma once

namespace bench::ref {

// --- CPU, one thread
constexpr double cpu_s_lz = 26.27;      // MB/s      LZ compress + decompress
constexpr double cpu_s_sha = 32.52;     // MB/s      SHA-256
constexpr double cpu_s_sort = 4.48;    // M keys/s  quicksort of 32-bit keys
constexpr double cpu_s_mandel = 45.27;  // M iter/s  Mandelbrot, double precision
constexpr double cpu_s_nbody = 7.049;   // M pairs/s n-body gravity, double precision
constexpr double cpu_s_chase = 5.706;   // M hops/s  pointer chasing through 8 MB
// --- CPU, four threads
constexpr double cpu_m_lz = 76.36;
constexpr double cpu_m_sha = 115.9;
constexpr double cpu_m_sort = 15.11;
constexpr double cpu_m_mandel = 162.8;
constexpr double cpu_m_nbody = 26.72;
constexpr double cpu_m_chase = 16.25;
// --- RAM
constexpr double ram_fill = 1701;      // MB/s      memset
constexpr double ram_copy = 1019;      // MB/s      memcpy
constexpr double ram_lat = 178.6;       // ns        one random read in 16 MB (lower is better)
// --- storage (the card)
constexpr double st_read = 23;       // MB/s      sequential read, cache bypassed
constexpr double st_rand = 1762;       // IOPS      random 4K read, cache bypassed
constexpr double st_write = 16.48;      // MB/s      sequential write of 32 MB, synced
// --- 2D drawing through LVGL, rendered off-screen (frames per second)
constexpr double g2_fill = 47.82;
constexpr double g2_text = 273.6;
constexpr double g2_image = 185;
constexpr double g2_alpha = 58.42;
// --- 2D drawing through LVGL, on the device's own panel (frames per second)
constexpr double gp_fill = 22.33;
constexpr double gp_text = 208.6;
constexpr double gp_image = 103.5;
constexpr double gp_alpha = 31.28;
// --- GPU (GLES 2 through EGL/GBM, off-screen), frames per second
constexpr double gpu_fps = 293.2;

// false: placeholders only (the app then says so beside every score)
constexpr bool kReferenceMeasured = true;
// true: the on-panel numbers were not measured on the panel but copied from the off-screen ones
constexpr bool kPanelIsPlaceholder = false;

}  // namespace bench::ref
