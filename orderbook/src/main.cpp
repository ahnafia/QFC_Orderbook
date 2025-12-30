#include "orderbook.hpp"
#include "server.hpp"
#include "benchmark.hpp"
#include <iostream>
#include <csignal>
#include <thread>
#include <atomic>
#include <fstream>
#include <sstream>

using namespace orderbook;

std::atomic<bool> g_running{true};

void signal_handler(int) {
    g_running = false;
}

void print_usage(const char* program) {
    std::cout << "Usage: " << program << " [options]\n\n"
              << "Options:\n"
              << "  --port <port>       Server port (default: 9000)\n"
              << "  --symbols <list>    Comma-separated symbols (default: AAPL,GOOGL,MSFT,AMZN)\n"
              << "  --traders <file>    Trader credentials file (format: trader_id,password per line)\n"
              << "  --benchmark         Run benchmark mode instead of server\n"
              << "  --help              Show this help\n";
}

void print_leaderboard(TradingServer& server) {
    auto leaderboard = server.get_leaderboard();
    
    std::cout << "\n========================================\n";
    std::cout << "           COMPETITION LEADERBOARD\n";
    std::cout << "========================================\n";
    std::cout << std::left << std::setw(20) << "Trader" 
              << std::right << std::setw(15) << "PnL" << "\n";
    std::cout << "----------------------------------------\n";
    
    int rank = 1;
    for (const auto& entry : leaderboard) {
        std::cout << std::left << std::setw(3) << rank++ << ". "
                  << std::setw(17) << entry.trader_id
                  << std::right << std::setw(15) << std::fixed << std::setprecision(2) 
                  << entry.total_pnl << "\n";
    }
    std::cout << "========================================\n\n";
}

bool load_traders(const std::string& filename, TradingServer& server) {
    std::ifstream file(filename);
    if (!file.is_open()) {
        std::cerr << "Failed to open traders file: " << filename << std::endl;
        return false;
    }
    
    std::string line;
    int count = 0;
    while (std::getline(file, line)) {
        if (line.empty() || line[0] == '#') continue;
        
        auto comma = line.find(',');
        if (comma == std::string::npos) continue;
        
        std::string trader_id = line.substr(0, comma);
        std::string password = line.substr(comma + 1);
        
        server.register_trader(trader_id, password);
        ++count;
    }
    
    std::cout << "Loaded " << count << " traders from " << filename << std::endl;
    return true;
}

int main(int argc, char* argv[]) {
    // Parse command line arguments
    uint16_t port = 9000;
    std::string symbols_str = "AAPL,GOOGL,MSFT,AMZN";
    std::string traders_file;
    bool benchmark_mode = false;
    
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        
        if (arg == "--help") {
            print_usage(argv[0]);
            return 0;
        } else if (arg == "--port" && i + 1 < argc) {
            port = std::stoi(argv[++i]);
        } else if (arg == "--symbols" && i + 1 < argc) {
            symbols_str = argv[++i];
        } else if (arg == "--traders" && i + 1 < argc) {
            traders_file = argv[++i];
        } else if (arg == "--benchmark") {
            benchmark_mode = true;
        }
    }
    
    // Benchmark mode
    if (benchmark_mode) {
        std::cout << "Running in benchmark mode...\n\n";
        Benchmark bench;
        bench.run_full_benchmark(100000);
        return 0;
    }
    
    // Parse symbols
    std::vector<std::string> symbols;
    std::stringstream ss(symbols_str);
    std::string symbol;
    while (std::getline(ss, symbol, ',')) {
        if (!symbol.empty()) {
            symbols.push_back(symbol);
        }
    }
    
    // Create exchange
    Exchange exchange;
    for (const auto& sym : symbols) {
        exchange.add_symbol(sym);
        std::cout << "Added symbol: " << sym << std::endl;
    }
    
    // Create server
    TradingServer server(port, exchange);
    
    // Load traders or add defaults
    if (!traders_file.empty()) {
        if (!load_traders(traders_file, server)) {
            return 1;
        }
    } else {
        // Default traders for testing
        server.register_trader("trader1", "password1");
        server.register_trader("trader2", "password2");
        server.register_trader("trader3", "password3");
        server.register_trader("mm1", "market_maker");
        std::cout << "Added default traders: trader1, trader2, trader3, mm1\n";
    }
    
    // Set up callbacks
    server.set_connection_callback([](const std::string& trader_id, bool connected) {
        std::cout << "[EVENT] Trader " << trader_id 
                  << (connected ? " connected" : " disconnected") << std::endl;
    });
    
    // Set up signal handler
    std::signal(SIGINT, signal_handler);
    std::signal(SIGTERM, signal_handler);
    
    // Start server
    if (!server.start()) {
        std::cerr << "Failed to start server" << std::endl;
        return 1;
    }
    
    std::cout << "\nQuant Trading Competition Server Started\n";
    std::cout << "========================================\n";
    std::cout << "Port: " << port << "\n";
    std::cout << "Symbols: " << symbols_str << "\n";
    std::cout << "\nPress Ctrl+C to stop and show leaderboard...\n\n";
    
    // Main loop - periodically print status
    auto last_status = std::chrono::steady_clock::now();
    while (g_running) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        
        auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration_cast<std::chrono::seconds>(now - last_status).count() >= 30) {
            last_status = now;
            
            std::cout << "\n--- Server Status ---\n";
            std::cout << "Total orders: " << exchange.total_orders() << "\n";
            std::cout << "Total trades: " << exchange.total_trades() << "\n";
            
            for (const auto& sym : symbols) {
                auto* book = exchange.get_book(sym);
                if (book) {
                    auto bid = book->best_bid();
                    auto ask = book->best_ask();
                    std::cout << sym << ": ";
                    if (bid) std::cout << "Bid=" << to_double(*bid);
                    if (bid && ask) std::cout << " / ";
                    if (ask) std::cout << "Ask=" << to_double(*ask);
                    std::cout << " (Orders: " << book->order_count() << ")\n";
                }
            }
        }
    }
    
    // Show final leaderboard
    print_leaderboard(server);
    
    // Stop server
    server.stop();
    std::cout << "Server stopped.\n";
    
    return 0;
}
