/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "app.h"
#include "bench/gpu.h"

int main(int argc, char** argv) {
    // the GPU test runs in a process of its own (see bench/gpu.cpp)
    if (int code = 0; bench::handle_gpu_child(argc, argv, code)) return code;
    app::Application application;
    return application.run();
}
