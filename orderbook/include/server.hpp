#pragma once

#include "orderbook.hpp"
#include "protocol.hpp"
#include <thread>
#include <mutex>
#include <condition_variable>
#include <queue>
#include <atomic>
#include <unordered_set>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <cerrno>
#include <cstring>
#include <iostream>
#include <functional>

namespace orderbook {

// Trader session
struct TraderSession {
    int socket_fd;
    std::string trader_id;
    bool authenticated;
    uint64_t sequence;
    std::unordered_set<std::string> subscriptions;
    
    // PnL tracking for competition
    double realized_pnl;
    double unrealized_pnl;
    std::unordered_map<std::string, int64_t> positions; // symbol -> net position
    std::unordered_map<std::string, double> avg_prices; // symbol -> avg entry price
    
    TraderSession(int fd) 
        : socket_fd(fd)
        , authenticated(false)
        , sequence(0)
        , realized_pnl(0.0)
        , unrealized_pnl(0.0) {}
};

// Leaderboard entry
struct LeaderboardEntry {
    std::string trader_id;
    double total_pnl;
    int64_t total_trades;
    double sharpe_ratio; // Simplified version
};

class TradingServer {
public:
    TradingServer(uint16_t port, Exchange& exchange);
    ~TradingServer();
    
    // Server lifecycle
    bool start();
    void stop();
    bool is_running() const { return running_; }
    
    // Competition management
    void register_trader(const std::string& trader_id, const std::string& password);
    void remove_trader(const std::string& trader_id);
    std::vector<LeaderboardEntry> get_leaderboard() const;
    
    // Configuration
    void set_market_data_interval(std::chrono::milliseconds interval) { md_interval_ = interval; }
    void enable_tcp_nodelay(bool enable) { tcp_nodelay_ = enable; }
    
    // Callbacks
    using ConnectionCallback = std::function<void(const std::string& trader_id, bool connected)>;
    void set_connection_callback(ConnectionCallback cb) { connection_callback_ = std::move(cb); }
    
private:
    uint16_t port_;
    Exchange& exchange_;
    int server_fd_;
    std::atomic<bool> running_;
    
    // Threads
    std::thread accept_thread_;
    std::thread io_thread_;
    std::thread market_data_thread_;
    
    // Sessions
    std::mutex sessions_mutex_;
    std::unordered_map<int, std::unique_ptr<TraderSession>> sessions_;
    std::unordered_map<std::string, int> trader_to_socket_;
    
    // Authentication
    std::mutex auth_mutex_;
    std::unordered_map<std::string, std::string> credentials_; // trader_id -> password
    
    // Configuration
    std::chrono::milliseconds md_interval_{100};
    bool tcp_nodelay_{true};
    
    // Callbacks
    ConnectionCallback connection_callback_;
    
    // Internal methods
    void accept_loop();
    void io_loop();
    void market_data_loop();
    
    void handle_client(int client_fd);
    void handle_message(TraderSession& session, const uint8_t* data, size_t len);
    void handle_login(TraderSession& session, const protocol::LoginRequest* msg);
    void handle_new_order(TraderSession& session, const protocol::NewOrderRequest* msg);
    void handle_cancel(TraderSession& session, const protocol::CancelRequest* msg);
    
    void send_message(int fd, const void* data, size_t len);
    void broadcast_market_data(const std::string& symbol, const MarketDepth& depth);
    void broadcast_execution(const Trade& trade);
    
    void update_pnl(TraderSession& session, const std::string& symbol, Side side, 
                    Price price, Quantity quantity);
    
    void disconnect_client(int fd);
    
    bool set_nonblocking(int fd);
    bool set_tcp_options(int fd);
};

// Implementation

TradingServer::TradingServer(uint16_t port, Exchange& exchange)
    : port_(port)
    , exchange_(exchange)
    , server_fd_(-1)
    , running_(false) {}

TradingServer::~TradingServer() {
    stop();
}

bool TradingServer::start() {
    // Create socket
    server_fd_ = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd_ < 0) {
        std::cerr << "Failed to create socket: " << strerror(errno) << std::endl;
        return false;
    }
    
    // Set socket options
    int opt = 1;
    if (setsockopt(server_fd_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) < 0) {
        std::cerr << "Failed to set SO_REUSEADDR: " << strerror(errno) << std::endl;
        close(server_fd_);
        return false;
    }
    
    // Bind
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(port_);
    
    if (bind(server_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        std::cerr << "Failed to bind: " << strerror(errno) << std::endl;
        close(server_fd_);
        return false;
    }
    
    // Listen
    if (listen(server_fd_, 128) < 0) {
        std::cerr << "Failed to listen: " << strerror(errno) << std::endl;
        close(server_fd_);
        return false;
    }
    
    running_ = true;
    
    // Set up trade callback for PnL tracking
    for (const auto& symbol : exchange_.symbols()) {
        auto* book = exchange_.get_book(symbol);
        if (book) {
            book->set_trade_callback([this](const Trade& trade) {
                broadcast_execution(trade);
            });
        }
    }
    
    // Start threads
    accept_thread_ = std::thread(&TradingServer::accept_loop, this);
    io_thread_ = std::thread(&TradingServer::io_loop, this);
    market_data_thread_ = std::thread(&TradingServer::market_data_loop, this);
    
    std::cout << "Trading server started on port " << port_ << std::endl;
    return true;
}

void TradingServer::stop() {
    running_ = false;
    
    if (server_fd_ >= 0) {
        close(server_fd_);
        server_fd_ = -1;
    }
    
    if (accept_thread_.joinable()) accept_thread_.join();
    if (io_thread_.joinable()) io_thread_.join();
    if (market_data_thread_.joinable()) market_data_thread_.join();
    
    // Close all client connections
    std::lock_guard<std::mutex> lock(sessions_mutex_);
    for (auto& [fd, session] : sessions_) {
        close(fd);
    }
    sessions_.clear();
    trader_to_socket_.clear();
}

void TradingServer::register_trader(const std::string& trader_id, const std::string& password) {
    std::lock_guard<std::mutex> lock(auth_mutex_);
    credentials_[trader_id] = password;
}

void TradingServer::remove_trader(const std::string& trader_id) {
    std::lock_guard<std::mutex> lock(auth_mutex_);
    credentials_.erase(trader_id);
}

std::vector<LeaderboardEntry> TradingServer::get_leaderboard() const {
    std::vector<LeaderboardEntry> leaderboard;
    
    std::lock_guard<std::mutex> lock(const_cast<std::mutex&>(sessions_mutex_));
    for (const auto& [fd, session] : sessions_) {
        if (session->authenticated) {
            LeaderboardEntry entry;
            entry.trader_id = session->trader_id;
            entry.total_pnl = session->realized_pnl + session->unrealized_pnl;
            entry.total_trades = 0; // Would need to track this
            entry.sharpe_ratio = 0.0; // Would need historical data
            leaderboard.push_back(entry);
        }
    }
    
    // Sort by PnL descending
    std::sort(leaderboard.begin(), leaderboard.end(),
        [](const LeaderboardEntry& a, const LeaderboardEntry& b) {
            return a.total_pnl > b.total_pnl;
        });
    
    return leaderboard;
}

void TradingServer::accept_loop() {
    while (running_) {
        sockaddr_in client_addr{};
        socklen_t client_len = sizeof(client_addr);
        
        int client_fd = accept(server_fd_, reinterpret_cast<sockaddr*>(&client_addr), &client_len);
        if (client_fd < 0) {
            if (running_) {
                std::cerr << "Accept failed: " << strerror(errno) << std::endl;
            }
            continue;
        }
        
        // Set socket options for low latency
        set_tcp_options(client_fd);
        
        char ip_str[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &client_addr.sin_addr, ip_str, sizeof(ip_str));
        std::cout << "New connection from " << ip_str << ":" << ntohs(client_addr.sin_port) << std::endl;
        
        // Add to sessions
        {
            std::lock_guard<std::mutex> lock(sessions_mutex_);
            sessions_[client_fd] = std::make_unique<TraderSession>(client_fd);
        }
    }
}

void TradingServer::io_loop() {
    std::vector<pollfd> poll_fds;
    std::vector<uint8_t> buffer(65536);
    
    while (running_) {
        // Build poll list
        poll_fds.clear();
        {
            std::lock_guard<std::mutex> lock(sessions_mutex_);
            for (const auto& [fd, session] : sessions_) {
                poll_fds.push_back({fd, POLLIN, 0});
            }
        }
        
        if (poll_fds.empty()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }
        
        int ready = poll(poll_fds.data(), poll_fds.size(), 100);
        if (ready < 0) {
            if (errno != EINTR) {
                std::cerr << "Poll failed: " << strerror(errno) << std::endl;
            }
            continue;
        }
        
        for (const auto& pfd : poll_fds) {
            if (pfd.revents & POLLIN) {
                ssize_t bytes = recv(pfd.fd, buffer.data(), buffer.size(), 0);
                if (bytes <= 0) {
                    disconnect_client(pfd.fd);
                    continue;
                }
                
                std::lock_guard<std::mutex> lock(sessions_mutex_);
                auto it = sessions_.find(pfd.fd);
                if (it != sessions_.end()) {
                    handle_message(*it->second, buffer.data(), bytes);
                }
            }
            
            if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
                disconnect_client(pfd.fd);
            }
        }
    }
}

void TradingServer::market_data_loop() {
    while (running_) {
        std::this_thread::sleep_for(md_interval_);
        
        for (const auto& symbol : exchange_.symbols()) {
            auto depth = exchange_.get_depth(symbol, 10);
            if (depth) {
                broadcast_market_data(symbol, *depth);
            }
        }
    }
}

void TradingServer::handle_message(TraderSession& session, const uint8_t* data, size_t len) {
    if (!protocol::MessageParser::validate_header(data, len)) {
        std::cerr << "Invalid message header" << std::endl;
        return;
    }
    
    auto msg_type = protocol::MessageParser::get_type(data, len);
    
    switch (msg_type) {
        case protocol::MessageType::LOGIN:
            handle_login(session, protocol::MessageParser::parse<protocol::LoginRequest>(data, len));
            break;
            
        case protocol::MessageType::NEW_ORDER:
            if (!session.authenticated) {
                std::cerr << "Unauthenticated order attempt" << std::endl;
                return;
            }
            handle_new_order(session, protocol::MessageParser::parse<protocol::NewOrderRequest>(data, len));
            break;
            
        case protocol::MessageType::CANCEL_ORDER:
            if (!session.authenticated) return;
            handle_cancel(session, protocol::MessageParser::parse<protocol::CancelRequest>(data, len));
            break;
            
        case protocol::MessageType::HEARTBEAT:
            // Respond with heartbeat
            {
                auto hb = protocol::MessageBuilder::create_heartbeat(session.sequence++);
                send_message(session.socket_fd, &hb, sizeof(hb));
            }
            break;
            
        default:
            std::cerr << "Unknown message type: " << static_cast<int>(msg_type) << std::endl;
            break;
    }
}

void TradingServer::handle_login(TraderSession& session, const protocol::LoginRequest* msg) {
    protocol::LoginAck ack{};
    ack.header.length = protocol::LoginAck::SIZE;
    ack.header.type = protocol::MessageType::LOGIN_ACK;
    ack.header.version = 1;
    ack.header.sequence = session.sequence++;
    ack.header.timestamp = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::high_resolution_clock::now().time_since_epoch()
    ).count();
    
    std::string trader_id(msg->trader_id);
    std::string password(msg->password);
    
    {
        std::lock_guard<std::mutex> lock(auth_mutex_);
        auto it = credentials_.find(trader_id);
        if (it != credentials_.end() && it->second == password) {
            session.authenticated = true;
            session.trader_id = trader_id;
            ack.success = 1;
            std::strncpy(ack.message, "Login successful", sizeof(ack.message) - 1);
            
            trader_to_socket_[trader_id] = session.socket_fd;
            
            if (connection_callback_) {
                connection_callback_(trader_id, true);
            }
            
            std::cout << "Trader " << trader_id << " logged in" << std::endl;
        } else {
            ack.success = 0;
            std::strncpy(ack.message, "Invalid credentials", sizeof(ack.message) - 1);
        }
    }
    
    send_message(session.socket_fd, &ack, sizeof(ack));
}

void TradingServer::handle_new_order(TraderSession& session, const protocol::NewOrderRequest* msg) {
    Order order;
    order.symbol = std::string(msg->symbol);
    order.trader_id = session.trader_id;
    order.side = static_cast<Side>(msg->side);
    order.type = static_cast<OrderType>(msg->order_type);
    order.price = msg->price;
    order.quantity = msg->quantity;
    
    OrderResult result = exchange_.submit_order(std::move(order));
    
    // Send order ack
    protocol::OrderAck ack{};
    ack.header.length = protocol::OrderAck::SIZE;
    ack.header.type = protocol::MessageType::ORDER_ACK;
    ack.header.version = 1;
    ack.header.sequence = session.sequence++;
    ack.header.timestamp = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::high_resolution_clock::now().time_since_epoch()
    ).count();
    
    std::strncpy(ack.client_order_id, msg->client_order_id, sizeof(ack.client_order_id) - 1);
    ack.order_id = result.order_id;
    ack.status = static_cast<uint8_t>(result.status);
    std::strncpy(ack.message, result.message.c_str(), sizeof(ack.message) - 1);
    
    send_message(session.socket_fd, &ack, sizeof(ack));
    
    // Update PnL for any fills
    for (const auto& trade : result.trades) {
        update_pnl(session, trade.symbol, static_cast<Side>(msg->side), 
                   trade.price, trade.quantity);
    }
}

void TradingServer::handle_cancel(TraderSession& session, const protocol::CancelRequest* msg) {
    std::string symbol(msg->symbol);
    bool success = exchange_.cancel_order(symbol, msg->order_id);
    
    protocol::CancelAck ack{};
    ack.header.length = protocol::CancelAck::SIZE;
    ack.header.type = protocol::MessageType::CANCEL_ACK;
    ack.header.version = 1;
    ack.header.sequence = session.sequence++;
    ack.header.timestamp = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::high_resolution_clock::now().time_since_epoch()
    ).count();
    
    ack.order_id = msg->order_id;
    ack.success = success ? 1 : 0;
    std::strncpy(ack.message, success ? "Order cancelled" : "Cancel failed", 
                 sizeof(ack.message) - 1);
    
    send_message(session.socket_fd, &ack, sizeof(ack));
}

void TradingServer::send_message(int fd, const void* data, size_t len) {
    ssize_t sent = send(fd, data, len, MSG_NOSIGNAL);
    if (sent < 0) {
        std::cerr << "Send failed: " << strerror(errno) << std::endl;
    }
}

void TradingServer::broadcast_market_data(const std::string& symbol, const MarketDepth& depth) {
    // Build market data message
    std::vector<uint8_t> buffer;
    buffer.resize(protocol::MarketDataUpdate::BASE_SIZE + 
                  (depth.bids.size() + depth.asks.size()) * protocol::PriceLevelData::SIZE);
    
    auto* msg = reinterpret_cast<protocol::MarketDataUpdate*>(buffer.data());
    msg->header.length = buffer.size();
    msg->header.type = protocol::MessageType::MARKET_DATA;
    msg->header.version = 1;
    msg->header.sequence = 0;
    msg->header.timestamp = depth.timestamp;
    
    std::strncpy(msg->symbol, symbol.c_str(), sizeof(msg->symbol) - 1);
    msg->num_bid_levels = std::min(depth.bids.size(), size_t(255));
    msg->num_ask_levels = std::min(depth.asks.size(), size_t(255));
    
    auto* level_data = reinterpret_cast<protocol::PriceLevelData*>(
        buffer.data() + protocol::MarketDataUpdate::BASE_SIZE);
    
    for (size_t i = 0; i < msg->num_bid_levels; ++i) {
        level_data->price = depth.bids[i].price;
        level_data->quantity = depth.bids[i].total_quantity;
        level_data->order_count = depth.bids[i].order_count;
        ++level_data;
    }
    
    for (size_t i = 0; i < msg->num_ask_levels; ++i) {
        level_data->price = depth.asks[i].price;
        level_data->quantity = depth.asks[i].total_quantity;
        level_data->order_count = depth.asks[i].order_count;
        ++level_data;
    }
    
    // Send to all subscribers
    std::lock_guard<std::mutex> lock(sessions_mutex_);
    for (const auto& [fd, session] : sessions_) {
        if (session->authenticated && 
            session->subscriptions.find(symbol) != session->subscriptions.end()) {
            send_message(fd, buffer.data(), buffer.size());
        }
    }
}

void TradingServer::broadcast_execution(const Trade& trade) {
    protocol::ExecutionReport report{};
    report.header.length = protocol::ExecutionReport::SIZE;
    report.header.type = protocol::MessageType::EXECUTION;
    report.header.version = 1;
    report.header.timestamp = trade.timestamp;
    
    report.trade_id = trade.trade_id;
    report.order_id = trade.taker_order_id;
    std::strncpy(report.symbol, trade.symbol.c_str(), sizeof(report.symbol) - 1);
    report.side = static_cast<uint8_t>(trade.taker_side);
    report.price = trade.price;
    report.quantity = trade.quantity;
    
    // Send to both maker and taker
    std::lock_guard<std::mutex> lock(sessions_mutex_);
    
    auto maker_it = trader_to_socket_.find(trade.maker_trader_id);
    if (maker_it != trader_to_socket_.end()) {
        report.order_id = trade.maker_order_id;
        report.header.sequence = sessions_[maker_it->second]->sequence++;
        send_message(maker_it->second, &report, sizeof(report));
    }
    
    auto taker_it = trader_to_socket_.find(trade.taker_trader_id);
    if (taker_it != trader_to_socket_.end()) {
        report.order_id = trade.taker_order_id;
        report.header.sequence = sessions_[taker_it->second]->sequence++;
        send_message(taker_it->second, &report, sizeof(report));
    }
}

void TradingServer::update_pnl(TraderSession& session, const std::string& symbol, 
                                Side side, Price price, Quantity quantity) {
    double fill_price = to_double(price);
    int64_t signed_qty = (side == Side::BUY) ? quantity : -static_cast<int64_t>(quantity);
    
    int64_t old_position = session.positions[symbol];
    int64_t new_position = old_position + signed_qty;
    
    // Calculate realized PnL if reducing position
    if ((old_position > 0 && signed_qty < 0) || (old_position < 0 && signed_qty > 0)) {
        int64_t closed_qty = std::min(std::abs(old_position), std::abs(signed_qty));
        double entry_price = session.avg_prices[symbol];
        double pnl = (fill_price - entry_price) * closed_qty;
        if (old_position < 0) pnl = -pnl; // Short position
        session.realized_pnl += pnl;
    }
    
    // Update average price if increasing position
    if (new_position != 0 && 
        ((old_position >= 0 && signed_qty > 0) || (old_position <= 0 && signed_qty < 0))) {
        if (old_position == 0) {
            session.avg_prices[symbol] = fill_price;
        } else {
            double total_cost = session.avg_prices[symbol] * std::abs(old_position) +
                               fill_price * std::abs(signed_qty);
            session.avg_prices[symbol] = total_cost / std::abs(new_position);
        }
    }
    
    session.positions[symbol] = new_position;
}

void TradingServer::disconnect_client(int fd) {
    std::lock_guard<std::mutex> lock(sessions_mutex_);
    auto it = sessions_.find(fd);
    if (it != sessions_.end()) {
        if (it->second->authenticated) {
            trader_to_socket_.erase(it->second->trader_id);
            if (connection_callback_) {
                connection_callback_(it->second->trader_id, false);
            }
            std::cout << "Trader " << it->second->trader_id << " disconnected" << std::endl;
        }
        sessions_.erase(it);
    }
    close(fd);
}

bool TradingServer::set_nonblocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) return false;
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK) >= 0;
}

bool TradingServer::set_tcp_options(int fd) {
    if (tcp_nodelay_) {
        int opt = 1;
        if (setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &opt, sizeof(opt)) < 0) {
            std::cerr << "Failed to set TCP_NODELAY: " << strerror(errno) << std::endl;
            return false;
        }
    }
    
    // Set socket buffer sizes for low latency
    int bufsize = 65536;
    setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &bufsize, sizeof(bufsize));
    setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &bufsize, sizeof(bufsize));
    
    return true;
}

} // namespace orderbook
