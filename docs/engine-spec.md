# Equili Matching Engine — Specification v1

| | |
| --- | --- |
| Spec version | 1.0 |
| Engine version | 1 (`equili::EngineVersion`) |
| Status | Final |
| Owner | Alexander Yermolenko |
| Last updated | 2026-12-27 |

This document defines what the engine core does: the commands it accepts, the events it emits and every rule in between. It is the source of truth for the reference engine, the optimized engine and the scenario tests. How the engine is built (threads, journal files, networking) belongs to the architecture plan, not here.

The key words MUST, MUST NOT, SHOULD and MAY are used as described in RFC 2119.

## Contents

1. [Scope](#1-scope)
2. [Model](#2-model)
3. [Types, units and arithmetic](#3-types-units-and-arithmetic)
4. [Configuration](#4-configuration)
5. [State](#5-state)
6. [Commands](#6-commands)
7. [Processing a command](#7-processing-a-command)
8. [Order entry](#8-order-entry)
9. [Matching](#9-matching)
10. [Balances, locks and fees](#10-balances-locks-and-fees)
11. [Cancels, expiry, withdrawals and chain events](#11-cancels-expiry-withdrawals-and-chain-events)
12. [Events](#12-events)
13. [Determinism rules](#13-determinism-rules)
14. [Fatal errors](#14-fatal-errors)
15. [Scenario file format](#15-scenario-file-format)
16. [Worked example](#16-worked-example)
17. [Out of scope for v1](#17-out-of-scope-for-v1)
18. [Open items](#18-open-items)

## 1. Scope

In scope: the behaviour of the core library, meaning its state, the commands that change it, the events it emits, matching and balance accounting.

Out of scope, handled by other components:

- Authentication and EIP-712 signature verification (gateway).
- Converting decimal strings into ticks, lots and atoms, and rejecting values off the grid (gateway).
- Reading the vault contract and confirming chain events (indexer).
- Submitting trades and withdrawals on-chain (settlement service).
- Journal, snapshot and network formats (Phase 4 and Phase 6).

The engine trusts its input. Commands reach it only through the sequencer, after the gateway or the indexer has checked where they came from.

## 2. Model

- The engine is a deterministic state machine. It consumes one ordered stream of commands and, for each command, emits an ordered list of events.
- The same command stream MUST produce a byte-identical event stream on any machine and in any compliant implementation, reference or optimized.
- The engine has no clock, no randomness and no I/O. Time enters only as a command field.
- One engine instance owns every market and every balance.

## 3. Types, units and arithmetic

### 3.1 Types

| Name | Representation | Meaning |
| --- | --- | --- |
| Address | 20 bytes | EVM address; identifies an account |
| AssetId | uint16, ≥ 1 | A listed token |
| MarketId | uint16, ≥ 1 | A base/quote pair |
| OrderId | uint64, ≥ 1 | Assigned by the engine: 1, 2, 3 … in acceptance order |
| TradeId | uint64, ≥ 1 | Assigned by the engine: 1, 2, 3 … in execution order |
| WithdrawalId | uint64, ≥ 1 | Assigned by the engine: 1, 2, 3 … in approval order |
| ChainEventId | uint64, ≥ 1 | Assigned by the vault contract (§11.4) |
| Seq | uint64, ≥ 1 | Command sequence number, assigned by the sequencer |
| Time | int64 | Milliseconds since the Unix epoch |
| Price | int64 | A count of ticks |
| Quantity | int64 | A count of lots |
| Amount | uint128 | A count of atoms, the token's smallest on-chain unit |
| Bps | uint16 | Basis points; 1 bps = 0.01 % |
| Hash | 32 bytes | EIP-712 order digest; opaque to the engine |

Identifiers are never reused.

### 3.2 Market units

Each market defines:

- **lotSize**: base atoms per lot.
- **tickSize**: quote atoms per whole base token, per tick.
- **k**, the unit factor: lotSize × tickSize / 10^baseDecimals. It MUST be a whole number between 1 and 10^12, so every notional is an exact number of quote atoms.

### 3.3 Formulas

For a price p in ticks, a quantity q in lots and a fee rate r in bps:

| Formula | Definition | Unit |
| --- | --- | --- |
| Notional(p, q) | p × q × k | quote atoms |
| BaseAmount(q) | q × lotSize | base atoms |
| Fee(n, r) | ⌊n × r / 10,000⌋ | quote atoms |
| BuyLock(p, q, m) | Notional(p, q) + Fee(Notional(p, q), m) | quote atoms |
| SellLock(q) | BaseAmount(q) | base atoms |

In BuyLock, m is the order's maxFeeBps.

### 3.4 Arithmetic rules

- All arithmetic is integer. The only divisions are in Fee and in k, and they round down.
- p × q is computed in int64. Market limits guarantee maxPrice × maxQuantity ≤ 10^18, below int64's 9.2 × 10^18.
- Notionals, amounts and fees are computed in uint128. With k ≤ 10^12 a notional is at most 10^30, far below 2^128.
- No floating point anywhere: not in the engine, not in its configuration, not in test expectations.

## 4. Configuration

Configuration enters only through commands (Init and the admin commands), so a replay rebuilds it exactly.

### 4.1 Engine parameters (Init)

| Parameter | Type | Meaning |
| --- | --- | --- |
| engineVersion | uint32 | MUST equal the engine's EngineVersion |
| feeAccount | Address | Receives every fee |
| expiryMarginMs | Time | An order stops matching this long before its signed expiry; ≥ 0 |
| maxOrderLifetimeMs | Time | Largest allowed expiresAt − T at entry; ≥ 1 |
| maxOpenOrders | uint32 | Most resting orders one account may have, all markets together; ≥ 1 |

These parameters cannot change after Init in v1.

### 4.2 Assets (AddAsset)

| Field | Type | Rule |
| --- | --- | --- |
| assetId | AssetId | Not already used |
| symbol | ASCII, 1–16 characters | Letters, digits, `.`, `-` and `_` |
| decimals | uint8 | 0–36 |

### 4.3 Markets (AddMarket)

| Field | Type | Rule |
| --- | --- | --- |
| marketId | MarketId | Not already used |
| baseAsset, quoteAsset | AssetId | Both listed and different |
| lotSize, tickSize | Amount | ≥ 1; k whole and 1 ≤ k ≤ 10^12 |
| minQuantity, maxQuantity | Quantity | 1 ≤ min ≤ max ≤ 10^12; maxQuantity × lotSize ≤ 2^128 − 1 |
| minPrice, maxPrice | Price | 1 ≤ min ≤ max; maxPrice × maxQuantity ≤ 10^18 |
| takerFeeBps, makerFeeBps | Bps | 0–1,000 |

A new market starts Halted. The operator opens it with SetMarketStatus.

### 4.4 Standard fixture

Scenario files load this configuration with `fixture standard`.

| Item | Value |
| --- | --- |
| Init | engineVersion 1, feeAccount FEE, expiryMarginMs 60,000, maxOrderLifetimeMs 2,592,000,000 (30 days), maxOpenOrders 1,000 |
| Asset 1 | ETH, 18 decimals |
| Asset 2 | USDC, 6 decimals |
| Asset 3 | BTC, 8 decimals |
| Market 1 | ETH/USDC: lot 0.0001 ETH (10^14 atoms), tick 0.01 USDC (10^4 atoms), k = 1, quantity 1 to 10^9 lots, price 1 to 10^9 ticks, taker 10 bps, maker 0 bps, Open |
| Market 2 | BTC/USDC: lot 0.0001 BTC (10^4 atoms), tick 0.01 USDC (10^4 atoms), k = 1, quantity 1 to 10^9 lots, price 1 to 10^9 ticks, taker 10 bps, maker 0 bps, Open |

## 5. State

| Item | Contents |
| --- | --- |
| Clock and counters | Engine time T, last seq, last chainEventId, next OrderId, next TradeId, next WithdrawalId |
| Accounts | Address → per asset: available and locked (Amount). Created by the first Deposit to an address; the fee account is created by Init. Never deleted. |
| Assets and markets | The configuration of §4, plus each market's status (Open or Halted) |
| Order book | Per market, two sides. Bids sorted by price descending, asks ascending. Each price level is a FIFO queue of resting orders in acceptance order. |
| Resting order | orderId, account, marketId, side, timeInForce, price, quantity, remaining, filled, maxFeeBps, expiresAt, orderHash, clientOrderId, locked (Amount) |
| Seen hashes | orderHash → expiresAt for every accepted or chain-cancelled order, kept until T ≥ expiresAt |
| Expiry queue | Resting orders keyed by (expiresAt − expiryMarginMs, orderId) |

Only Gtc and PostOnly orders rest. Ioc and Fok orders finish within the command that created them.

## 6. Commands

Every command carries a header: seq, timestamp (Time) and type.

| Command | Sent by | Fields |
| --- | --- | --- |
| Init | Operator | engineVersion, feeAccount, expiryMarginMs, maxOrderLifetimeMs, maxOpenOrders |
| AddAsset | Operator | assetId, symbol, decimals |
| AddMarket | Operator | marketId, baseAsset, quoteAsset, lotSize, tickSize, minQuantity, maxQuantity, minPrice, maxPrice, takerFeeBps, makerFeeBps |
| SetMarketStatus | Operator | marketId, status (Open or Halted) |
| SetMarketFees | Operator | marketId, takerFeeBps, makerFeeBps |
| Deposit | Indexer | chainEventId, account, assetId, amount |
| ChainCancel | Indexer | chainEventId, account, orderHash, expiresAt |
| ChainWithdrawal | Indexer | chainEventId, account, assetId, amount |
| NewOrder | Gateway | account, marketId, side, timeInForce, price, quantity, maxFeeBps, expiresAt, orderHash, clientOrderId |
| CancelOrder | Gateway | account, orderId |
| CancelAll | Gateway | account, marketId (0 means every market) |
| WithdrawRequest | Gateway | account, assetId, amount, requestId |
| TimeAdvance | Sequencer | none |

- side is Buy or Sell. timeInForce is Gtc, Ioc, Fok or PostOnly.
- A market order is an Ioc order whose price is the worst price the client accepts.
- clientOrderId and requestId (uint64) are chosen by the client and echoed in events; the engine does not check them for uniqueness.
- The sequencer sends TimeAdvance when no other command has arrived for a while (100 ms is a sensible interval), so expiry does not wait for traffic.

## 7. Processing a command

For every command, in this order:

1. seq MUST equal the last seq + 1; the first command has seq 1. Otherwise: fatal.
2. The first command MUST be Init, and Init MUST NOT appear again. Otherwise: fatal.
3. timestamp MUST be ≥ T. Otherwise: fatal. Then T := timestamp.
4. Run the expiry sweep (§11.2).
5. Apply the command (§8 to §11).
6. Emit LevelChanged and BalanceChanged events (§12.3).

Every event produced in steps 4 to 6 carries the command's seq.

An admin command that breaks a rule of §4 changes nothing and emits AdminRejected with one of: DuplicateAsset, InvalidAsset, DuplicateMarket, UnknownAsset, InvalidMarket, UnknownMarket. An Init that breaks a rule of §4.1 is fatal.

## 8. Order entry

### 8.1 Validation

Checks run in this order. The first failure rejects the order with OrderRejected and that reason. A rejected order changes no state.

| # | Check | Reason |
| --- | --- | --- |
| 1 | The market exists | UnknownMarket |
| 2 | The market is Open | MarketHalted |
| 3 | The account exists | UnknownAccount |
| 4 | minPrice ≤ price ≤ maxPrice | InvalidPrice |
| 5 | minQuantity ≤ quantity ≤ maxQuantity | InvalidQuantity |
| 6 | maxFeeBps ≥ the market's takerFeeBps | FeeLimitTooLow |
| 7 | maxFeeBps ≤ 1,000 | FeeLimitTooHigh |
| 8 | expiresAt − expiryMarginMs > T | Expired |
| 9 | expiresAt − T ≤ maxOrderLifetimeMs | ExpiryTooFar |
| 10 | orderHash is not in seen hashes | DuplicateOrder |
| 11 | For Gtc and PostOnly: the account has fewer than maxOpenOrders resting orders | TooManyOpenOrders |
| 12 | available ≥ the lock: BuyLock(price, quantity, maxFeeBps) in quote, or SellLock(quantity) in base | InsufficientBalance |
| 13 | For PostOnly: the order does not cross the best opposite price (§9.2) | PostOnlyWouldTake |
| 14 | For Fok: the fillable quantity (§9.4) ≥ quantity | FokNotFillable |

Rejected orders do not enter seen hashes, so a client may fix the cause (for example, deposit more) and resend the same signed order.

### 8.2 Acceptance

An order that passes every check:

1. Gets orderId := next OrderId.
2. Moves its lock from available to locked and records that amount as the order's locked.
3. Enters seen hashes with its expiresAt.
4. Emits OrderAccepted.
5. Matches against the book (§9).
6. Finishes by the first rule that applies:
    - remaining = 0: OrderDone(Filled).
    - Matching stopped for self-trade prevention: OrderDone(SelfTradePrevented).
    - Gtc or PostOnly: rests (§8.3) and emits OrderRested.
    - Ioc: OrderDone(IocRemainderCancelled).

A Fok order never reaches the last two rules, because check 14 guarantees a complete fill.

When an order finishes with OrderDone, its remaining lock returns to available.

### 8.3 Resting

A resting order joins the tail of its price level, creating the level if needed, and enters the expiry queue. Its lock is cut to exactly the requirement for its remaining quantity (§10.2), and the excess returns to available.

## 9. Matching

### 9.1 Priority

Price first: the best price trades first. Then time: at equal price, the lower orderId trades first.

### 9.2 Crossing

A buy at price p crosses an ask level at price a when a ≤ p. A sell at price p crosses a bid level at price b when b ≥ p.

### 9.3 Matching loop

While the incoming order (the taker) has remaining > 0 and the best opposite level crosses:

1. The maker is the oldest order at the best opposite level.
2. If the maker's account equals the taker's account, matching stops (self-trade prevention). The maker is untouched.
3. q := min(taker remaining, maker remaining). The trade executes at the maker's price.
4. Settle the fill (§10.3) and emit Trade.
5. If the maker's remaining is 0: remove it from its level, emit OrderDone(maker, Filled) and return its remaining lock to available.
6. Remove the level if it holds no orders.

Fills made before a self-trade stop stand.

### 9.4 Fillable quantity for Fok

Walk the opposite side in priority order across crossing levels and sum the makers' remaining quantities. Stop at the first maker that belongs to the taker's account, because matching would stop there too.

### 9.5 Post-only

A PostOnly order is rejected if its price crosses the best opposite level, whoever owns the orders there. It is never re-priced.

## 10. Balances, locks and fees

### 10.1 Balances

Each (account, asset) pair holds an available and a locked amount, both ≥ 0. Deposits credit available; withdrawals debit available. Only order acceptance moves funds from available to locked.

### 10.2 Lock requirement

The requirement of a resting order with remaining quantity r is:

- Buy: BuyLock(price, r, maxFeeBps), in the quote asset.
- Sell: SellLock(r), in the base asset.

After every command:

- every resting order's locked equals its requirement, and
- every account's locked balance in an asset equals the sum of its resting orders' requirements in that asset.

### 10.3 Settling a fill

For a fill of quantity q at the maker's price p:

1. N := Notional(p, q).
2. Fee rates are capped by what each side signed: taker rate := min(market takerFeeBps, taker maxFeeBps); maker rate := min(market makerFeeBps, maker maxFeeBps).
3. takerFee := Fee(N, taker rate); makerFee := Fee(N, maker rate).
4. The buyer pays N plus its own fee out of its order's locked quote and receives BaseAmount(q) into available base.
5. The seller hands over BaseAmount(q) out of its order's locked base and receives N minus its own fee into available quote.
6. The fee account receives takerFee + makerFee into available quote.
7. If the maker is a buy order, its lock is cut to the requirement for its new remaining quantity and the excess returns to available.

Fees are always charged in the quote asset. Fee rates are read at the time of the fill, so SetMarketFees also applies to resting orders, but never above their signed maxFeeBps.

### 10.4 Why locks always suffice (informative)

A buy locks at its limit price and at its signed fee cap. Fills happen at prices no worse than the limit and at fee rates no higher than the cap, and ⌊a⌋ + ⌊b⌋ ≤ ⌊a + b⌋. So the charges of all fills never exceed the lock taken at entry, and cutting a lock to its requirement never goes below zero. An implementation that finds a lock shortfall has a bug and MUST treat it as fatal.

### 10.5 Conservation

For every asset, the sum over all accounts (fee account included) of available + locked equals the total of credited deposits minus approved withdrawals.

## 11. Cancels, expiry, withdrawals and chain events

### 11.1 CancelOrder and CancelAll

CancelOrder removes the resting order with that orderId if it belongs to the account, emits OrderDone(Cancelled) and returns its lock. Otherwise it emits CancelRejected(UnknownOrder); a missing order and someone else's order look the same.

CancelAll cancels every resting order of the account, in one market or in all markets when marketId is 0, in ascending orderId order. It emits one OrderDone(Cancelled) per order, then CancelAllDone with the count. It is never rejected.

Cancels work while a market is Halted.

### 11.2 Expiry

An order's effective expiry is expiresAt − expiryMarginMs. At step 4 of every command:

1. Every resting order with effective expiry ≤ T is removed, in ascending (effective expiry, orderId) order. Each emits OrderDone(Expired) and returns its lock.
2. Seen hashes with expiresAt ≤ T are dropped. This emits nothing.

### 11.3 WithdrawRequest

Checks run in order: the account exists (UnknownAccount), the asset exists (UnknownAsset), amount ≥ 1 (InvalidAmount), available ≥ amount (InsufficientBalance). A failure emits WithdrawalRejected.

On success, available decreases by amount and the engine emits WithdrawalApproved with the next WithdrawalId and forced = false. The settlement service executes approved withdrawals on-chain in WithdrawalId order, after every earlier trade.

### 11.4 Chain events

Deposit, ChainCancel and ChainWithdrawal carry a chainEventId that the vault contract assigns in on-chain order, with one counter shared by all three. chainEventId MUST equal the last chainEventId + 1, starting at 1. Otherwise: fatal. The engine never skips a chain event.

- **Deposit.** Creates the account if it does not exist, adds amount to available and emits DepositCredited. An unknown asset or an amount of 0 is fatal, because the vault accepts only listed assets and positive amounts.
- **ChainCancel.** Records orderHash in seen hashes with the given expiresAt, keeping the later expiry if the hash is already there. If a resting order with that hash belongs to the account, it is removed with OrderDone(ChainCancelled) and its lock returns. Emits ChainCancelApplied with that orderId, or 0 if there was none.
- **ChainWithdrawal** (forced exit). Cancels every resting order of the account in all markets, in ascending orderId order, each with OrderDone(ForcedExit). Then approves min(amount, available) of the asset and emits WithdrawalApproved with forced = true. An account that does not exist gets an approval of 0. An unknown asset is fatal.

## 12. Events

### 12.1 Catalogue

| Event | Fields |
| --- | --- |
| Initialized | engineVersion |
| AssetAdded | assetId, symbol, decimals |
| MarketAdded | every field of AddMarket |
| MarketStatusChanged | marketId, status |
| MarketFeesChanged | marketId, takerFeeBps, makerFeeBps |
| AdminRejected | commandType, reason |
| OrderAccepted | orderId, account, marketId, side, timeInForce, price, quantity, maxFeeBps, expiresAt, orderHash, clientOrderId |
| OrderRejected | account, marketId, orderHash, clientOrderId, reason |
| Trade | tradeId, marketId, price, quantity, quoteAmount, takerSide, makerOrderId, takerOrderId, makerAccount, takerAccount, makerFee, takerFee, makerOrderHash, takerOrderHash |
| OrderRested | orderId, price, remaining |
| OrderDone | orderId, account, marketId, reason, filled, remaining |
| CancelRejected | account, orderId, reason |
| CancelAllDone | account, marketId, cancelledCount |
| DepositCredited | chainEventId, account, assetId, amount |
| ChainCancelApplied | chainEventId, account, orderHash, cancelledOrderId |
| WithdrawalApproved | withdrawalId, account, assetId, amount, forced |
| WithdrawalRejected | account, assetId, amount, requestId, reason |
| LevelChanged | marketId, side, price, totalQuantity, orderCount |
| BalanceChanged | account, assetId, available, locked |

- In Trade, quoteAmount is the notional N of §10.3.
- In OrderDone, filled is the total quantity the order traded and remaining is the quantity cancelled with it.
- Every accepted order gets exactly one OrderDone, either in the command that accepted it or later.
- Init emits Initialized. AddAsset, AddMarket, SetMarketStatus and SetMarketFees emit their matching event, or AdminRejected.

OrderDone reasons: Filled, Cancelled, Expired, IocRemainderCancelled, SelfTradePrevented, ChainCancelled, ForcedExit.

Reject reasons: UnknownMarket, MarketHalted, UnknownAccount, UnknownAsset, InvalidPrice, InvalidQuantity, InvalidAmount, FeeLimitTooLow, FeeLimitTooHigh, Expired, ExpiryTooFar, DuplicateOrder, TooManyOpenOrders, InsufficientBalance, PostOnlyWouldTake, FokNotFillable, UnknownOrder, DuplicateAsset, InvalidAsset, DuplicateMarket, InvalidMarket.

### 12.2 Order of events within a command

1. Expiry sweep: OrderDone(Expired), in sweep order.
2. The command's own events, in the order the rules of §8 to §11 produce them.
3. LevelChanged for every price level whose (totalQuantity, orderCount) differs from its value before the command. A removed level reports 0 and 0. Sorted by marketId, then bids before asks, then best price first.
4. BalanceChanged for every (account, asset) whose (available, locked) differs from its value before the command. Sorted by account address (bytes, ascending), then assetId.

A level or balance that changed and changed back within one command emits nothing.

A consumer that applies every LevelChanged in order holds the exact aggregated (L2) book.

## 13. Determinism rules

An implementation:

- MUST NOT read the wall clock, random sources, environment variables, files or the network.
- MUST NOT let output depend on hash-container iteration order, pointer values or memory addresses.
- MUST use integer arithmetic only.
- MUST emit the same events as every other compliant implementation for the same commands; differential tests compare the reference and optimized engines byte for byte.
- MUST, once snapshots exist (Phase 4), restore FIFO order, seen hashes, the expiry queue, all counters, T, the last seq and the last chainEventId.

## 14. Fatal errors

On a fatal error the engine stops and emits nothing more. The operator investigates; a fatal error is never skipped.

- seq not equal to the last seq + 1.
- First command not Init, or a second Init.
- Init.engineVersion different from EngineVersion, or an Init parameter outside §4.1.
- timestamp lower than T.
- chainEventId not equal to the last chainEventId + 1.
- Deposit or ChainWithdrawal for an unknown asset; Deposit with an amount of 0.
- An arithmetic result outside its type.
- A broken invariant, such as a lock shortfall (§10.4).

## 15. Scenario file format

Scenario files (`tests/scenarios/**/*.scn`) are executable examples of this spec. The scenario runner turns each statement into commands, collects the events and compares them with the expectations.

### 15.1 Syntax

- UTF-8, one statement per line; `#` starts a comment.
- Prices and quantities are decimals in the market's units (3150.25, 2.5). The runner converts them to ticks and lots and rejects the file if a value is off the grid.
- Amounts are decimals in the asset's units (10000 USDC).
- Accounts are labels (A, B, MM1). The runner maps them to addresses 0x00…01, 0x00…02 and so on in order of first use. FEE is the fee account, address 0xFF…FF.
- `as=<label>` names an order. Its orderHash is the label's ASCII bytes, zero-padded to 32 bytes, unless `hash=<label>` reuses another order's hash.
- Time starts at 0, and every command uses the current time.

### 15.2 Statements that send commands

| Statement | Command |
| --- | --- |
| `fixture standard` | Init, AddAsset ×3, AddMarket ×2, SetMarketStatus ×2 (§4.4); their events are not compared |
| `deposit <acct> <asset> <amount>` | Deposit with the next chainEventId |
| `withdraw <acct> <asset> <amount>` | WithdrawRequest |
| `order <acct> <buy\|sell> <price> <qty> <gtc\|ioc\|fok\|post-only> [options]` | NewOrder |
| `cancel <acct> <order>` | CancelOrder |
| `cancel-all <acct> [market]` | CancelAll |
| `chain-cancel <acct> <order>` | ChainCancel with that order's hash and expiry |
| `chain-withdraw <acct> <asset> <amount>` | ChainWithdrawal |
| `halt <market>`, `open <market>` | SetMarketStatus |
| `fees <market> taker=<bps> maker=<bps>` | SetMarketFees |
| `advance <ms>` | Moves time forward, then TimeAdvance |

Order options: `market=<symbol>` (default ETH/USDC), `as=<label>`, `maxfee=<bps>` (default: the market's taker fee), `expires=<ms>` (relative to the current time, default 86,400,000), `hash=<label>`, `cid=<n>` (default 0).

Other statements: `scenario "<title>"`, `time <ms>` (sets the time for later commands; it may not decrease), `check +levels` and `check +balances`.

### 15.3 Expectations

After each command, the `expect` lines that follow it MUST match that command's events one for one, in order. Events of unchecked kinds are skipped. By default every kind is checked except LevelChanged and BalanceChanged; `check +levels` and `check +balances` switch those on for the rest of the file. A field left out of an expect line is not compared.

| Expect line | Event |
| --- | --- |
| `expect accepted <order>` | OrderAccepted |
| `expect rejected <order> <Reason>` | OrderRejected |
| `expect trade <price> <qty> maker=<order> taker=<order> [maker-fee=<amount>] [taker-fee=<amount>]` | Trade |
| `expect rested <order> <price> <remaining>` | OrderRested |
| `expect done <order> <Reason> [filled=<qty>]` | OrderDone |
| `expect cancel-rejected <order>` | CancelRejected |
| `expect cancel-all-done <acct> <count>` | CancelAllDone |
| `expect deposit <acct> <asset> <amount>` | DepositCredited |
| `expect chain-cancel <acct> <order\|none>` | ChainCancelApplied |
| `expect withdrawal <acct> <asset> <amount> [forced]` | WithdrawalApproved |
| `expect withdrawal-rejected <acct> <Reason>` | WithdrawalRejected |
| `expect market-status <market> <Open\|Halted>` | MarketStatusChanged |
| `expect market-fees <market> taker=<bps> maker=<bps>` | MarketFeesChanged |
| `expect level <market> <bid\|ask> <price> qty=<qty> orders=<n>` | LevelChanged |
| `expect balance <acct> <asset> available=<amount> locked=<amount>` | BalanceChanged |

### 15.4 Assertions

Assertions read state through the engine's read-only query interface. They send no command and never appear in a journal.

| Assertion | Checks |
| --- | --- |
| `assert balance <acct> <asset> available=<amount> locked=<amount>` | One balance |
| `assert level <market> <bid\|ask> <price> qty=<qty> orders=<n>` | One price level |
| `assert empty <market> <bid\|ask>` | The side has no levels |

## 16. Worked example

Fixture standard, ETH/USDC: k = 1, taker fee 10 bps, maker fee 0. Every order uses the default maxFeeBps of 10.

| Step | What happens | Numbers |
| --- | --- | --- |
| 1 | A deposits 10,000 USDC; B deposits 5 ETH | — |
| 2 | B sells 2.0 ETH at 3,150.25, Gtc | No bids, so it rests; B locks 2.0 ETH |
| 3 | A buys 2.5 ETH at 3,151.00, Gtc | Lock = 25,000 lots × 315,100 ticks = 7,877,500,000 atoms, plus fee 7,877,500: 7,885,377,500 atoms (7,885.3775 USDC) |
| 4 | Fill of 2.0 ETH at the maker's 3,150.25 | N = 20,000 × 315,025 = 6,300,500,000 atoms (6,300.5 USDC); taker fee 6,300,500 (6.3005 USDC); maker fee 0 |
| 5 | A's remaining 0.5 ETH rests at 3,151.00 | Requirement = 1,575,500,000 + 1,575,500 = 1,577,075,500 atoms (1,577.0755 USDC); the excess 1,501,500 (1.5015 USDC) returns to available |

Final balances:

| Account | Asset | Available | Locked |
| --- | --- | --- | --- |
| A | USDC | 2,116.124 | 1,577.0755 |
| A | ETH | 2.0 | 0 |
| B | USDC | 6,300.5 | 0 |
| B | ETH | 3.0 | 0 |
| FEE | USDC | 6.3005 | 0 |

USDC: 2,116.124 + 1,577.0755 + 6,300.5 + 6.3005 = 10,000. ETH: 2.0 + 3.0 = 5. Both match the deposits (§10.5).

The same example as a scenario file, `tests/scenarios/basics/partial_fill_rests.scn`:

```text
scenario "Partial fill, remainder rests"
fixture standard

deposit A USDC 10000
expect  deposit A USDC 10000
deposit B ETH 5
expect  deposit B ETH 5

order   B sell 3150.25 2.0 gtc as=b1
expect  accepted b1
expect  rested b1 3150.25 2.0

order   A buy 3151.00 2.5 gtc as=a1
expect  accepted a1
expect  trade 3150.25 2.0 maker=b1 taker=a1 maker-fee=0 taker-fee=6.3005
expect  done b1 Filled filled=2.0
expect  rested a1 3151.00 0.5

assert  balance A USDC available=2116.124 locked=1577.0755
assert  balance A ETH available=2.0 locked=0
assert  balance B USDC available=6300.5 locked=0
assert  balance B ETH available=3.0 locked=0
assert  balance FEE USDC available=6.3005 locked=0
assert  level ETH/USDC bid 3151.00 qty=0.5 orders=1
assert  empty ETH/USDC ask
```

## 17. Out of scope for v1

- Stop, iceberg and amend orders (amend is a cancel plus a new signed order).
- Maker rebates (negative fees) and per-account fee tiers.
- Self-trade modes other than cancelling the incoming order.
- Auctions, circuit breakers, and cancelling resting orders when a market halts.
- Changing Init parameters after start.
- Sharding markets across engine threads.

## 18. Open items

These depend on the vault contract and are settled together with it:

1. The vault emits chainEventId: one counter across deposits, on-chain cancels and forced withdrawals (§11.4).
2. An on-chain cancel takes the full signed order, so its event can carry expiresAt (§11.4).
3. The forced-exit delay, and how the settlement service finishes pending trades before it ends.
4. The EIP-712 order layout carries the same integers as NewOrder: marketId, side, price, quantity, maxFeeBps, expiresAt, plus a nonce.
5. Whether timeInForce is part of the signed order.
