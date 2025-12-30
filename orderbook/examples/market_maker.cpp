/**
 * Market Maker Bot Example
 * 
 * A more sophisticated example that maintains two-sided quotes
 * around a fair value, managing inventory risk.
 */

#include "client.hpp"
#include <iostream>
#include <thread>
#include <chrono>
#include <atomic>
#include <csignal>
#include <unordered_map>
#include <cmath>
#include <mutex>
#include <iomanip>

using namespace orderbook;

std::atomic<bool> g_running{true};

void signal_handler(int) {
    g_running = false;
}

class MarketMaker {
public:
    MarketMaker(TradingClient& client, const std::string& symbol)
        : client_(client)
        , symbol_(symbol)
        , fair_value_(to_price(100.0))  // Starting fair value
        , spread_width_(to_price(0.10))  // 10 cent spread
        , quote_size_(100)
        , max_position_(1000)
        , position_(0)
    {}
    
    void on_market_data(const MarketDepth& depth) {
        std::lock_guard<std::mutex> lock(mutex_);
        
        if (!depth.bids.empty() && !depth.asks.empty()) {
            // Update fair value as mid price
            Price mid = (depth.bids[0].price + depth.asks[0].price) / 2;
            fair_value_ = mid;
        }
    }
    
    void on_execution(const protocol::ExecutionReport& exec) {
        std::lock_guard<std::mutex> lock(mutex_);
        
        // Update position
        int64_t signed_qty = exec.quantity;
        if (static_cast<Side>(exec.side) == Side::SELL) {
            signed_qty = -signed_qty;
        }
        position_ += signed_qty;
        
        // Track PnL
        double trade_value = to_double(exec.price) * exec.quantity;
        if (static_cast<Side>(exec.side) == Side::BUY) {
            realized_pnl_ -= trade_value;
        } else {
            realized_pnl_ += trade_value;
        }
        
        std::cout << "[MM] Position: " << position_ 
                  << " PnL: $" << std::fixed << std::setprecision(2) << realized_pnl_
                  << std::endl;
    }
    
    void update_quotes() {
        std::lock_guard<std::mutex> lock(mutex_);
        
        // Cancel existing orders
        for (OrderId id : active_orders_) {
            client_.cancel(symbol_, id);
        }
        active_orders_.clear();
        
        // Calculate skew based on position
        // If we're long, lower our bid and raise our ask to encourage sells
        Price position_skew = static_cast<Price>(position_ * 10); // 0.001 per share
        
        // Calculate quote prices
        Price bid_price = fair_value_ - spread_width_ / 2 - position_skew;
        Price ask_price = fair_value_ + spread_width_ / 2 - position_skew;
        
        // Adjust size based on position (reduce size on the side we're exposed to)
        Quantity bid_size = quote_size_;
        Quantity ask_size = quote_size_;
        
        if (position_ > 0) {
            bid_size = std::max(Quantity(10), quote_size_ - std::abs(position_) / 10);
        } else if (position_ < 0) {
            ask_size = std::max(Quantity(10), quote_size_ - std::abs(position_) / 10);
        }
        
        // Don't quote if we'd exceed max position
        if (position_ + bid_size <= max_position_) {
            auto id = client_.buy(symbol_, bid_price, bid_size);
            if (id) active_orders_.push_back(id);
        }
        
        if (position_ - ask_size >= -max_position_) {
            auto id = client_.sell(symbol_, ask_price, ask_size);
            if (id) active_orders_.push_back(id);
        }
        
        std::cout << "[MM] Quotes: " 
                  << to_double(bid_price) << " x " << bid_size << " | "
                  << to_double(ask_price) << " x " << ask_size
                  << " (pos: " << position_ << ")"
                  << std::endl;
    }
    
    double get_pnl() const {
        std::lock_guard<std::mutex> lock(mutex_);
        // Realized + mark-to-market of position
        return realized_pnl_ + position_ * to_double(fair_value_);
    }
    
private:
    TradingClient& client_;
    std::string symbol_;
    
    Price fair_value_;
    Price spread_width_;
    Quantity quote_size_;
    int64_t max_position_;
    
    int64_t position_;
    double realized_pnl_ = 0.0;
    
    std::vector<OrderId> active_orders_;
    mutable std::mutex mutex_;
};

int main(int argc, char* argv[]) {
    std::string host = "127.0.0.1";
    uint16_t port = 9000;
    std::string trader_id = "mm1";
    std::string password = "market_maker";
    std::string symbol = "AAPL";
    
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--host" && i + 1 < argc) host = argv[++i];
        else if (arg == "--port" && i + 1 < argc) port = std::stoi(argv[++i]);
        else if (arg == "--trader" && i + 1 < argc) trader_id = argv[++i];
        else if (arg == "--password" && i + 1 < argc) password = argv[++i];
        else if (arg == "--symbol" && i + 1 < argc) symbol = argv[++i];
    }
    
    std::signal(SIGINT, signal_handler);
    
    TradingClient client;
    MarketMaker mm(client, symbol);
    
    ClientCallbacks callbacks;
    
    callbacks.on_login = [](bool success, const std::string& msg) {
        std::cout << "[LOGIN] " << (success ? "Success" : "Failed") << ": " << msg << std::endl;
    };
    
    callbacks.on_execution = [&mm](const protocol::ExecutionReport& exec) {
        mm.on_execution(exec);
    };
    
    callbacks.on_market_data = [&mm, &symbol](const std::string& sym, const MarketDepth& depth) {
        if (sym == symbol) {
            mm.on_market_data(depth);
        }
    };
    
    callbacks.on_disconnect = []() {
        std::cout << "[DISCONNECTED]" << std::endl;
        g_running = false;
    };
    
    client.set_callbacks(callbacks);
    
    std::cout << "Market Maker Bot\n";
    std::cout << "================\n";
    std::cout << "Connecting to " << host << ":" << port << "...\n";
    
    if (!client.connect(host, port)) {
        std::cerr << "Failed to connect" << std::endl;
        return 1;
    }
    
    if (!client.login(trader_id, password)) {
        std::cerr << "Failed to send login" << std::endl;
        return 1;
    }
    
    std::this_thread::sleep_for(std::chrono::seconds(1));
    
    if (!client.is_authenticated()) {
        std::cerr << "Authentication failed" << std::endl;
        return 1;
    }
    
    std::cout << "\nMarket making on " << symbol << "\n";
    std::cout << "Press Ctrl+C to stop.\n\n";
    
    // Main loop - update quotes every 100ms
    while (g_running && client.is_connected()) {
        mm.update_quotes();
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    
    std::cout << "\nFinal PnL: $" << std::fixed << std::setprecision(2) 
              << mm.get_pnl() << std::endl;
    
    client.disconnect();
    return 0;
}
