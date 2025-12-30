/**
 * Example Trading Bot for Quant Competition
 * 
 * This is a simple example showing how to connect to the orderbook
 * and submit/cancel orders. Use this as a starting point for your
 * own trading strategy.
 */

#include "client.hpp"
#include <iostream>
#include <thread>
#include <chrono>
#include <atomic>
#include <csignal>

using namespace orderbook;

std::atomic<bool> g_running{true};

void signal_handler(int) {
    g_running = false;
}

int main(int argc, char* argv[]) {
    // Parse arguments
    std::string host = "127.0.0.1";
    uint16_t port = 9000;
    std::string trader_id = "trader1";
    std::string password = "password1";
    
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--host" && i + 1 < argc) host = argv[++i];
        else if (arg == "--port" && i + 1 < argc) port = std::stoi(argv[++i]);
        else if (arg == "--trader" && i + 1 < argc) trader_id = argv[++i];
        else if (arg == "--password" && i + 1 < argc) password = argv[++i];
    }
    
    std::signal(SIGINT, signal_handler);
    
    TradingClient client;
    
    // Set up callbacks
    ClientCallbacks callbacks;
    
    callbacks.on_login = [](bool success, const std::string& msg) {
        std::cout << "[LOGIN] " << (success ? "Success" : "Failed") << ": " << msg << std::endl;
    };
    
    callbacks.on_order_ack = [](OrderId id, OrderStatus status, const std::string& msg) {
        std::cout << "[ORDER] ID=" << id << " Status=" << static_cast<int>(status) 
                  << " " << msg << std::endl;
    };
    
    callbacks.on_execution = [](const protocol::ExecutionReport& exec) {
        std::cout << "[TRADE] Order=" << exec.order_id 
                  << " Price=" << to_double(exec.price)
                  << " Qty=" << exec.quantity << std::endl;
    };
    
    callbacks.on_market_data = [](const std::string& symbol, const MarketDepth& depth) {
        if (!depth.bids.empty() && !depth.asks.empty()) {
            std::cout << "[MD] " << symbol 
                      << " Bid=" << to_double(depth.bids[0].price) << "x" << depth.bids[0].total_quantity
                      << " Ask=" << to_double(depth.asks[0].price) << "x" << depth.asks[0].total_quantity
                      << std::endl;
        }
    };
    
    callbacks.on_disconnect = []() {
        std::cout << "[DISCONNECTED]" << std::endl;
        g_running = false;
    };
    
    client.set_callbacks(callbacks);
    
    // Connect
    std::cout << "Connecting to " << host << ":" << port << "..." << std::endl;
    if (!client.connect(host, port)) {
        std::cerr << "Failed to connect" << std::endl;
        return 1;
    }
    
    // Login
    std::cout << "Logging in as " << trader_id << "..." << std::endl;
    if (!client.login(trader_id, password)) {
        std::cerr << "Failed to send login" << std::endl;
        return 1;
    }
    
    // Wait for login response
    std::this_thread::sleep_for(std::chrono::seconds(1));
    
    if (!client.is_authenticated()) {
        std::cerr << "Authentication failed" << std::endl;
        return 1;
    }
    
    std::cout << "\n=== Example Bot Running ===\n";
    std::cout << "This bot will periodically submit random orders.\n";
    std::cout << "Press Ctrl+C to stop.\n\n";
    
    // Simple trading loop
    std::string symbol = "AAPL";
    int order_count = 0;
    
    while (g_running && client.is_connected()) {
        // Submit a random order every second
        Price price = to_price(150.0 + (rand() % 100 - 50) * 0.01);
        Quantity qty = (rand() % 10) + 1;
        Side side = (rand() % 2 == 0) ? Side::BUY : Side::SELL;
        
        if (side == Side::BUY) {
            client.buy(symbol, price, qty);
        } else {
            client.sell(symbol, price, qty);
        }
        
        ++order_count;
        
        if (order_count % 10 == 0) {
            std::cout << "Submitted " << order_count << " orders" << std::endl;
        }
        
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    
    std::cout << "\nBot stopped. Total orders: " << order_count << std::endl;
    
    client.disconnect();
    return 0;
}
