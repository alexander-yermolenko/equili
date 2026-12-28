# Equili

[![CI](https://github.com/alexander-yermolenko/equili/actions/workflows/ci.yml/badge.svg)](https://github.com/alexander-yermolenko/equili/actions/workflows/ci.yml)

Equili is a hybrid crypto exchange, split into two parts. A C++ engine on a server matches the orders, so trading doesn't wait for the blockchain. A smart contract, the vault, will hold the money and accept only trades that both sides have signed. So a dishonest operator could refuse to trade, but couldn't take anyone's money.

**The matching engine is ready and tested, and it's what this repository holds today.** The vault comes next, so the exchange isn't running yet.

| Part | What it does | Status |
| --- | --- | --- |
| **Matching engine**, C++23 | Keeps the order books, matches orders, counts balances and fees, recovers after a crash | Ready |
| **Vault**, Solidity | Holds the money and checks the signatures on every trade | Next |
| **Server** | Takes signed orders, runs the engine, sends the trades to the vault | Planned |
| **Web page** | Deposit, trade and withdraw, first on a test network | Planned |

Equili hasn't been audited, so don't use it with real money.

## How a trade will work

1. You deposit money into the vault.
2. You sign an order in your wallet and send it to the server.
3. The engine matches it with other orders in memory.
4. The server sends the trade to the vault. The vault checks both signatures and moves the money.
5. If the server ever goes silent, you can take your money out of the vault without it, after a delay.

## What the engine can do

- **Order books** with price-time priority, one per market. Cancelling an order never searches the queue: the book remembers where each order sits.
- **Order types:** GTC, IOC, FOK and post-only, each with an expiry time. Two orders of the same account never trade with each other.
- **Balances** with available and locked amounts, maker and taker fees, deposits and withdrawals.
- **Exact numbers only.** Prices are whole ticks, quantities are whole lots, and money is a 128-bit integer. There is no floating point in the engine.
- **Crash recovery** from a journal with checksums, and from snapshots.
- **Market data:** after every command, the engine reports each price level and each balance that changed.
- **Speed:** about 780,000 commands per second on one thread, in memory. [How I measured it](#speed).

## How the engine works

```text
command ─► Sequencer ─► journal on disk ─► MatchingEngine ─► events
                                            ├─ OrderBook   one per market
                                            └─ Ledger      all balances
```

The engine runs on one thread and never reads a clock or a random number. Time comes in with each command. So the same commands always give the same events, and replaying the journal rebuilds the engine exactly.

| File in `engine/` | What's in it |
| --- | --- |
| `order_book` | Price levels, the queue at each price, adding and cancelling |
| `matching_engine` | Checks on new orders, matching, expiry, deposits and withdrawals |
| `ledger` | Every account's available and locked amounts |
| `units.hpp` | Conversion between ticks, lots and money, and the fee formula |
| `codec` | Commands as bytes and back |
| `journal` | The journal file: checksums, fsync, and what to do with a damaged file |
| `snapshot` | The engine's whole state as bytes and back |
| `sequencer` | Numbers the commands, writes the journal, restarts after a crash |

The exact rules are in [docs/engine-spec.md](docs/engine-spec.md).

**Some design choices**

- **Write first, apply second.** A command is on disk before the engine sees it. After a crash, nothing that anyone was told about can be missing.
- **A half-written last record is normal, damage in the middle is not.** The first happens when the power goes out, so it's cut off and the engine carries on. The second stops the engine, because a person has to look at it.
- **A snapshot appears whole or not at all.** It's written to a temporary file, synced and only then renamed, so a crash can't leave half a snapshot behind.
- **The engine stops rather than guess.** If a balance would go wrong, or a command is missing, it ends with an error instead of continuing with bad numbers.

## Speed

| Benchmark | What it does | Commands per second |
| --- | --- | ---: |
| `Mix` | 200,000 random commands from 100 accounts: 50% GTC orders, 40% cancels and 10% IOC orders. They make 9,984 trades | 780,000 |
| `PlaceAndCancel` | Adds an order to a book that holds 100,000 others, then cancels it | 1,840,000 |
| `Trade` | Adds a sell order, then a buy order that takes it | 1,010,000 |

- **This is the engine in memory, without the journal.** With the journal, every command also waits for the disk, and that's much slower for now.
- **More orders in the book don't slow it down.** `PlaceAndCancel` is as fast with 100,000 orders as with 100, on the same 100 price levels.
- **The setup:** one thread of an Intel Core Ultra 7 155U laptop, GCC 14.2 with `-O3`. The numbers are rounded, and `Mix` is the median of five runs.

## An example

The tests are small scripts. In this one, A starts with 10,000 USDC, and B sells 2 ETH at 3150.25. A wants 2.5 ETH and pays at most 3151.00. So A gets B's 2 ETH at B's price, and an order for the last 0.5 waits in the book:

```text
order   B sell 3150.25 2.0 gtc as=b1
expect  accepted b1
expect  rested b1 3150.25 2.0

order   A buy 3151.00 2.5 gtc as=a1
expect  accepted a1
expect  trade 3150.25 2.0 maker=b1 taker=a1 maker-fee=0 taker-fee=6.3005
expect  done b1 Filled filled=2.0
expect  rested a1 3151.00 0.5

assert  balance A USDC available=2116.124 locked=1577.0755
```

The full script is [partial_fill_rests.scn](tests/scenarios/basics/partial_fill_rests.scn).

## Build and test

You need Linux, CMake 3.20 or newer, Ninja, and GCC 13 or Clang 18 or newer.

```bash
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

This is a debug build with AddressSanitizer and UndefinedBehaviorSanitizer. To run one script:

```bash
./build/run_scenarios tests/scenarios/basics/partial_fill_rests.scn
```

The benchmark needs a fast build and the Google Benchmark library (`sudo apt install libbenchmark-dev`):

```bash
cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release -DEQUILI_SANITIZE=OFF
cmake --build build-release
./build-release/engine_bench
```

**What the tests check**

- 23 scripts like the one above. After every command, the runner also checks that no money appeared or vanished, that locked amounts match the open orders, and that a copy of the engine restored from a snapshot does the same as the original. At the end it restarts the engine from the journal, then from a snapshot, and compares everything.
- 277 unit checks. They cover damaged and cut-off files, the largest possible numbers, and the errors that must stop the engine.

## License

© 2026 Alexander Yermolenko. All rights reserved. You're welcome to read the code. Please ask me before you copy or reuse it.
