#include "orderbook.hpp"
#include <algorithm>
#include <stdexcept>

namespace orderbook {

// ============================================================================
// OrderBook Implementation
// ============================================================================

OrderBook::OrderBook(const std::string& symbol) : symbol_(symbol) {}

OrderResult OrderBook::submit_order(Order order) {
    // Assign order ID and timestamp
    order.id = order_id_counter_.fetch_add(1, std::memory_order_relaxed);
    order.timestamp = now();
    order.filled_quantity = 0;
    order.status = OrderStatus::NEW;
    order.symbol = symbol_;
    
    // Store order
    auto order_ptr = std::make_unique<Order>(std::move(order));
    Order* raw_ptr = order_ptr.get();
    orders_[raw_ptr->id] = std::move(order_ptr);
    
    // Notify order creation
    if (order_callback_) {
        order_callback_(*raw_ptr);
    }
    
    // Attempt to match
    OrderResult result = match_order(raw_ptr);
    
    // Handle post-match logic based on order type
    if (raw_ptr->status != OrderStatus::FILLED) {
        switch (raw_ptr->type) {
            case OrderType::IOC:
                // Cancel remaining quantity
                raw_ptr->status = OrderStatus::CANCELLED;
                orders_.erase(raw_ptr->id);
                result.status = OrderStatus::CANCELLED;
                result.message = "IOC order - unfilled portion cancelled";
                break;
                
            case OrderType::FOK:
                // If not completely filled, cancel entire order
                if (raw_ptr->filled_quantity == 0) {
                    raw_ptr->status = OrderStatus::CANCELLED;
                    orders_.erase(raw_ptr->id);
                    result.status = OrderStatus::CANCELLED;
                    result.message = "FOK order - could not fill completely";
                }
                break;
                
            case OrderType::MARKET:
                // Market orders that can't be filled are cancelled
                if (raw_ptr->remaining() > 0) {
                    raw_ptr->status = OrderStatus::CANCELLED;
                    orders_.erase(raw_ptr->id);
                    result.status = OrderStatus::CANCELLED;
                    result.message = "Market order - insufficient liquidity";
                }
                break;
                
            case OrderType::LIMIT:
            case OrderType::GTC:
                // Add to book if not fully filled
                if (raw_ptr->remaining() > 0) {
                    add_to_book(raw_ptr);
                }
                break;
        }
    }
    
    return result;
}

OrderResult OrderBook::match_order(Order* order) {
    OrderResult result;
    result.order_id = order->id;
    result.filled_quantity = 0;
    result.avg_fill_price = 0;
    
    Quantity total_filled = 0;
    Price total_value = 0;
    
    // Lambda to perform matching against a given side
    auto do_match = [&](auto& opposite_side) {
        while (order->remaining() > 0 && !opposite_side.empty()) {
            auto& [best_price, level] = *opposite_side.begin();
            
            // Price check for limit orders
            if (order->type == OrderType::LIMIT || order->type == OrderType::GTC) {
                if (order->side == Side::BUY && best_price > order->price) return;
                if (order->side == Side::SELL && best_price < order->price) return;
            }
            
            // Match against orders at this level
            while (order->remaining() > 0 && !level.orders.empty()) {
                Order* maker = level.orders.front();
                Quantity match_qty = std::min(order->remaining(), maker->remaining());
                
                // Create trade
                Trade trade = create_trade(maker, order, match_qty);
                result.trades.push_back(trade);
                
                // Update quantities
                order->filled_quantity += match_qty;
                maker->filled_quantity += match_qty;
                level.total_quantity -= match_qty;
                total_filled += match_qty;
                total_value += match_qty * best_price;
                
                // Update maker status
                if (maker->remaining() == 0) {
                    maker->status = OrderStatus::FILLED;
                    level.orders.pop_front();
                    order_locations_.erase(maker->id);
                    
                    if (order_callback_) {
                        order_callback_(*maker);
                    }
                    
                    // Remove maker from orders after callback
                    orders_.erase(maker->id);
                } else {
                    maker->status = OrderStatus::PARTIALLY_FILLED;
                    if (order_callback_) {
                        order_callback_(*maker);
                    }
                }
                
                // Notify trade
                if (trade_callback_) {
                    trade_callback_(trade);
                }
            }
            
            // Remove empty price level
            if (level.orders.empty()) {
                opposite_side.erase(opposite_side.begin());
            }
        }
    };
    
    // Match against the appropriate side
    if (order->side == Side::BUY) {
        do_match(asks_);
    } else {
        do_match(bids_);
    }
    
    // Update taker order status
    if (order->remaining() == 0) {
        order->status = OrderStatus::FILLED;
    } else if (order->filled_quantity > 0) {
        order->status = OrderStatus::PARTIALLY_FILLED;
    }
    
    result.status = order->status;
    result.filled_quantity = total_filled;
    result.avg_fill_price = (total_filled > 0) ? (total_value / static_cast<Price>(total_filled)) : 0;
    
    if (order_callback_) {
        order_callback_(*order);
    }
    
    return result;
}



void OrderBook::add_to_book(Order* order) {
    // Lambda to add to a specific book side
    auto do_add = [&](auto& book_side) {
        // Find or create price level
        auto it = book_side.find(order->price);
        if (it == book_side.end()) {
            auto [new_it, _] = book_side.emplace(order->price, PriceLevelNode{order->price, {}, 0});
            it = new_it;
        }
        
        // Add order to level
        it->second.add_order(order);
        
        // Store location for O(1) cancellation
        OrderLocation loc;
        loc.side = order->side;
        loc.price = order->price;
        loc.list_iter = std::prev(it->second.orders.end());
        order_locations_[order->id] = loc;
    };
    
    if (order->side == Side::BUY) {
        do_add(bids_);
    } else {
        do_add(asks_);
    }
}

void OrderBook::remove_from_book(OrderId order_id) {
    auto loc_it = order_locations_.find(order_id);
    if (loc_it == order_locations_.end()) return;
    
    const OrderLocation& loc = loc_it->second;
    
    auto do_remove = [&](auto& book_side) {
        auto level_it = book_side.find(loc.price);
        if (level_it != book_side.end()) {
            Order* order = *loc.list_iter;
            level_it->second.remove_order(order, loc.list_iter);
            
            // Remove empty price level
            if (level_it->second.empty()) {
                book_side.erase(level_it);
            }
        }
    };
    
    if (loc.side == Side::BUY) {
        do_remove(bids_);
    } else {
        do_remove(asks_);
    }
    
    order_locations_.erase(loc_it);
}

bool OrderBook::cancel_order(OrderId order_id) {
    auto it = orders_.find(order_id);
    if (it == orders_.end()) return false;
    
    Order* order = it->second.get();
    if (!order->is_active()) return false;
    
    // Remove from book
    remove_from_book(order_id);
    
    // Update status
    order->status = OrderStatus::CANCELLED;
    
    if (order_callback_) {
        order_callback_(*order);
    }
    
    orders_.erase(it);
    return true;
}

bool OrderBook::modify_order(OrderId order_id, Quantity new_quantity, std::optional<Price> new_price) {
    auto it = orders_.find(order_id);
    if (it == orders_.end()) return false;
    
    Order* order = it->second.get();
    if (!order->is_active()) return false;
    
    // Can only reduce quantity without losing priority
    if (new_quantity < order->filled_quantity) return false;
    
    bool price_changed = new_price.has_value() && *new_price != order->price;
    bool quantity_increased = new_quantity > order->quantity;
    
    // If price changes or quantity increases, we need to cancel and resubmit
    // to maintain price-time priority
    if (price_changed || quantity_increased) {
        // Remove from current position
        remove_from_book(order_id);
        
        // Update order
        if (new_price.has_value()) {
            order->price = *new_price;
        }
        order->quantity = new_quantity;
        order->timestamp = now(); // New timestamp means lower priority
        
        // Re-add to book (will match if possible)
        OrderResult result = match_order(order);
        
        if (order->remaining() > 0 && order->is_active()) {
            add_to_book(order);
        }
    } else {
        // Just reducing quantity - maintain priority
        auto loc_it = order_locations_.find(order_id);
        if (loc_it != order_locations_.end()) {
            const OrderLocation& loc = loc_it->second;
            
            auto do_update = [&](auto& book_side) {
                auto level_it = book_side.find(loc.price);
                if (level_it != book_side.end()) {
                    Quantity reduction = order->quantity - new_quantity;
                    level_it->second.total_quantity -= reduction;
                }
            };
            
            if (loc.side == Side::BUY) {
                do_update(bids_);
            } else {
                do_update(asks_);
            }
        }
        order->quantity = new_quantity;
        
        // Check if order should be fully cancelled
        if (new_quantity == order->filled_quantity) {
            cancel_order(order_id);
        }
    }
    
    if (order_callback_ && orders_.count(order_id)) {
        order_callback_(*order);
    }
    
    return true;
}

Trade OrderBook::create_trade(Order* maker, Order* taker, Quantity qty) {
    Trade trade;
    trade.trade_id = trade_counter_.fetch_add(1, std::memory_order_relaxed);
    trade.maker_order_id = maker->id;
    trade.taker_order_id = taker->id;
    trade.maker_trader_id = maker->trader_id;
    trade.taker_trader_id = taker->trader_id;
    trade.symbol = symbol_;
    trade.taker_side = taker->side;
    trade.price = maker->price; // Trade at maker's price
    trade.quantity = qty;
    trade.timestamp = now();
    
    last_trade_time_ = trade.timestamp;
    
    return trade;
}

std::optional<Price> OrderBook::best_bid() const {
    if (bids_.empty()) return std::nullopt;
    return bids_.begin()->first;
}

std::optional<Price> OrderBook::best_ask() const {
    if (asks_.empty()) return std::nullopt;
    return asks_.begin()->first;
}

std::optional<Price> OrderBook::spread() const {
    auto bid = best_bid();
    auto ask = best_ask();
    if (!bid || !ask) return std::nullopt;
    return *ask - *bid;
}

std::optional<Price> OrderBook::mid_price() const {
    auto bid = best_bid();
    auto ask = best_ask();
    if (!bid || !ask) return std::nullopt;
    return (*bid + *ask) / 2;
}

MarketDepth OrderBook::get_depth(size_t levels) const {
    MarketDepth depth;
    depth.symbol = symbol_;
    depth.timestamp = now();
    
    size_t count = 0;
    for (const auto& [price, level] : bids_) {
        if (count++ >= levels) break;
        depth.bids.push_back({price, level.total_quantity, level.orders.size()});
    }
    
    count = 0;
    for (const auto& [price, level] : asks_) {
        if (count++ >= levels) break;
        depth.asks.push_back({price, level.total_quantity, level.orders.size()});
    }
    
    return depth;
}

std::optional<Order> OrderBook::get_order(OrderId order_id) const {
    auto it = orders_.find(order_id);
    if (it == orders_.end()) return std::nullopt;
    return *it->second;
}

Quantity OrderBook::bid_volume_at(Price price) const {
    auto it = bids_.find(price);
    if (it == bids_.end()) return 0;
    return it->second.total_quantity;
}

Quantity OrderBook::ask_volume_at(Price price) const {
    auto it = asks_.find(price);
    if (it == asks_.end()) return 0;
    return it->second.total_quantity;
}

Quantity OrderBook::total_bid_volume() const {
    Quantity total = 0;
    for (const auto& [_, level] : bids_) {
        total += level.total_quantity;
    }
    return total;
}

Quantity OrderBook::total_ask_volume() const {
    Quantity total = 0;
    for (const auto& [_, level] : asks_) {
        total += level.total_quantity;
    }
    return total;
}

void OrderBook::clear() {
    bids_.clear();
    asks_.clear();
    orders_.clear();
    order_locations_.clear();
}

// ============================================================================
// Exchange Implementation
// ============================================================================

void Exchange::add_symbol(const std::string& symbol) {
    if (books_.find(symbol) == books_.end()) {
        books_[symbol] = std::make_unique<OrderBook>(symbol);
    }
}

void Exchange::remove_symbol(const std::string& symbol) {
    books_.erase(symbol);
}

bool Exchange::has_symbol(const std::string& symbol) const {
    return books_.find(symbol) != books_.end();
}

std::vector<std::string> Exchange::symbols() const {
    std::vector<std::string> result;
    result.reserve(books_.size());
    for (const auto& [sym, _] : books_) {
        result.push_back(sym);
    }
    return result;
}

OrderResult Exchange::submit_order(Order order) {
    auto it = books_.find(order.symbol);
    if (it == books_.end()) {
        OrderResult result;
        result.order_id = 0;
        result.status = OrderStatus::REJECTED;
        result.message = "Unknown symbol: " + order.symbol;
        return result;
    }
    return it->second->submit_order(std::move(order));
}

bool Exchange::cancel_order(const std::string& symbol, OrderId order_id) {
    auto it = books_.find(symbol);
    if (it == books_.end()) return false;
    return it->second->cancel_order(order_id);
}

std::optional<MarketDepth> Exchange::get_depth(const std::string& symbol, size_t levels) const {
    auto it = books_.find(symbol);
    if (it == books_.end()) return std::nullopt;
    return it->second->get_depth(levels);
}

OrderBook* Exchange::get_book(const std::string& symbol) {
    auto it = books_.find(symbol);
    return (it != books_.end()) ? it->second.get() : nullptr;
}

const OrderBook* Exchange::get_book(const std::string& symbol) const {
    auto it = books_.find(symbol);
    return (it != books_.end()) ? it->second.get() : nullptr;
}

size_t Exchange::total_orders() const {
    size_t total = 0;
    for (const auto& [_, book] : books_) {
        total += book->order_count();
    }
    return total;
}

uint64_t Exchange::total_trades() const {
    uint64_t total = 0;
    for (const auto& [_, book] : books_) {
        total += book->trade_count();
    }
    return total;
}

} // namespace orderbook
