#pragma once

#include "orderbook.hpp"
#include <chrono>
#include <vector>
#include <algorithm>
#include <numeric>
#include <random>
#include <iomanip>
#include <iostream>
#include <fstream>

namespace orderbook {

struct LatencyStats {
    double min_ns;
    double max_ns;
    double mean_ns;
    double median_ns;
    double p95_ns;
    double p99_ns;
    double p999_ns;
    double stddev_ns;
    size_t sample_count;
    double throughput_ops; // Operations per second
};

class Benchmark {
public:
    Benchmark() : gen_(std::random_device{}()) {}
    
    // Measure order submission latency
    LatencyStats benchmark_order_submission(OrderBook& book, size_t num_orders, 
                                            double price_base = 100.0, 
                                            double price_spread = 0.1) {
        std::vector<int64_t> latencies;
        latencies.reserve(num_orders);
        
        std::uniform_real_distribution<> price_dist(price_base - price_spread, 
                                                     price_base + price_spread);
        std::uniform_int_distribution<> qty_dist(1, 100);
        std::uniform_int_distribution<> side_dist(0, 1);
        
        auto start_total = std::chrono::high_resolution_clock::now();
        
        for (size_t i = 0; i < num_orders; ++i) {
            Order order;
            order.trader_id = "benchmark";
            order.symbol = book.symbol();
            order.side = static_cast<Side>(side_dist(gen_));
            order.type = OrderType::LIMIT;
            order.price = to_price(price_dist(gen_));
            order.quantity = qty_dist(gen_);
            
            auto start = std::chrono::high_resolution_clock::now();
            book.submit_order(std::move(order));
            auto end = std::chrono::high_resolution_clock::now();
            
            latencies.push_back(
                std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count()
            );
        }
        
        auto end_total = std::chrono::high_resolution_clock::now();
        double total_seconds = std::chrono::duration<double>(end_total - start_total).count();
        
        return calculate_stats(latencies, num_orders / total_seconds);
    }
    
    // Measure order cancellation latency
    LatencyStats benchmark_cancellation(OrderBook& book, size_t num_orders) {
        // First, add orders to the book
        std::vector<OrderId> order_ids;
        order_ids.reserve(num_orders);
        
        std::uniform_int_distribution<> qty_dist(1, 100);
        
        for (size_t i = 0; i < num_orders; ++i) {
            Order order;
            order.trader_id = "benchmark";
            order.symbol = book.symbol();
            order.side = (i % 2 == 0) ? Side::BUY : Side::SELL;
            order.type = OrderType::LIMIT;
            // Spread prices far apart so orders don't match
            order.price = (i % 2 == 0) ? to_price(90.0 + i * 0.001) : to_price(110.0 + i * 0.001);
            order.quantity = qty_dist(gen_);
            
            auto result = book.submit_order(std::move(order));
            if (result.status != OrderStatus::FILLED) {
                order_ids.push_back(result.order_id);
            }
        }
        
        // Shuffle order IDs for random cancellation pattern
        std::shuffle(order_ids.begin(), order_ids.end(), gen_);
        
        std::vector<int64_t> latencies;
        latencies.reserve(order_ids.size());
        
        auto start_total = std::chrono::high_resolution_clock::now();
        
        for (OrderId id : order_ids) {
            auto start = std::chrono::high_resolution_clock::now();
            book.cancel_order(id);
            auto end = std::chrono::high_resolution_clock::now();
            
            latencies.push_back(
                std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count()
            );
        }
        
        auto end_total = std::chrono::high_resolution_clock::now();
        double total_seconds = std::chrono::duration<double>(end_total - start_total).count();
        
        return calculate_stats(latencies, order_ids.size() / total_seconds);
    }
    
    // Measure matching engine latency (orders that cross the spread)
    LatencyStats benchmark_matching(OrderBook& book, size_t num_matches) {
        // Seed the book with some orders
        for (int i = 0; i < 100; ++i) {
            Order bid;
            bid.trader_id = "mm";
            bid.symbol = book.symbol();
            bid.side = Side::BUY;
            bid.type = OrderType::LIMIT;
            bid.price = to_price(99.0 + i * 0.01);
            bid.quantity = 100;
            book.submit_order(std::move(bid));
            
            Order ask;
            ask.trader_id = "mm";
            ask.symbol = book.symbol();
            ask.side = Side::SELL;
            ask.type = OrderType::LIMIT;
            ask.price = to_price(101.0 + i * 0.01);
            ask.quantity = 100;
            book.submit_order(std::move(ask));
        }
        
        std::vector<int64_t> latencies;
        latencies.reserve(num_matches);
        
        auto start_total = std::chrono::high_resolution_clock::now();
        
        for (size_t i = 0; i < num_matches; ++i) {
            // Alternate between aggressive buys and sells
            Order order;
            order.trader_id = "taker";
            order.symbol = book.symbol();
            order.side = (i % 2 == 0) ? Side::BUY : Side::SELL;
            order.type = OrderType::MARKET;
            order.quantity = 1;
            
            auto start = std::chrono::high_resolution_clock::now();
            book.submit_order(std::move(order));
            auto end = std::chrono::high_resolution_clock::now();
            
            latencies.push_back(
                std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count()
            );
            
            // Replenish liquidity
            Order replenish;
            replenish.trader_id = "mm";
            replenish.symbol = book.symbol();
            replenish.side = (i % 2 == 0) ? Side::SELL : Side::BUY;
            replenish.type = OrderType::LIMIT;
            replenish.price = (i % 2 == 0) ? to_price(101.0) : to_price(99.0);
            replenish.quantity = 1;
            book.submit_order(std::move(replenish));
        }
        
        auto end_total = std::chrono::high_resolution_clock::now();
        double total_seconds = std::chrono::duration<double>(end_total - start_total).count();
        
        return calculate_stats(latencies, num_matches / total_seconds);
    }
    
    // Full benchmark suite
    void run_full_benchmark(size_t num_operations = 100000) {
        std::cout << "========================================\n";
        std::cout << "  Low Latency OrderBook Benchmark\n";
        std::cout << "========================================\n\n";
        
        std::cout << "Running " << num_operations << " operations per test...\n\n";
        
        // Warm up
        {
            OrderBook warmup("WARMUP");
            benchmark_order_submission(warmup, 10000);
        }
        
        // Order submission benchmark
        {
            OrderBook book("BENCH");
            std::cout << "1. Order Submission (no matching)\n";
            std::cout << "   Orders spread across price levels\n";
            auto stats = benchmark_order_submission(book, num_operations);
            print_stats(stats);
        }
        
        // Cancellation benchmark
        {
            OrderBook book("BENCH");
            std::cout << "\n2. Order Cancellation\n";
            std::cout << "   Random order cancellation pattern\n";
            auto stats = benchmark_cancellation(book, num_operations);
            print_stats(stats);
        }
        
        // Matching benchmark
        {
            OrderBook book("BENCH");
            std::cout << "\n3. Order Matching\n";
            std::cout << "   Market orders crossing the spread\n";
            auto stats = benchmark_matching(book, num_operations / 10);
            print_stats(stats);
        }
        
        std::cout << "\n========================================\n";
    }
    
    void export_latencies_csv(const std::vector<int64_t>& latencies, const std::string& filename) {
        std::ofstream file(filename);
        file << "latency_ns\n";
        for (auto lat : latencies) {
            file << lat << "\n";
        }
    }
    
private:
    std::mt19937 gen_;
    
    LatencyStats calculate_stats(std::vector<int64_t>& latencies, double throughput) {
        LatencyStats stats{};
        
        if (latencies.empty()) return stats;
        
        std::sort(latencies.begin(), latencies.end());
        
        stats.sample_count = latencies.size();
        stats.min_ns = latencies.front();
        stats.max_ns = latencies.back();
        
        double sum = std::accumulate(latencies.begin(), latencies.end(), 0.0);
        stats.mean_ns = sum / latencies.size();
        
        size_t mid = latencies.size() / 2;
        stats.median_ns = (latencies.size() % 2 == 0) 
            ? (latencies[mid - 1] + latencies[mid]) / 2.0
            : latencies[mid];
        
        stats.p95_ns = latencies[static_cast<size_t>(latencies.size() * 0.95)];
        stats.p99_ns = latencies[static_cast<size_t>(latencies.size() * 0.99)];
        stats.p999_ns = latencies[static_cast<size_t>(latencies.size() * 0.999)];
        
        double sq_sum = 0;
        for (auto lat : latencies) {
            sq_sum += (lat - stats.mean_ns) * (lat - stats.mean_ns);
        }
        stats.stddev_ns = std::sqrt(sq_sum / latencies.size());
        
        stats.throughput_ops = throughput;
        
        return stats;
    }
    
    void print_stats(const LatencyStats& stats) {
        std::cout << std::fixed << std::setprecision(2);
        std::cout << "   Samples:     " << stats.sample_count << "\n";
        std::cout << "   Throughput:  " << std::setprecision(0) << stats.throughput_ops << " ops/sec\n";
        std::cout << std::setprecision(2);
        std::cout << "   Min:         " << stats.min_ns / 1000.0 << " μs\n";
        std::cout << "   Max:         " << stats.max_ns / 1000.0 << " μs\n";
        std::cout << "   Mean:        " << stats.mean_ns / 1000.0 << " μs\n";
        std::cout << "   Median:      " << stats.median_ns / 1000.0 << " μs\n";
        std::cout << "   P95:         " << stats.p95_ns / 1000.0 << " μs\n";
        std::cout << "   P99:         " << stats.p99_ns / 1000.0 << " μs\n";
        std::cout << "   P99.9:       " << stats.p999_ns / 1000.0 << " μs\n";
        std::cout << "   Stddev:      " << stats.stddev_ns / 1000.0 << " μs\n";
    }
};

} // namespace orderbook
