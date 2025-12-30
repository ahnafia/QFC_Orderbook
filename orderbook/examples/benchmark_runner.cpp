/**
 * Benchmark Runner
 * 
 * Runs performance benchmarks on the orderbook to measure latency.
 */

#include "benchmark.hpp"
#include <iostream>

using namespace orderbook;

int main(int argc, char* argv[]) {
    size_t num_ops = 100000;
    
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--ops" && i + 1 < argc) {
            num_ops = std::stoul(argv[++i]);
        }
    }
    
    Benchmark bench;
    bench.run_full_benchmark(num_ops);
    
    return 0;
}
