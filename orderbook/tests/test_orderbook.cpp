#include "orderbook.hpp"
#include <cassert>
#include <iostream>
#include <vector>

using namespace orderbook;

// Simple test framework
#define TEST(name) void test_##name()
#define RUN_TEST(name) do { \
    std::cout << "Running " #name "... "; \
    test_##name(); \
    std::cout << "PASSED" << std::endl; \
} while(0)

#define ASSERT_EQ(a, b) assert((a) == (b))
#define ASSERT_TRUE(x) assert(x)
#define ASSERT_FALSE(x) assert(!(x))
#define ASSERT_NE(a, b) assert((a) != (b))

// ============================================================================
// OrderBook Tests
// ============================================================================

TEST(create_orderbook) {
    OrderBook book("TEST");
    ASSERT_EQ(book.symbol(), "TEST");
    ASSERT_EQ(book.order_count(), 0);
    ASSERT_FALSE(book.best_bid().has_value());
    ASSERT_FALSE(book.best_ask().has_value());
}

TEST(submit_limit_bid) {
    OrderBook book("TEST");
    
    Order order;
    order.trader_id = "trader1";
    order.side = Side::BUY;
    order.type = OrderType::LIMIT;
    order.price = to_price(100.0);
    order.quantity = 10;
    
    auto result = book.submit_order(std::move(order));
    
    ASSERT_NE(result.order_id, 0);
    ASSERT_EQ(result.status, OrderStatus::NEW);
    ASSERT_EQ(result.filled_quantity, 0);
    ASSERT_TRUE(book.best_bid().has_value());
    ASSERT_EQ(*book.best_bid(), to_price(100.0));
    ASSERT_EQ(book.order_count(), 1);
}

TEST(submit_limit_ask) {
    OrderBook book("TEST");
    
    Order order;
    order.trader_id = "trader1";
    order.side = Side::SELL;
    order.type = OrderType::LIMIT;
    order.price = to_price(101.0);
    order.quantity = 10;
    
    auto result = book.submit_order(std::move(order));
    
    ASSERT_NE(result.order_id, 0);
    ASSERT_EQ(result.status, OrderStatus::NEW);
    ASSERT_TRUE(book.best_ask().has_value());
    ASSERT_EQ(*book.best_ask(), to_price(101.0));
}

TEST(price_time_priority) {
    OrderBook book("TEST");
    
    // Add first order at 100
    Order order1;
    order1.trader_id = "trader1";
    order1.side = Side::BUY;
    order1.type = OrderType::LIMIT;
    order1.price = to_price(100.0);
    order1.quantity = 10;
    auto r1 = book.submit_order(std::move(order1));
    
    // Add second order at 100 (lower priority)
    Order order2;
    order2.trader_id = "trader2";
    order2.side = Side::BUY;
    order2.type = OrderType::LIMIT;
    order2.price = to_price(100.0);
    order2.quantity = 10;
    auto r2 = book.submit_order(std::move(order2));
    
    // Add third order at 101 (higher priority due to better price)
    Order order3;
    order3.trader_id = "trader3";
    order3.side = Side::BUY;
    order3.type = OrderType::LIMIT;
    order3.price = to_price(101.0);
    order3.quantity = 5;
    auto r3 = book.submit_order(std::move(order3));
    
    ASSERT_EQ(*book.best_bid(), to_price(101.0));
    ASSERT_EQ(book.bid_volume_at(to_price(100.0)), 20);
    ASSERT_EQ(book.bid_volume_at(to_price(101.0)), 5);
}

TEST(matching_full_fill) {
    OrderBook book("TEST");
    
    // Resting bid
    Order bid;
    bid.trader_id = "maker";
    bid.side = Side::BUY;
    bid.type = OrderType::LIMIT;
    bid.price = to_price(100.0);
    bid.quantity = 10;
    book.submit_order(std::move(bid));
    
    // Crossing ask
    Order ask;
    ask.trader_id = "taker";
    ask.side = Side::SELL;
    ask.type = OrderType::LIMIT;
    ask.price = to_price(100.0);
    ask.quantity = 10;
    auto result = book.submit_order(std::move(ask));
    
    ASSERT_EQ(result.status, OrderStatus::FILLED);
    ASSERT_EQ(result.filled_quantity, 10);
    ASSERT_EQ(result.trades.size(), 1);
    ASSERT_EQ(result.trades[0].quantity, 10);
    ASSERT_EQ(result.trades[0].price, to_price(100.0));
    ASSERT_EQ(book.order_count(), 0);
}

TEST(matching_partial_fill) {
    OrderBook book("TEST");
    
    // Resting bid
    Order bid;
    bid.trader_id = "maker";
    bid.side = Side::BUY;
    bid.type = OrderType::LIMIT;
    bid.price = to_price(100.0);
    bid.quantity = 10;
    book.submit_order(std::move(bid));
    
    // Smaller crossing ask
    Order ask;
    ask.trader_id = "taker";
    ask.side = Side::SELL;
    ask.type = OrderType::LIMIT;
    ask.price = to_price(100.0);
    ask.quantity = 5;
    auto result = book.submit_order(std::move(ask));
    
    ASSERT_EQ(result.status, OrderStatus::FILLED);
    ASSERT_EQ(result.filled_quantity, 5);
    ASSERT_EQ(book.order_count(), 1); // Remaining bid
    ASSERT_EQ(book.bid_volume_at(to_price(100.0)), 5);
}

TEST(matching_multiple_levels) {
    OrderBook book("TEST");
    
    // Multiple bids at different prices
    for (int i = 0; i < 3; ++i) {
        Order bid;
        bid.trader_id = "maker" + std::to_string(i);
        bid.side = Side::BUY;
        bid.type = OrderType::LIMIT;
        bid.price = to_price(100.0 - i);
        bid.quantity = 10;
        book.submit_order(std::move(bid));
    }
    
    // Large crossing ask
    Order ask;
    ask.trader_id = "taker";
    ask.side = Side::SELL;
    ask.type = OrderType::LIMIT;
    ask.price = to_price(98.0);
    ask.quantity = 25;
    auto result = book.submit_order(std::move(ask));
    
    ASSERT_EQ(result.filled_quantity, 25);
    ASSERT_EQ(result.trades.size(), 3);
    ASSERT_EQ(book.bid_volume_at(to_price(98.0)), 5); // 5 remaining
}

TEST(market_order) {
    OrderBook book("TEST");
    
    // Add liquidity
    Order bid;
    bid.trader_id = "maker";
    bid.side = Side::BUY;
    bid.type = OrderType::LIMIT;
    bid.price = to_price(100.0);
    bid.quantity = 10;
    book.submit_order(std::move(bid));
    
    // Market sell
    Order market;
    market.trader_id = "taker";
    market.side = Side::SELL;
    market.type = OrderType::MARKET;
    market.quantity = 5;
    auto result = book.submit_order(std::move(market));
    
    ASSERT_EQ(result.status, OrderStatus::FILLED);
    ASSERT_EQ(result.filled_quantity, 5);
}

TEST(ioc_order) {
    OrderBook book("TEST");
    
    // Add some liquidity
    Order bid;
    bid.trader_id = "maker";
    bid.side = Side::BUY;
    bid.type = OrderType::LIMIT;
    bid.price = to_price(100.0);
    bid.quantity = 5;
    book.submit_order(std::move(bid));
    
    // IOC order larger than available
    Order ioc;
    ioc.trader_id = "taker";
    ioc.side = Side::SELL;
    ioc.type = OrderType::IOC;
    ioc.price = to_price(100.0);
    ioc.quantity = 10;
    auto result = book.submit_order(std::move(ioc));
    
    // Should fill what's available and cancel rest
    ASSERT_EQ(result.status, OrderStatus::CANCELLED);
    ASSERT_EQ(result.filled_quantity, 5);
    ASSERT_EQ(book.order_count(), 0);
}

TEST(fok_order_success) {
    OrderBook book("TEST");
    
    // Add enough liquidity
    Order bid;
    bid.trader_id = "maker";
    bid.side = Side::BUY;
    bid.type = OrderType::LIMIT;
    bid.price = to_price(100.0);
    bid.quantity = 10;
    book.submit_order(std::move(bid));
    
    // FOK that can be filled
    Order fok;
    fok.trader_id = "taker";
    fok.side = Side::SELL;
    fok.type = OrderType::FOK;
    fok.price = to_price(100.0);
    fok.quantity = 10;
    auto result = book.submit_order(std::move(fok));
    
    ASSERT_EQ(result.status, OrderStatus::FILLED);
    ASSERT_EQ(result.filled_quantity, 10);
}

TEST(cancel_order) {
    OrderBook book("TEST");
    
    Order order;
    order.trader_id = "trader1";
    order.side = Side::BUY;
    order.type = OrderType::LIMIT;
    order.price = to_price(100.0);
    order.quantity = 10;
    auto result = book.submit_order(std::move(order));
    
    ASSERT_TRUE(book.cancel_order(result.order_id));
    ASSERT_EQ(book.order_count(), 0);
    ASSERT_FALSE(book.best_bid().has_value());
    
    // Cancel again should fail
    ASSERT_FALSE(book.cancel_order(result.order_id));
}

TEST(spread_calculation) {
    OrderBook book("TEST");
    
    Order bid;
    bid.trader_id = "trader1";
    bid.side = Side::BUY;
    bid.type = OrderType::LIMIT;
    bid.price = to_price(99.0);
    bid.quantity = 10;
    book.submit_order(std::move(bid));
    
    Order ask;
    ask.trader_id = "trader2";
    ask.side = Side::SELL;
    ask.type = OrderType::LIMIT;
    ask.price = to_price(101.0);
    ask.quantity = 10;
    book.submit_order(std::move(ask));
    
    auto spread = book.spread();
    ASSERT_TRUE(spread.has_value());
    ASSERT_EQ(*spread, to_price(2.0));
    
    auto mid = book.mid_price();
    ASSERT_TRUE(mid.has_value());
    ASSERT_EQ(*mid, to_price(100.0));
}

TEST(get_depth) {
    OrderBook book("TEST");
    
    // Add multiple bid levels
    for (int i = 0; i < 5; ++i) {
        Order bid;
        bid.trader_id = "maker";
        bid.side = Side::BUY;
        bid.type = OrderType::LIMIT;
        bid.price = to_price(100.0 - i);
        bid.quantity = 10 + i;
        book.submit_order(std::move(bid));
    }
    
    // Add multiple ask levels
    for (int i = 0; i < 5; ++i) {
        Order ask;
        ask.trader_id = "maker";
        ask.side = Side::SELL;
        ask.type = OrderType::LIMIT;
        ask.price = to_price(101.0 + i);
        ask.quantity = 10 + i;
        book.submit_order(std::move(ask));
    }
    
    auto depth = book.get_depth(3);
    
    ASSERT_EQ(depth.bids.size(), 3);
    ASSERT_EQ(depth.asks.size(), 3);
    
    // Best bid should be highest price
    ASSERT_EQ(depth.bids[0].price, to_price(100.0));
    ASSERT_EQ(depth.bids[0].total_quantity, 10);
    
    // Best ask should be lowest price
    ASSERT_EQ(depth.asks[0].price, to_price(101.0));
    ASSERT_EQ(depth.asks[0].total_quantity, 10);
}

TEST(trade_callbacks) {
    OrderBook book("TEST");
    
    std::vector<Trade> captured_trades;
    book.set_trade_callback([&](const Trade& trade) {
        captured_trades.push_back(trade);
    });
    
    Order bid;
    bid.trader_id = "maker";
    bid.side = Side::BUY;
    bid.type = OrderType::LIMIT;
    bid.price = to_price(100.0);
    bid.quantity = 10;
    book.submit_order(std::move(bid));
    
    Order ask;
    ask.trader_id = "taker";
    ask.side = Side::SELL;
    ask.type = OrderType::LIMIT;
    ask.price = to_price(100.0);
    ask.quantity = 10;
    book.submit_order(std::move(ask));
    
    ASSERT_EQ(captured_trades.size(), 1);
    ASSERT_EQ(captured_trades[0].maker_trader_id, "maker");
    ASSERT_EQ(captured_trades[0].taker_trader_id, "taker");
}

// ============================================================================
// Exchange Tests
// ============================================================================

TEST(exchange_multi_symbol) {
    Exchange exchange;
    
    exchange.add_symbol("AAPL");
    exchange.add_symbol("GOOGL");
    
    ASSERT_TRUE(exchange.has_symbol("AAPL"));
    ASSERT_TRUE(exchange.has_symbol("GOOGL"));
    ASSERT_FALSE(exchange.has_symbol("MSFT"));
    
    Order order;
    order.symbol = "AAPL";
    order.trader_id = "trader1";
    order.side = Side::BUY;
    order.type = OrderType::LIMIT;
    order.price = to_price(150.0);
    order.quantity = 10;
    auto result = exchange.submit_order(std::move(order));
    
    ASSERT_EQ(result.status, OrderStatus::NEW);
    
    auto* book = exchange.get_book("AAPL");
    ASSERT_TRUE(book != nullptr);
    ASSERT_EQ(book->order_count(), 1);
}

TEST(exchange_reject_unknown_symbol) {
    Exchange exchange;
    exchange.add_symbol("AAPL");
    
    Order order;
    order.symbol = "UNKNOWN";
    order.trader_id = "trader1";
    order.side = Side::BUY;
    order.type = OrderType::LIMIT;
    order.price = to_price(100.0);
    order.quantity = 10;
    auto result = exchange.submit_order(std::move(order));
    
    ASSERT_EQ(result.status, OrderStatus::REJECTED);
}

// ============================================================================
// Main
// ============================================================================

int main() {
    std::cout << "\n=== Low Latency OrderBook Tests ===\n\n";
    
    // OrderBook tests
    RUN_TEST(create_orderbook);
    RUN_TEST(submit_limit_bid);
    RUN_TEST(submit_limit_ask);
    RUN_TEST(price_time_priority);
    RUN_TEST(matching_full_fill);
    RUN_TEST(matching_partial_fill);
    RUN_TEST(matching_multiple_levels);
    RUN_TEST(market_order);
    RUN_TEST(ioc_order);
    RUN_TEST(fok_order_success);
    RUN_TEST(cancel_order);
    RUN_TEST(spread_calculation);
    RUN_TEST(get_depth);
    RUN_TEST(trade_callbacks);
    
    // Exchange tests
    RUN_TEST(exchange_multi_symbol);
    RUN_TEST(exchange_reject_unknown_symbol);
    
    std::cout << "\n=== All tests passed! ===\n\n";
    
    return 0;
}
