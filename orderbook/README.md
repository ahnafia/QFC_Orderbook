# Low Latency OrderBook - Quant Trading Competition Platform

A high-performance order book and matching engine in C++ designed for quantitative trading competitions.

## Features

- **Low Latency Matching Engine**: Sub-microsecond order matching with price-time priority
- **Multiple Order Types**: Limit, Market, IOC (Immediate or Cancel), FOK (Fill or Kill), GTC
- **Multi-Symbol Support**: Trade multiple instruments simultaneously
- **TCP Server**: Binary protocol for efficient communication
- **Competition Features**: PnL tracking, leaderboard, trader authentication
- **Benchmarking Tools**: Measure and optimize latency

## Performance

Typical benchmark results (Intel i7, Release build):

| Operation | Mean Latency | P99 Latency | Throughput |
|-----------|-------------|-------------|------------|
| Order Submission | ~0.5 μs | ~2 μs | >2M ops/sec |
| Order Cancellation | ~0.3 μs | ~1 μs | >3M ops/sec |
| Order Matching | ~1 μs | ~3 μs | >1M ops/sec |

## Building

```bash
# Create build directory
mkdir build && cd build

# Configure (Release mode for performance)
cmake -DCMAKE_BUILD_TYPE=Release ..

# Build
make -j$(nproc)

# Run tests
./orderbook_tests

# Run benchmarks
./benchmark_runner
```

## Running the Competition Server

```bash
# Start with default settings
./trading_server

# Custom configuration
./trading_server --port 9000 --symbols AAPL,GOOGL,MSFT --traders traders.txt
```

### Trader Credentials File Format

```
# traders.txt
trader1,password1
trader2,password2
mm1,market_maker_password
```

## Client Integration

Competitors connect using the provided client library:

```cpp
#include "client.hpp"

using namespace orderbook;

int main() {
    TradingClient client;
    
    // Set up callbacks
    ClientCallbacks callbacks;
    callbacks.on_execution = [](const protocol::ExecutionReport& exec) {
        std::cout << "Trade: " << exec.quantity << " @ " << to_double(exec.price) << std::endl;
    };
    client.set_callbacks(callbacks);
    
    // Connect and authenticate
    client.connect("127.0.0.1", 9000);
    client.login("trader1", "password1");
    
    // Trade!
    client.buy("AAPL", to_price(150.00), 100);   // Limit buy
    client.sell_market("AAPL", 50);               // Market sell
    
    return 0;
}
```

## Protocol

The server uses a binary protocol for low latency. All messages have a common header:

```cpp
struct MessageHeader {
    uint16_t length;      // Total message length
    uint8_t type;         // Message type
    uint8_t version;      // Protocol version (1)
    uint64_t sequence;    // Sequence number
    uint64_t timestamp;   // Nanosecond timestamp
};
```

### Message Types

| Type | Value | Direction | Description |
|------|-------|-----------|-------------|
| LOGIN | 0x01 | C→S | Authentication request |
| NEW_ORDER | 0x10 | C→S | Submit new order |
| CANCEL_ORDER | 0x11 | C→S | Cancel existing order |
| ORDER_ACK | 0x90 | S→C | Order acknowledgment |
| EXECUTION | 0x92 | S→C | Trade execution report |
| MARKET_DATA | 0xA0 | S→C | Level 2 market data |

## Architecture

```
┌─────────────────────────────────────────────────────────┐
│                     Exchange                             │
│  ┌─────────────┐  ┌─────────────┐  ┌─────────────┐     │
│  │  OrderBook  │  │  OrderBook  │  │  OrderBook  │     │
│  │    AAPL     │  │    GOOGL    │  │    MSFT     │     │
│  └─────────────┘  └─────────────┘  └─────────────┘     │
│         │                │                │              │
│         └────────────────┼────────────────┘              │
│                          │                               │
│                  ┌───────▼───────┐                      │
│                  │ TradingServer │                      │
│                  └───────────────┘                      │
└─────────────────────────────────────────────────────────┘
                           │
              TCP (Binary Protocol)
                           │
    ┌──────────────────────┼──────────────────────┐
    │                      │                      │
┌───▼───┐            ┌─────▼────┐           ┌────▼────┐
│ Bot 1 │            │  Bot 2   │           │  Bot N  │
└───────┘            └──────────┘           └─────────┘
```

## Order Book Implementation

The matching engine uses:

- **std::map** for price levels (sorted by price)
- **std::list** for orders at each price level (FIFO queue)
- **std::unordered_map** for O(1) order lookup and cancellation

This provides:
- O(log N) order insertion
- O(1) order cancellation (with stored iterators)
- O(1) best bid/ask access
- O(M) matching where M = number of fills

## Competition Scoring

Traders are ranked by total PnL:
- **Realized PnL**: Profit/loss from closed positions
- **Unrealized PnL**: Mark-to-market of open positions

The leaderboard is displayed when the server stops (Ctrl+C).

## Example Strategies

### 1. Market Making (`examples/market_maker.cpp`)
Provides liquidity by quoting both sides of the book, earning the spread while managing inventory risk.

### 2. Simple Bot (`examples/example_bot.cpp`)
Basic example showing connection, authentication, and order submission.

## Files

```
orderbook/
├── CMakeLists.txt          # Build configuration
├── README.md               # This file
├── include/
│   ├── orderbook.hpp       # Core orderbook and exchange
│   ├── protocol.hpp        # Binary protocol definitions
│   ├── server.hpp          # TCP server implementation
│   ├── client.hpp          # Client library
│   └── benchmark.hpp       # Benchmarking utilities
├── src/
│   ├── orderbook.cpp       # Orderbook implementation
│   └── main.cpp            # Server main entry point
├── tests/
│   └── test_orderbook.cpp  # Unit tests
└── examples/
    ├── example_bot.cpp     # Simple trading bot
    ├── market_maker.cpp    # Market making bot
    └── benchmark_runner.cpp # Performance benchmarks
```

## Tips for Competitors

1. **Minimize latency**: Use the binary protocol directly if the client wrapper is too slow
2. **Pre-allocate memory**: Avoid allocations in the hot path
3. **Use TCP_NODELAY**: Already enabled in the client
4. **Profile your code**: Use `perf` or `vtune` to find bottlenecks
5. **Test locally first**: Run benchmarks to understand the orderbook behavior

## License

MIT License - Free to use and modify for competitions and learning.
