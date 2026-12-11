# Optic Bench

A benchmark for the **M5Stack CardputerZero**: it measures how fast your unit is and gives it a score you can compare. 1000 = as fast as the reference CardputerZero.

Install it from the CardputerZero app store, or build it yourself (below).

## Tests

- **CPU:** six tests on one thread and on all four (compression, SHA-256, sorting, Mandelbrot, n-body, pointer chasing).
- **RAM:** fill, copy and random-read latency.
- **Storage:** sequential read and write, random 4K reads on the card.
- **2D:** LVGL drawing off-screen and on the device's own panel.
- **GPU:** an OpenGL ES 2 scene through the VC4 driver, when the driver is present.

Each result keeps the temperature, load and throttling state it was measured in, so a fair run can be told from a hot one. A run takes about 100 seconds. Results stay on the device; sharing one to the public board is optional and only happens when you choose it.

## Building

The `.deb` for the CardputerZero (arm64) is cross-compiled with Zig:

```sh
VERSION=0.1.3 ZIG=<zig 0.13> tools/build-deb.sh
```

The header of `tools/build-deb.sh` lists everything it uses. `BENCH_SERVER=<url>` sets the results board the package shares to (none is built in). A desktop build with SDL runs on a PC:

```sh
cmake --preset linux-x86-64 && cmake --build build/linux-x86-64
```

## Licences

- Optic Bench: MIT ([LICENSE](LICENSE)).
- Fonts in `assets/fonts/`: see [assets/fonts/LICENSE.txt](assets/fonts/LICENSE.txt).
