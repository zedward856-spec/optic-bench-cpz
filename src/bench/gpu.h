// The GPU test's own process: `optic-bench --gpu-test <seconds>` runs it and prints one line.
#pragma once

namespace bench {
// 0 always; prints "GPU ok fps=<n> frames=<n> renderer=<text>", "GPU skip <why>" or "GPU fail <why>".
int gpu_child_main(double seconds);
// true if argv asks for the GPU child; then `code` is what main should return
bool handle_gpu_child(int argc, char** argv, int& code);
}  // namespace bench
