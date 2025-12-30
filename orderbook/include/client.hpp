#pragma once

#include "orderbook.hpp"
#include "protocol.hpp"
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <queue>
#include <atomic>
#include <functional>
#include <iostream>

namespace orderbook {

// Client callbacks
struct ClientCallbacks {
    std::function<void(OrderId, OrderStatus, const std::string&)> on_order_ack;
    std::function<void(const protocol::ExecutionReport&)> on_execution;
    std::function<void(const std::string& symbol, const MarketDepth&)> on_market_data;
    std::function<void(bool success, const std::string& message)> on_login;
    std::function<void()> on_disconnect;
};

class TradingClient {
public:
    TradingClient() : socket_fd_(-1), connected_(false), sequence_(0) {}
    ~TradingClient() { disconnect(); }
    
    // Connection
    bool connect(const std::string& host, uint16_t port) {
        socket_fd_ = socket(AF_INET, SOCK_STREAM, 0);
        if (socket_fd_ < 0) {
            std::cerr << "Failed to create socket" << std::endl;
            return false;
        }
        
        // Set TCP_NODELAY for low latency
        int opt = 1;
        setsockopt(socket_fd_, IPPROTO_TCP, TCP_NODELAY, &opt, sizeof(opt));
        
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port);
        
        if (inet_pton(AF_INET, host.c_str(), &addr.sin_addr) <= 0) {
            std::cerr << "Invalid address" << std::endl;
            close(socket_fd_);
            socket_fd_ = -1;
            return false;
        }
        
        if (::connect(socket_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
            std::cerr << "Connection failed" << std::endl;
            close(socket_fd_);
            socket_fd_ = -1;
            return false;
        }
        
        connected_ = true;
        
        // Start receiver thread
        receiver_thread_ = std::thread(&TradingClient::receive_loop, this);
        
        return true;
    }
    
    void disconnect() {
        connected_ = false;
        
        if (socket_fd_ >= 0) {
            shutdown(socket_fd_, SHUT_RDWR);
            close(socket_fd_);
            socket_fd_ = -1;
        }
        
        if (receiver_thread_.joinable()) {
            receiver_thread_.join();
        }
    }
    
    bool is_connected() const { return connected_; }
    
    // Authentication
    bool login(const std::string& trader_id, const std::string& password) {
        if (!connected_) return false;
        
        trader_id_ = trader_id;
        auto msg = protocol::MessageBuilder::create_login(trader_id, password, sequence_++);
        return send_message(&msg, sizeof(msg));
    }
    
    // Trading operations
    OrderId send_order(const std::string& symbol, Side side, OrderType type,
                       Price price, Quantity quantity, const std::string& client_order_id = "") {
        if (!connected_ || !authenticated_) return 0;
        
        std::string coid = client_order_id.empty() 
            ? std::to_string(sequence_) 
            : client_order_id;
        
        auto msg = protocol::MessageBuilder::create_order(
            trader_id_, symbol, coid, side, type, price, quantity, sequence_++
        );
        
        if (send_message(&msg, sizeof(msg))) {
            return sequence_ - 1; // Return sequence as pseudo order ID
        }
        return 0;
    }
    
    // Convenience methods
    OrderId buy(const std::string& symbol, Price price, Quantity quantity) {
        return send_order(symbol, Side::BUY, OrderType::LIMIT, price, quantity);
    }
    
    OrderId sell(const std::string& symbol, Price price, Quantity quantity) {
        return send_order(symbol, Side::SELL, OrderType::LIMIT, price, quantity);
    }
    
    OrderId buy_market(const std::string& symbol, Quantity quantity) {
        return send_order(symbol, Side::BUY, OrderType::MARKET, 0, quantity);
    }
    
    OrderId sell_market(const std::string& symbol, Quantity quantity) {
        return send_order(symbol, Side::SELL, OrderType::MARKET, 0, quantity);
    }
    
    bool cancel(const std::string& symbol, OrderId order_id) {
        if (!connected_ || !authenticated_) return false;
        
        auto msg = protocol::MessageBuilder::create_cancel(symbol, order_id, sequence_++);
        return send_message(&msg, sizeof(msg));
    }
    
    // Callbacks
    void set_callbacks(const ClientCallbacks& callbacks) {
        callbacks_ = callbacks;
    }
    
    // Getters
    const std::string& trader_id() const { return trader_id_; }
    bool is_authenticated() const { return authenticated_; }
    
private:
    int socket_fd_;
    std::atomic<bool> connected_;
    std::atomic<bool> authenticated_{false};
    std::string trader_id_;
    std::atomic<uint64_t> sequence_;
    
    std::thread receiver_thread_;
    ClientCallbacks callbacks_;
    
    bool send_message(const void* data, size_t len) {
        ssize_t sent = send(socket_fd_, data, len, MSG_NOSIGNAL);
        return sent == static_cast<ssize_t>(len);
    }
    
    void receive_loop() {
        std::vector<uint8_t> buffer(65536);
        
        while (connected_) {
            ssize_t bytes = recv(socket_fd_, buffer.data(), buffer.size(), 0);
            
            if (bytes <= 0) {
                if (connected_) {
                    connected_ = false;
                    if (callbacks_.on_disconnect) {
                        callbacks_.on_disconnect();
                    }
                }
                break;
            }
            
            handle_message(buffer.data(), bytes);
        }
    }
    
    void handle_message(const uint8_t* data, size_t len) {
        if (!protocol::MessageParser::validate_header(data, len)) return;
        
        auto msg_type = protocol::MessageParser::get_type(data, len);
        
        switch (msg_type) {
            case protocol::MessageType::LOGIN_ACK: {
                auto* msg = protocol::MessageParser::parse<protocol::LoginAck>(data, len);
                authenticated_ = msg->success;
                if (callbacks_.on_login) {
                    callbacks_.on_login(msg->success, std::string(msg->message));
                }
                break;
            }
            
            case protocol::MessageType::ORDER_ACK: {
                auto* msg = protocol::MessageParser::parse<protocol::OrderAck>(data, len);
                if (callbacks_.on_order_ack) {
                    callbacks_.on_order_ack(msg->order_id, 
                                           static_cast<OrderStatus>(msg->status),
                                           std::string(msg->message));
                }
                break;
            }
            
            case protocol::MessageType::EXECUTION: {
                auto* msg = protocol::MessageParser::parse<protocol::ExecutionReport>(data, len);
                if (callbacks_.on_execution) {
                    callbacks_.on_execution(*msg);
                }
                break;
            }
            
            case protocol::MessageType::MARKET_DATA: {
                auto* msg = protocol::MessageParser::parse<protocol::MarketDataUpdate>(data, len);
                if (callbacks_.on_market_data) {
                    MarketDepth depth;
                    depth.symbol = std::string(msg->symbol);
                    depth.timestamp = msg->header.timestamp;
                    
                    auto* levels = reinterpret_cast<const protocol::PriceLevelData*>(
                        data + protocol::MarketDataUpdate::BASE_SIZE);
                    
                    for (int i = 0; i < msg->num_bid_levels; ++i) {
                        depth.bids.push_back({levels[i].price, levels[i].quantity, levels[i].order_count});
                    }
                    
                    levels += msg->num_bid_levels;
                    for (int i = 0; i < msg->num_ask_levels; ++i) {
                        depth.asks.push_back({levels[i].price, levels[i].quantity, levels[i].order_count});
                    }
                    
                    callbacks_.on_market_data(depth.symbol, depth);
                }
                break;
            }
            
            case protocol::MessageType::HEARTBEAT:
                // Respond with heartbeat
                {
                    auto hb = protocol::MessageBuilder::create_heartbeat(sequence_++);
                    send_message(&hb, sizeof(hb));
                }
                break;
                
            default:
                break;
        }
    }
};

} // namespace orderbook
