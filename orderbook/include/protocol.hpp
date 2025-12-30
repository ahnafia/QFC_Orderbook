#pragma once

#include "orderbook.hpp"
#include <cstring>
#include <array>
#include <vector>
#include <stdexcept>

namespace orderbook {
namespace protocol {

// Message types for the trading protocol
enum class MessageType : uint8_t {
    // Client -> Server
    LOGIN = 0x01,
    LOGOUT = 0x02,
    NEW_ORDER = 0x10,
    CANCEL_ORDER = 0x11,
    MODIFY_ORDER = 0x12,
    SUBSCRIBE_MD = 0x20,
    UNSUBSCRIBE_MD = 0x21,
    
    // Server -> Client
    LOGIN_ACK = 0x81,
    LOGOUT_ACK = 0x82,
    ORDER_ACK = 0x90,
    ORDER_REJECT = 0x91,
    EXECUTION = 0x92,
    CANCEL_ACK = 0x93,
    CANCEL_REJECT = 0x94,
    MARKET_DATA = 0xA0,
    
    // Heartbeat
    HEARTBEAT = 0xFF
};

#pragma pack(push, 1)

// Base header for all messages
struct MessageHeader {
    uint16_t length;        // Total message length including header
    MessageType type;
    uint8_t version;        // Protocol version
    uint64_t sequence;      // Sequence number
    uint64_t timestamp;     // Nanosecond timestamp
    
    static constexpr size_t SIZE = 20;
};

// Login request
struct LoginRequest {
    MessageHeader header;
    char trader_id[32];
    char password[64];
    
    static constexpr size_t SIZE = MessageHeader::SIZE + 96;
};

// Login acknowledgment
struct LoginAck {
    MessageHeader header;
    uint8_t success;
    char message[64];
    
    static constexpr size_t SIZE = MessageHeader::SIZE + 65;
};

// New order request
struct NewOrderRequest {
    MessageHeader header;
    char symbol[16];
    char client_order_id[32];
    uint8_t side;           // 0 = BUY, 1 = SELL
    uint8_t order_type;     // OrderType enum
    int64_t price;          // Fixed-point price
    uint64_t quantity;
    
    static constexpr size_t SIZE = MessageHeader::SIZE + 66;
};

// Order acknowledgment
struct OrderAck {
    MessageHeader header;
    char client_order_id[32];
    uint64_t order_id;
    uint8_t status;
    char message[64];
    
    static constexpr size_t SIZE = MessageHeader::SIZE + 105;
};

// Cancel request
struct CancelRequest {
    MessageHeader header;
    char symbol[16];
    uint64_t order_id;
    
    static constexpr size_t SIZE = MessageHeader::SIZE + 24;
};

// Cancel acknowledgment
struct CancelAck {
    MessageHeader header;
    uint64_t order_id;
    uint8_t success;
    char message[64];
    
    static constexpr size_t SIZE = MessageHeader::SIZE + 73;
};

// Execution report
struct ExecutionReport {
    MessageHeader header;
    uint64_t trade_id;
    uint64_t order_id;
    char symbol[16];
    uint8_t side;
    int64_t price;
    uint64_t quantity;
    uint64_t leaves_quantity;
    uint8_t order_status;
    
    static constexpr size_t SIZE = MessageHeader::SIZE + 50;
};

// Market data update (Level 2)
struct MarketDataUpdate {
    MessageHeader header;
    char symbol[16];
    uint8_t num_bid_levels;
    uint8_t num_ask_levels;
    // Followed by: PriceLevelData[num_bid_levels + num_ask_levels]
    
    static constexpr size_t BASE_SIZE = MessageHeader::SIZE + 18;
};

struct PriceLevelData {
    int64_t price;
    uint64_t quantity;
    uint32_t order_count;
    
    static constexpr size_t SIZE = 20;
};

// Heartbeat message
struct Heartbeat {
    MessageHeader header;
    
    static constexpr size_t SIZE = MessageHeader::SIZE;
};

#pragma pack(pop)

// Message builder helpers
class MessageBuilder {
public:
    template<typename T>
    static std::vector<uint8_t> build(const T& msg) {
        std::vector<uint8_t> buffer(sizeof(T));
        std::memcpy(buffer.data(), &msg, sizeof(T));
        return buffer;
    }
    
    static NewOrderRequest create_order(
        const std::string& trader_id,
        const std::string& symbol,
        const std::string& client_order_id,
        Side side,
        OrderType type,
        Price price,
        Quantity quantity,
        uint64_t sequence
    ) {
        NewOrderRequest msg{};
        msg.header.length = NewOrderRequest::SIZE;
        msg.header.type = MessageType::NEW_ORDER;
        msg.header.version = 1;
        msg.header.sequence = sequence;
        msg.header.timestamp = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::high_resolution_clock::now().time_since_epoch()
        ).count();
        
        std::strncpy(msg.symbol, symbol.c_str(), sizeof(msg.symbol) - 1);
        std::strncpy(msg.client_order_id, client_order_id.c_str(), sizeof(msg.client_order_id) - 1);
        msg.side = static_cast<uint8_t>(side);
        msg.order_type = static_cast<uint8_t>(type);
        msg.price = price;
        msg.quantity = quantity;
        
        return msg;
    }
    
    static CancelRequest create_cancel(
        const std::string& symbol,
        OrderId order_id,
        uint64_t sequence
    ) {
        CancelRequest msg{};
        msg.header.length = CancelRequest::SIZE;
        msg.header.type = MessageType::CANCEL_ORDER;
        msg.header.version = 1;
        msg.header.sequence = sequence;
        msg.header.timestamp = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::high_resolution_clock::now().time_since_epoch()
        ).count();
        
        std::strncpy(msg.symbol, symbol.c_str(), sizeof(msg.symbol) - 1);
        msg.order_id = order_id;
        
        return msg;
    }
    
    static LoginRequest create_login(
        const std::string& trader_id,
        const std::string& password,
        uint64_t sequence
    ) {
        LoginRequest msg{};
        msg.header.length = LoginRequest::SIZE;
        msg.header.type = MessageType::LOGIN;
        msg.header.version = 1;
        msg.header.sequence = sequence;
        msg.header.timestamp = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::high_resolution_clock::now().time_since_epoch()
        ).count();
        
        std::strncpy(msg.trader_id, trader_id.c_str(), sizeof(msg.trader_id) - 1);
        std::strncpy(msg.password, password.c_str(), sizeof(msg.password) - 1);
        
        return msg;
    }
    
    static Heartbeat create_heartbeat(uint64_t sequence) {
        Heartbeat msg{};
        msg.header.length = Heartbeat::SIZE;
        msg.header.type = MessageType::HEARTBEAT;
        msg.header.version = 1;
        msg.header.sequence = sequence;
        msg.header.timestamp = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::high_resolution_clock::now().time_since_epoch()
        ).count();
        
        return msg;
    }
};

// Message parser
class MessageParser {
public:
    static MessageType get_type(const uint8_t* data, size_t len) {
        if (len < MessageHeader::SIZE) {
            throw std::runtime_error("Message too short");
        }
        const MessageHeader* header = reinterpret_cast<const MessageHeader*>(data);
        return header->type;
    }
    
    template<typename T>
    static const T* parse(const uint8_t* data, size_t len) {
        if (len < sizeof(T)) {
            throw std::runtime_error("Message too short for type");
        }
        return reinterpret_cast<const T*>(data);
    }
    
    static bool validate_header(const uint8_t* data, size_t len) {
        if (len < MessageHeader::SIZE) return false;
        const MessageHeader* header = reinterpret_cast<const MessageHeader*>(data);
        return header->length <= len && header->version == 1;
    }
};

} // namespace protocol
} // namespace orderbook
