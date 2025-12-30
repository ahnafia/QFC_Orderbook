#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <map>
#include <list>
#include <vector>
#include <chrono>
#include <functional>
#include <memory>
#include <atomic>
#include <optional>

namespace orderbook {

// Type aliases for clarity and potential future optimization
using OrderId = uint64_t;
using Price = int64_t;      // Price in cents/ticks to avoid floating point
using Quantity = uint64_t;
using Timestamp = uint64_t; // Nanoseconds since epoch

// Price constants (using fixed-point: 1 unit = 0.0001)
constexpr int64_t PRICE_MULTIPLIER = 10000;

inline Price to_price(double p) { return static_cast<Price>(p * PRICE_MULTIPLIER); }
inline double to_double(Price p) { return static_cast<double>(p) / PRICE_MULTIPLIER; }

enum class Side : uint8_t {
    BUY = 0,
    SELL = 1
};

enum class OrderType : uint8_t {
    LIMIT = 0,
    MARKET = 1,
    IOC = 2,      // Immediate or Cancel
    FOK = 3,      // Fill or Kill
    GTC = 4       // Good Till Cancel
};

enum class OrderStatus : uint8_t {
    NEW = 0,
    PARTIALLY_FILLED = 1,
    FILLED = 2,
    CANCELLED = 3,
    REJECTED = 4
};

struct Order {
    OrderId id;
    std::string symbol;
    std::string trader_id;
    Side side;
    OrderType type;
    Price price;
    Quantity quantity;
    Quantity filled_quantity;
    Timestamp timestamp;
    OrderStatus status;
    
    Quantity remaining() const { return quantity - filled_quantity; }
    bool is_active() const { 
        return status == OrderStatus::NEW || status == OrderStatus::PARTIALLY_FILLED; 
    }
};

struct Trade {
    uint64_t trade_id;
    OrderId maker_order_id;
    OrderId taker_order_id;
    std::string maker_trader_id;
    std::string taker_trader_id;
    std::string symbol;
    Side taker_side;
    Price price;
    Quantity quantity;
    Timestamp timestamp;
};

struct OrderResult {
    OrderId order_id;
    OrderStatus status;
    Quantity filled_quantity;
    Price avg_fill_price;
    std::vector<Trade> trades;
    std::string message;
};

struct PriceLevel {
    Price price;
    Quantity total_quantity;
    size_t order_count;
};

struct MarketDepth {
    std::string symbol;
    std::vector<PriceLevel> bids;
    std::vector<PriceLevel> asks;
    Timestamp timestamp;
};

// Callback types for event notifications
using OrderCallback = std::function<void(const Order&)>;
using TradeCallback = std::function<void(const Trade&)>;
using MarketDataCallback = std::function<void(const MarketDepth&)>;

// Forward declaration
class OrderBook;

// Price level node optimized for cache locality
struct PriceLevelNode {
    Price price;
    std::list<Order*> orders;  // FIFO queue at this price level
    Quantity total_quantity = 0;
    
    void add_order(Order* order) {
        orders.push_back(order);
        total_quantity += order->remaining();
    }
    
    void remove_order(Order* order, std::list<Order*>::iterator it) {
        total_quantity -= order->remaining();
        orders.erase(it);
    }
    
    bool empty() const { return orders.empty(); }
};

// Main OrderBook class - price-time priority matching engine
class OrderBook {
public:
    explicit OrderBook(const std::string& symbol);
    ~OrderBook() = default;
    
    // Non-copyable, movable
    OrderBook(const OrderBook&) = delete;
    OrderBook& operator=(const OrderBook&) = delete;
    OrderBook(OrderBook&&) = default;
    OrderBook& operator=(OrderBook&&) = default;
    
    // Core operations
    OrderResult submit_order(Order order);
    bool cancel_order(OrderId order_id);
    bool modify_order(OrderId order_id, Quantity new_quantity, std::optional<Price> new_price = std::nullopt);
    
    // Market data
    std::optional<Price> best_bid() const;
    std::optional<Price> best_ask() const;
    std::optional<Price> spread() const;
    std::optional<Price> mid_price() const;
    
    MarketDepth get_depth(size_t levels = 10) const;
    std::optional<Order> get_order(OrderId order_id) const;
    
    // Volume queries
    Quantity bid_volume_at(Price price) const;
    Quantity ask_volume_at(Price price) const;
    Quantity total_bid_volume() const;
    Quantity total_ask_volume() const;
    
    // Statistics
    const std::string& symbol() const { return symbol_; }
    size_t order_count() const { return orders_.size(); }
    uint64_t trade_count() const { return trade_counter_; }
    Timestamp last_trade_time() const { return last_trade_time_; }
    
    // Event callbacks
    void set_trade_callback(TradeCallback cb) { trade_callback_ = std::move(cb); }
    void set_order_callback(OrderCallback cb) { order_callback_ = std::move(cb); }
    
    // Clear all orders
    void clear();
    
private:
    std::string symbol_;
    
    // Bid side: descending price order (highest first)
    std::map<Price, PriceLevelNode, std::greater<Price>> bids_;
    
    // Ask side: ascending price order (lowest first)
    std::map<Price, PriceLevelNode, std::less<Price>> asks_;
    
    // Order lookup by ID
    std::unordered_map<OrderId, std::unique_ptr<Order>> orders_;
    
    // Iterator lookup for O(1) cancellation
    struct OrderLocation {
        Side side;
        Price price;
        std::list<Order*>::iterator list_iter;
    };
    std::unordered_map<OrderId, OrderLocation> order_locations_;
    
    // Counters
    std::atomic<uint64_t> order_id_counter_{1};
    std::atomic<uint64_t> trade_counter_{0};
    Timestamp last_trade_time_{0};
    
    // Callbacks
    TradeCallback trade_callback_;
    OrderCallback order_callback_;
    
    // Internal methods
    OrderResult match_order(Order* order);
    void add_to_book(Order* order);
    void remove_from_book(OrderId order_id);
    Trade create_trade(Order* maker, Order* taker, Quantity qty);
    
    static Timestamp now() {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::high_resolution_clock::now().time_since_epoch()
        ).count();
    }
    
    template<typename BookSide>
    OrderResult match_against(Order* order, BookSide& opposite_side);
};

// Multi-symbol exchange
class Exchange {
public:
    Exchange() = default;
    
    // Symbol management
    void add_symbol(const std::string& symbol);
    void remove_symbol(const std::string& symbol);
    bool has_symbol(const std::string& symbol) const;
    std::vector<std::string> symbols() const;
    
    // Order routing
    OrderResult submit_order(Order order);
    bool cancel_order(const std::string& symbol, OrderId order_id);
    
    // Market data
    std::optional<MarketDepth> get_depth(const std::string& symbol, size_t levels = 10) const;
    
    // Access individual books
    OrderBook* get_book(const std::string& symbol);
    const OrderBook* get_book(const std::string& symbol) const;
    
    // Statistics
    size_t total_orders() const;
    uint64_t total_trades() const;
    
private:
    std::unordered_map<std::string, std::unique_ptr<OrderBook>> books_;
};

} // namespace orderbook
