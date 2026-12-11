#!/usr/bin/python3
"""Independent check of the known answers in src/bench/workloads.cpp and of the device-id hash.

Recomputes them with Python's own arithmetic and hashlib (nothing shared with the C++ code) and
compares with what `optic_bench_selftest --answers` prints.

  tools/check_answers.py build/desktop/optic_bench_selftest
"""
import hashlib
import math
import struct
import subprocess
import sys

M = (1 << 64) - 1


class Rng:                      # splitmix64
    def __init__(self, seed):
        self.s = seed

    def next(self):
        self.s = (self.s + 0x9E3779B97F4A7C15) & M
        z = self.s
        z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & M
        z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & M
        return z ^ (z >> 31)

    def below(self, n):
        return ((self.next() >> 32) * n) >> 32


def sha_digest():
    rng = Rng(0x5EED)
    n = 2 << 20
    data = b"".join(struct.pack("<Q", rng.next()) for _ in range(n // 8))
    return hashlib.sha256(data).hexdigest()


def mandel_total(w=256, h=192, maxit=400):
    total = 0
    for py in range(h):
        ci = -1.2 + 2.4 * py / h
        for px in range(w):
            cr = -2.2 + 3.2 * px / w
            zr = zi = 0.0
            it = 0
            while it < maxit:
                r2, i2 = zr * zr, zi * zi
                if r2 + i2 > 4.0:
                    break
                zi = 2.0 * zr * zi + ci
                zr = r2 - i2 + cr
                it += 1
            total += it
    return total


def nbody(n=96, steps=100):
    rng = Rng(0xB0D1E5)

    def unit():
        return rng.below(2000001) / 1000000.0 - 1.0
    x, y, z, vx, vy, vz, m = ([0.0] * n for _ in range(7))
    for i in range(n):
        x[i] = unit() * 10; y[i] = unit() * 10; z[i] = unit() * 10
        vx[i] = unit() * 0.1; vy[i] = unit() * 0.1; vz[i] = unit() * 0.1
        m[i] = 0.5 + rng.below(1000) / 1000.0

    def energy():
        e = 0.0
        for i in range(n):
            e += 0.5 * m[i] * (vx[i] * vx[i] + vy[i] * vy[i] + vz[i] * vz[i])
            for j in range(i + 1, n):
                dx, dy, dz = x[i] - x[j], y[i] - y[j], z[i] - z[j]
                e -= m[i] * m[j] / math.sqrt(dx * dx + dy * dy + dz * dz + 0.05)
        return e
    e0 = energy()
    dt = 0.01
    for _ in range(steps):
        for i in range(n):
            for j in range(i + 1, n):
                dx, dy, dz = x[j] - x[i], y[j] - y[i], z[j] - z[i]
                d2 = dx * dx + dy * dy + dz * dz + 0.05
                inv = 1.0 / (d2 * math.sqrt(d2))
                fi, fj = m[j] * inv * dt, m[i] * inv * dt
                vx[i] += dx * fi; vy[i] += dy * fi; vz[i] += dz * fi
                vx[j] -= dx * fj; vy[j] -= dy * fj; vz[j] -= dz * fj
        for i in range(n):
            x[i] += vx[i] * dt; y[i] += vy[i] * dt; z[i] += vz[i] * dt
    e1 = energy()
    bits = 0
    for i in range(n):
        for v in (x[i], y[i], z[i]):
            u = struct.unpack("<Q", struct.pack("<d", v))[0]
            bits = (((bits ^ u) * 0x100000001B3) + (bits >> 29)) & M
    return bits, e0, e1


def device_id(serial):
    return hashlib.sha256((serial + ":optic-bench:device-id:v1:9f1c6a0d").encode()).hexdigest()


def main():
    out = subprocess.run([sys.argv[1], "--answers"], capture_output=True, text=True, check=True).stdout
    got = dict(line.split(" = ", 1) for line in out.strip().splitlines())
    bits, e0, e1 = nbody()
    mine = {
        "kShaDigest": sha_digest(),
        "kMandelTotal": str(mandel_total()),
        "kNBodyBits": "0x%016xull" % bits,
        'device_id_from_serial("00000000deadbeef")': device_id("00000000deadbeef"),
    }
    bad = 0
    for key, value in mine.items():
        theirs = got.get(key, "").split("  ")[0]
        ok = theirs == value
        bad += not ok
        print("%-45s %s  %s" % (key, "same" if ok else "DIFFERENT (C++ %s)" % theirs, value))
    print("n-body energy drift (Python): %.3g" % abs((e1 - e0) / e0))
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
