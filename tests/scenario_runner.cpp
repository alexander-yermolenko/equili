#include "codec.hpp"
#include "journal.hpp"
#include "matching_engine.hpp"
#include "sequencer.hpp"
#include "snapshot.hpp"
#include "units.hpp"

#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

#include <unistd.h>

namespace
{
	struct AssetInfo
	{
		equili::AssetId id{};
		int decimals{};
	};

	const std::map<std::string, AssetInfo> assetTable{{"ETH", {1, 18}}, {"USDC", {2, 6}}, {"BTC", {3, 8}}};

	constexpr equili::MarketConfig ethUsdc
	{
		.id = 1,
		.baseAsset = 1,
		.quoteAsset = 2,
		.lotSize = equili::Pow10(14), // 0.0001 ETH
		.tickSize = equili::Pow10(4), // 0.01 USDC
		.k = 1,
		.minQuantity = 1,
		.maxQuantity = 1'000'000'000,
		.minPrice = 1,
		.maxPrice = 1'000'000'000,
		.takerFeeBps = 10,
		.makerFeeBps = 0
	};

	constexpr equili::MarketConfig btcUsdc
	{
		.id = 2,
		.baseAsset = 3,
		.quoteAsset = 2,
		.lotSize = equili::Pow10(4), // 0.0001 BTC
		.tickSize = equili::Pow10(4), // 0.01 USDC
		.k = 1,
		.minQuantity = 1,
		.maxQuantity = 1'000'000'000,
		.minPrice = 1,
		.maxPrice = 1'000'000'000,
		.takerFeeBps = 10,
		.makerFeeBps = 0
	};

	const std::map<std::string, equili::MarketConfig> marketTable{{"ETH/USDC", ethUsdc}, {"BTC/USDC", btcUsdc}};

	equili::AddMarket Listing(equili::MarketConfig market) // k isn't a field of AddMarket (spec 6), so the command leaves it 0 and the engine works it out
	{
		market.k = 0;
		return equili::AddMarket{.market = market};
	}

	const AssetInfo& Asset(const std::string& symbol)
	{
		const auto found{assetTable.find(symbol)};
		if (found == assetTable.end()) throw std::runtime_error{"unknown asset " + symbol};
		return found->second;
	}

	std::string AssetSymbol(const equili::AssetId id)
	{
		for (const auto& [symbol, asset] : assetTable)
		{
			if (asset.id == id) return symbol;
		}
		return "?";
	}

	int Decimals(const equili::AssetId id)
	{
		for (const auto& [symbol, asset] : assetTable)
		{
			if (asset.id == id) return asset.decimals;
		}
		throw std::runtime_error{"unknown asset id " + std::to_string(id)};
	}

	const equili::MarketConfig& Market(const std::string& symbol)
	{
		const auto found{marketTable.find(symbol)};
		if (found == marketTable.end()) throw std::runtime_error{"unknown market " + symbol};
		return found->second;
	}

	const equili::MarketConfig& MarketById(const equili::MarketId id)
	{
		for (const auto& [symbol, market] : marketTable)
		{
			if (market.id == id) return market;
		}
		throw std::runtime_error{"unknown market id " + std::to_string(id)};
	}

	std::string MarketSymbol(const equili::MarketId id)
	{
		for (const auto& [symbol, market] : marketTable)
		{
			if (market.id == id) return symbol;
		}
		return "?";
	}

	equili::Amount ToAtoms(const std::string& text, const int decimals) // "6.3005" with 6 decimals -> 6300500
	{
		const std::size_t dot{text.find('.')};
		const std::string whole{text.substr(0, dot)};
		const std::string fraction{dot == std::string::npos ? "" : text.substr(dot + 1)};
		if (whole.empty() || fraction.size() > static_cast<std::size_t>(decimals)) throw std::runtime_error{"bad number " + text};
		equili::Amount atoms{};
		for (const char digit : whole + fraction)
		{
			if (digit < '0' || digit > '9') throw std::runtime_error{"bad number " + text};
			atoms = atoms * 10 + static_cast<equili::Amount>(digit - '0');
		}
		return atoms * equili::Pow10(decimals - static_cast<int>(fraction.size()));
	}

	std::string FromAtoms(const equili::Amount atoms, const int decimals) // 6300500 with 6 decimals -> "6.3005"
	{
		const equili::Amount scale{equili::Pow10(decimals)};
		std::string fraction{equili::ToString(atoms % scale)};
		fraction.insert(0, static_cast<std::size_t>(decimals) - fraction.size(), '0');
		while (!fraction.empty() && fraction.back() == '0') fraction.pop_back();
		return equili::ToString(atoms / scale) + (fraction.empty() ? "" : "." + fraction);
	}

	equili::Price ToTicks(const std::string& text, const equili::MarketConfig& market)
	{
		const equili::Amount atoms{ToAtoms(text, Decimals(market.quoteAsset))};
		if (atoms % market.tickSize != 0) throw std::runtime_error{"price " + text + " is off the tick grid"};
		return static_cast<equili::Price>(atoms / market.tickSize);
	}

	equili::Quantity ToLots(const std::string& text, const equili::MarketConfig& market)
	{
		const equili::Amount atoms{ToAtoms(text, Decimals(market.baseAsset))};
		if (atoms % market.lotSize != 0) throw std::runtime_error{"quantity " + text + " is off the lot grid"};
		return static_cast<equili::Quantity>(atoms / market.lotSize);
	}

	std::string PriceText(const equili::Price ticks, const equili::MarketConfig& market)
	{
		return FromAtoms(static_cast<equili::Amount>(ticks) * market.tickSize, Decimals(market.quoteAsset));
	}

	std::string QuantityText(const equili::Quantity lots, const equili::MarketConfig& market)
	{
		return FromAtoms(static_cast<equili::Amount>(lots) * market.lotSize, Decimals(market.baseAsset));
	}

	// ---- words ----

	std::vector<std::string> SplitWords(const std::string& line)
	{
		std::istringstream stream{line.substr(0, line.find('#'))}; // '#' starts a comment
		std::vector<std::string> words{};
		std::string word{};
		while (stream >> word) words.push_back(word);
		return words;
	}

	std::map<std::string, std::string> Options(const std::vector<std::string>& words, const std::size_t first) // key=value words
	{
		std::map<std::string, std::string> options{};
		for (std::size_t i{first}; i < words.size(); ++i)
		{
			const std::size_t equals{words[i].find('=')};
			if (equals == std::string::npos) throw std::runtime_error{"expected key=value, got " + words[i]};
			options[words[i].substr(0, equals)] = words[i].substr(equals + 1);
		}
		return options;
	}

	equili::Hash HashOf(const std::string& label) // spec 15.1: the label's ASCII bytes, zero-padded to 32 bytes
	{
		if (label.size() > 32) throw std::runtime_error{"the label " + label + " is longer than 32 bytes"};
		equili::Hash hash{};
		for (std::size_t i{}; i < label.size(); ++i) hash[i] = static_cast<std::uint8_t>(label[i]);
		return hash;
	}

	std::string LabelOf(const equili::Hash& hash) // the other way round, for messages
	{
		std::string label{};
		for (const std::uint8_t byte : hash)
		{
			if (byte == 0) break;
			label += static_cast<char>(byte);
		}
		return label;
	}

	struct SentOrder // what chain-cancel needs to know about an order the scenario sent
	{
		equili::Hash hash{};
		equili::Time expiresAt{};
	};

	equili::Time ToTime(const std::string& text) // milliseconds, like "60000"
	{
		std::size_t used{};
		const long long value{std::stoll(text, &used)};
		if (used != text.size()) throw std::runtime_error{"bad time " + text};
		return static_cast<equili::Time>(value);
	}

	const std::string& Word(const std::vector<std::string>& words, const std::size_t index)
	{
		if (index >= words.size()) throw std::runtime_error{"the line is too short"};
		return words[index];
	}

	class ScenarioRunner
	{
	public:
		~ScenarioRunner();

		void Run(const std::string& path);

	private:
		void Execute(const std::vector<std::string>&);
		void SendOrder(const std::vector<std::string>&);
		void Send(const equili::CommandBody&);
		std::vector<equili::Event> Drain();
		void TakeEvents(const std::string&);
		void Expect(const std::vector<std::string>&);
		void Assert(const std::vector<std::string>&);
		void CheckAllExpected();
		void CheckInvariants();
		void CheckJournal();
		void CheckReplay();
		void CheckCopies();
		void CheckSameState(const equili::MatchingEngine&, const std::string&) const;
		bool Checked(const equili::Event&) const;
		equili::Address Account(const std::string&);
		equili::OrderId OrderIdOf(const std::string&) const;
		const equili::MarketConfig& MarketOfOrder(equili::OrderId) const;
		std::string Describe(const equili::Event&) const;

		std::optional<equili::MatchingEngine> engine{};
		std::optional<equili::JournalWriter> journal{}; // every command goes in here before the engine applies it
		std::filesystem::path journalFolder{}; // a sequencer's folder, holding the journal and, at the end, a snapshot
		std::filesystem::path journalPath{};
		std::vector<equili::Command> sent{}; // what the journal must give back
		std::vector<equili::Event> history{}; // every event the engine produced, which a replay must produce again
		std::vector<equili::Event> latest{}; // the events of the last command, until Drain hands them out
		std::vector<equili::MatchingEngine> copies{}; // copies[i] was restored from the state after command i + 1, and gets every command since
		std::map<std::string, equili::Address> accounts{}; // label -> address, in order of first use
		std::map<equili::Address, std::string> accountLabels{}; // address -> label, for messages
		std::map<std::string, equili::OrderId> orders{}; // as=label -> orderId
		std::map<equili::OrderId, std::string> orderLabels{}; // orderId -> label, for messages
		std::map<equili::OrderId, equili::MarketId> orderMarkets{}; // which market each order went to
		std::map<equili::OrderId, equili::Hash> orderHashes{}; // and the hash it was accepted with
		std::map<std::string, SentOrder> sentOrders{}; // as=label -> its hash and expiry, accepted or not
		int unlabeledOrders{}; // orders without as= get the hashes "#1", "#2" and so on
		std::map<equili::AssetId, equili::Amount> deposited{}; // for the conservation check
		std::map<equili::AssetId, equili::Amount> withdrawn{}; // approved withdrawals, for the same check
		std::vector<equili::Event> pending{}; // the last command's events
		std::size_t next{}; // the next event an expect line compares with
		equili::OrderId lastOrderId{}; // ids must count up without gaps
		equili::TradeId lastTradeId{};
		equili::WithdrawalId lastWithdrawalId{};
		std::uint64_t lastRequestId{}; // the runner numbers withdraw requests 1, 2, 3 like a client would
		equili::ChainEventId lastChainEventId{}; // and chain events 1, 2, 3 like the vault would
		equili::Time now{}; // the time of the next command; it starts at 0 (spec 15.1)
		std::uint64_t lastSeq{}; // every command gets the next seq: 1, 2, 3 (spec 7)
		bool checkLevels{}; // spec 15.2: LevelChanged and BalanceChanged are only compared after check +levels / +balances
		bool checkBalances{};
		std::map<std::tuple<equili::MarketId, equili::Side, equili::Price>, std::pair<equili::Quantity, std::uint32_t>> levels{}; // the book as a consumer of LevelChanged sees it
		std::map<std::pair<equili::Address, equili::AssetId>, equili::Balance> balances{}; // the balances as a consumer of BalanceChanged sees them
		std::map<equili::MarketId, equili::Bps> takerFees{}; // each market's taker fee as it is now, the default maxfee
	};

	ScenarioRunner::~ScenarioRunner()
	{
		journal.reset(); // syncs and closes the file before it's removed
		std::error_code ignored{};
		std::filesystem::remove_all(journalFolder, ignored);
	}

	void ScenarioRunner::Run(const std::string& path)
	{
		std::ifstream file{path};
		if (!file) throw std::runtime_error{"can't open the file"};
		std::string line{};
		int number{};
		while (std::getline(file, line))
		{
			++number;
			const std::vector<std::string> words{SplitWords(line)};
			if (words.empty()) continue;
			try
			{
				Execute(words);
			}
			catch (const std::exception& error)
			{
				throw std::runtime_error{"line " + std::to_string(number) + ": " + error.what()};
			}
		}
		try
		{
			CheckAllExpected(); // the end of the file closes the last command's expectations
			CheckJournal();
			CheckCopies();
			CheckReplay();
		}
		catch (const std::exception& error)
		{
			throw std::runtime_error{std::string{"end of file: "} + error.what()};
		}
	}

	void ScenarioRunner::Execute(const std::vector<std::string>& words)
	{
		const std::string& statement{words[0]};
		if (statement == "expect")
		{
			Expect(words);
			return;
		}
		CheckAllExpected(); // any other statement closes the previous command's expectations
		if (statement == "scenario") return;
		if (statement == "fixture")
		{
			if (Word(words, 1) != "standard") throw std::runtime_error{"unknown fixture " + words[1]};
			equili::Address fee{};
			fee.fill(0xFF); // FEE is 0xFF...FF (spec 15.1)
			accountLabels[fee] = "FEE";
			journal.reset();
			journalFolder = std::filesystem::temp_directory_path() / ("equili_scenario_" + std::to_string(::getpid()));
			std::filesystem::remove_all(journalFolder);
			std::filesystem::create_directories(journalFolder);
			journalPath = equili::JournalFile(journalFolder, 0); // the first journal, where a Sequencer on this folder looks for it
			journal.emplace(journalPath, equili::JournalContents{}); // a new engine gets a new journal
			sent.clear();
			history.clear();
			latest.clear();
			copies.clear();
			engine.emplace();
			const auto setUp{[this](const equili::CommandBody& body)
			{
				Send(body);
				for (const equili::Event& event : Drain()) // not compared (spec 15.2), but none may fail
				{
					if (const auto* rejected{std::get_if<equili::AdminRejected>(&event.body)}) throw std::runtime_error{std::string{"the engine rejected the fixture: "} + equili::Name(rejected->commandType) + " " + equili::Name(rejected->reason)};
				}
			}};
			setUp(equili::Init{.engineVersion = equili::EngineVersion, .feeAccount = fee, .expiryMarginMs = 60'000, .maxOrderLifetimeMs = 2'592'000'000, .maxOpenOrders = 1'000}); // spec 4.4
			setUp(equili::AddAsset{.assetId = 1, .symbol = "ETH", .decimals = 18});
			setUp(equili::AddAsset{.assetId = 2, .symbol = "USDC", .decimals = 6});
			setUp(equili::AddAsset{.assetId = 3, .symbol = "BTC", .decimals = 8});
			setUp(Listing(ethUsdc));
			setUp(Listing(btcUsdc));
			setUp(equili::SetMarketStatus{.marketId = ethUsdc.id, .status = equili::MarketStatus::Open});
			setUp(equili::SetMarketStatus{.marketId = btcUsdc.id, .status = equili::MarketStatus::Open});
			for (const auto& [symbol, market] : marketTable) takerFees[market.id] = market.takerFeeBps;
			return;
		}
		if (!engine) throw std::runtime_error{"the scenario must start with fixture standard"};
		if (statement == "assert")
		{
			Assert(words);
			return;
		}
		if (statement == "check") // check +levels, check +balances
		{
			for (std::size_t i{1}; i < words.size(); ++i)
			{
				if (words[i] == "+levels") checkLevels = true;
				else if (words[i] == "+balances") checkBalances = true;
				else throw std::runtime_error{"unknown check " + words[i]};
			}
			return;
		}
		if (statement == "time") // sets the time for the commands that follow, and sends nothing
		{
			const equili::Time time{ToTime(Word(words, 1))};
			if (time < now) throw std::runtime_error{"time can't go backwards"};
			now = time;
			return;
		}
		if (statement == "advance")
		{
			const equili::Time step{ToTime(Word(words, 1))};
			if (step < 0) throw std::runtime_error{"advance can't go backwards"};
			now += step;
		}

		if (statement == "advance")
		{
			Send(equili::TimeAdvance{}); // moving the clock, and the sweep that comes with it, is all it does
			TakeEvents("");
		}
		else if (statement == "deposit")
		{
			const AssetInfo& asset{Asset(Word(words, 2))};
			const equili::Amount amount{ToAtoms(Word(words, 3), asset.decimals)};
			Send(equili::Deposit{.chainEventId = ++lastChainEventId, .account = Account(words[1]), .asset = asset.id, .amount = amount});
			deposited[asset.id] += amount;
			TakeEvents("");
			for (const equili::Event& event : pending)
			{
				const auto* credited{std::get_if<equili::DepositCredited>(&event.body)};
				if (credited != nullptr && credited->chainEventId != lastChainEventId) throw std::runtime_error{"DepositCredited must echo its chainEventId"};
			}
		}
		else if (statement == "chain-cancel")
		{
			const auto found{sentOrders.find(Word(words, 2))};
			if (found == sentOrders.end()) throw std::runtime_error{"no order was sent as " + words[2]};
			Send(equili::ChainCancel{.chainEventId = ++lastChainEventId, .account = Account(words[1]), .orderHash = found->second.hash, .expiresAt = found->second.expiresAt});
			TakeEvents("");
			for (const equili::Event& event : pending)
			{
				const auto* applied{std::get_if<equili::ChainCancelApplied>(&event.body)};
				if (applied != nullptr && (applied->chainEventId != lastChainEventId || applied->orderHash != found->second.hash)) throw std::runtime_error{"ChainCancelApplied must echo its chainEventId and hash"};
			}
		}
		else if (statement == "chain-withdraw")
		{
			const AssetInfo& asset{Asset(Word(words, 2))};
			Send(equili::ChainWithdrawal{.chainEventId = ++lastChainEventId, .account = Account(words[1]), .asset = asset.id, .amount = ToAtoms(Word(words, 3), asset.decimals)});
			TakeEvents("");
		}
		else if (statement == "withdraw")
		{
			const AssetInfo& asset{Asset(Word(words, 2))};
			const equili::WithdrawRequest request{.account = Account(words[1]), .asset = asset.id, .amount = ToAtoms(Word(words, 3), asset.decimals), .requestId = ++lastRequestId};
			Send(request);
			TakeEvents("");
			for (const equili::Event& event : pending) // a rejection must echo the request
			{
				const auto* rejected{std::get_if<equili::WithdrawalRejected>(&event.body)};
				if (rejected != nullptr && (rejected->account != request.account || rejected->asset != request.asset || rejected->amount != request.amount || rejected->requestId != request.requestId)) throw std::runtime_error{"WithdrawalRejected must echo the request"};
			}
		}
		else if (statement == "order")
		{
			SendOrder(words);
		}
		else if (statement == "cancel-all")
		{
			const equili::MarketId marketId{words.size() > 2 ? Market(words[2]).id : equili::MarketId{0}}; // 0: every market
			Send(equili::CancelAll{.account = Account(Word(words, 1)), .marketId = marketId});
			TakeEvents("");
			for (const equili::Event& event : pending)
			{
				const auto* done{std::get_if<equili::CancelAllDone>(&event.body)};
				if (done != nullptr && done->marketId != marketId) throw std::runtime_error{"CancelAllDone must echo its marketId"};
			}
		}
		else if (statement == "cancel")
		{
			Send(equili::CancelOrder{.account = Account(Word(words, 1)), .orderId = OrderIdOf(Word(words, 2))});
			TakeEvents("");
		}
		else if (statement == "halt" || statement == "open")
		{
			Send(equili::SetMarketStatus{.marketId = Market(Word(words, 1)).id, .status = statement == "halt" ? equili::MarketStatus::Halted : equili::MarketStatus::Open});
			TakeEvents("");
		}
		else if (statement == "fees")
		{
			const std::map<std::string, std::string> options{Options(words, 2)};
			if (!options.contains("taker") || !options.contains("maker")) throw std::runtime_error{"fees needs taker=<bps> and maker=<bps>"};
			Send(equili::SetMarketFees{.marketId = Market(Word(words, 1)).id, .takerFeeBps = static_cast<equili::Bps>(std::stoi(options.at("taker"))), .makerFeeBps = static_cast<equili::Bps>(std::stoi(options.at("maker")))});
			TakeEvents("");
		}
		else
		{
			throw std::runtime_error{"unknown or not yet supported statement: " + statement};
		}
	}

	void ScenarioRunner::SendOrder(const std::vector<std::string>& words)
	{
		const std::map<std::string, std::string> options{Options(words, 6)};
		const std::string symbol{options.contains("market") ? options.at("market") : "ETH/USDC"}; // ETH/USDC unless the line says otherwise
		const equili::MarketConfig& market{Market(symbol)};
		equili::NewOrder order
		{
			.account = Account(Word(words, 1)),
			.marketId = market.id,
			.side = Word(words, 2) == "buy" ? equili::Side::Buy : equili::Side::Sell,
			.price = ToTicks(Word(words, 3), market),
			.quantity = ToLots(Word(words, 4), market),
			.maxFeeBps = takerFees.at(market.id), // spec 15.2: the default is the market's taker fee
			.expiresAt = now + 86'400'000 // and one day from now
		};
		if (words[2] != "buy" && words[2] != "sell") throw std::runtime_error{"expected buy or sell, got " + words[2]};
		const std::string& timeInForce{Word(words, 5)};
		if (timeInForce == "gtc") order.timeInForce = equili::TimeInForce::Gtc;
		else if (timeInForce == "ioc") order.timeInForce = equili::TimeInForce::Ioc;
		else if (timeInForce == "fok") order.timeInForce = equili::TimeInForce::Fok;
		else if (timeInForce == "post-only") order.timeInForce = equili::TimeInForce::PostOnly;
		else throw std::runtime_error{"unknown time in force " + timeInForce};

		std::string label{};
		std::string hashLabel{};
		for (const auto& [key, value] : options)
		{
			if (key == "as") label = value;
			else if (key == "hash") hashLabel = value;
			else if (key == "cid") order.clientOrderId = std::stoull(value);
			else if (key == "maxfee") order.maxFeeBps = static_cast<equili::Bps>(std::stoi(value));
			else if (key == "expires") order.expiresAt = now + ToTime(value);
			else if (key != "market") throw std::runtime_error{"order option " + key + " is not supported yet"};
		}
		if (hashLabel.empty()) hashLabel = label.empty() ? "#" + std::to_string(++unlabeledOrders) : label; // '#' starts a comment, so no label can clash
		order.orderHash = HashOf(hashLabel);
		if (!label.empty()) sentOrders[label] = SentOrder{.hash = order.orderHash, .expiresAt = order.expiresAt};

		Send(order);
		TakeEvents(label);
		for (const equili::Event& event : pending) // the order's own events must carry what was sent
		{
			const auto* accepted{std::get_if<equili::OrderAccepted>(&event.body)};
			const auto* rejected{std::get_if<equili::OrderRejected>(&event.body)};
			if (accepted != nullptr && (accepted->marketId != market.id || accepted->expiresAt != order.expiresAt || accepted->orderHash != order.orderHash || accepted->clientOrderId != order.clientOrderId)) throw std::runtime_error{"OrderAccepted must carry the order's market, expiry, hash and client order id"};
			if (rejected != nullptr && (rejected->marketId != market.id || rejected->orderHash != order.orderHash || rejected->clientOrderId != order.clientOrderId)) throw std::runtime_error{"OrderRejected must carry the order's market, hash and client order id"};
		}
	}

	void ScenarioRunner::Send(const equili::CommandBody& body)
	{
		const equili::Command command{.seq = ++lastSeq, .timestamp = now, .body = body};
		const std::optional<equili::Command> decoded{equili::Decode(equili::Encode(command))};
		if (!decoded.has_value() || *decoded != command) throw std::runtime_error{"command " + std::to_string(command.seq) + " came back from Encode and Decode different"};
		journal->Append(*decoded); // journal first, then apply; a sequencer would also Sync here, the runner only needs the bytes and syncs at the end
		sent.push_back(*decoded);
		engine->Apply(*decoded); // the engine gets the copy that went through bytes, so every scenario tests the codec too
		const std::vector<equili::Event> events{engine->TakeEvents()};
		latest.insert(latest.end(), events.begin(), events.end());
		for (std::size_t i{}; i < copies.size(); ++i) // a copy restored from any earlier state must do exactly what the engine does
		{
			copies[i].Apply(*decoded);
			if (copies[i].TakeEvents() != events) throw std::runtime_error{"an engine restored from the state after command " + std::to_string(i + 1) + " gives different events for command " + std::to_string(command.seq)};
		}
		const equili::EngineState state{engine->State()};
		const equili::Bytes snapshot{equili::EncodeSnapshot(state)};
		const std::optional<equili::EngineState> unpacked{equili::DecodeSnapshot(snapshot)};
		if (!unpacked.has_value() || *unpacked != state) throw std::runtime_error{"the state after command " + std::to_string(command.seq) + " doesn't come back from its snapshot"};
		copies.emplace_back(*unpacked); // every copy is restored from a snapshot's bytes
		if (equili::EncodeSnapshot(copies.back().State()) != snapshot) throw std::runtime_error{"the engine restored from the snapshot after command " + std::to_string(command.seq) + " doesn't save that same snapshot again"};
	}

	std::vector<equili::Event> ScenarioRunner::Drain() // the only place events leave the engine, so history gets every one
	{
		std::vector<equili::Event> events{std::exchange(latest, {})};
		for (const equili::Event& event : events)
		{
			if (event.seq != lastSeq) throw std::runtime_error{"an event carries seq " + std::to_string(event.seq) + ", not its command's seq " + std::to_string(lastSeq) + " (spec 7)"};
		}
		history.insert(history.end(), events.begin(), events.end());
		return events;
	}

	void ScenarioRunner::TakeEvents(const std::string& label)
	{
		pending = Drain();
		next = 0;
		int phase{}; // spec 12.2: the command's own events first, then LevelChanged, then BalanceChanged
		std::optional<std::tuple<equili::MarketId, int, equili::Price>> lastLevel{};
		std::optional<std::pair<equili::Address, equili::AssetId>> lastBalance{};
		for (const equili::Event& event : pending)
		{
			const int eventPhase{std::holds_alternative<equili::LevelChanged>(event.body) ? 1 : std::holds_alternative<equili::BalanceChanged>(event.body) ? 2 : 0};
			if (eventPhase < phase) throw std::runtime_error{"the command's own events come first, then LevelChanged, then BalanceChanged"};
			phase = eventPhase;

			if (const auto* level{std::get_if<equili::LevelChanged>(&event.body)})
			{
				const bool bid{level->side == equili::Side::Buy};
				const std::tuple<equili::MarketId, int, equili::Price> order{level->marketId, bid ? 0 : 1, bid ? -level->price : level->price}; // best price first
				if (lastLevel.has_value() && order <= *lastLevel) throw std::runtime_error{"LevelChanged must be sorted by market, then bids before asks, then best price first"};
				lastLevel = order;
				const std::tuple<equili::MarketId, equili::Side, equili::Price> key{level->marketId, level->side, level->price};
				const std::pair<equili::Quantity, std::uint32_t> now{level->totalQuantity, level->orderCount};
				if (levels[key] == now) throw std::runtime_error{"a LevelChanged must report a real change"};
				if (now.first == 0 && now.second == 0) levels.erase(key); // a removed level reports 0 and 0
				else levels[key] = now;
			}
			else if (const auto* balance{std::get_if<equili::BalanceChanged>(&event.body)})
			{
				const std::pair<equili::Address, equili::AssetId> key{balance->account, balance->asset};
				if (lastBalance.has_value() && key <= *lastBalance) throw std::runtime_error{"BalanceChanged must be sorted by account, then asset"};
				lastBalance = key;
				const equili::Balance now{.available = balance->available, .locked = balance->locked};
				if (balances[key] == now) throw std::runtime_error{"a BalanceChanged must report a real change"};
				balances[key] = now;
			}
			else if (const auto* accepted{std::get_if<equili::OrderAccepted>(&event.body)})
			{
				if (accepted->orderId != ++lastOrderId) throw std::runtime_error{"order ids must go 1, 2, 3 and so on, without gaps"};
				orderMarkets[accepted->orderId] = accepted->marketId;
				orderHashes[accepted->orderId] = accepted->orderHash;
				if (!label.empty()) // the order gets its label as soon as it has an id
				{
					orders[label] = accepted->orderId;
					orderLabels[accepted->orderId] = label;
				}
			}
			else if (const auto* trade{std::get_if<equili::Trade>(&event.body)})
			{
				if (trade->id != ++lastTradeId) throw std::runtime_error{"trade ids must go 1, 2, 3 and so on, without gaps"};
				if (trade->marketId != MarketOfOrder(trade->makerOrderId).id || trade->marketId != MarketOfOrder(trade->takerOrderId).id) throw std::runtime_error{"a trade must be in the market of both its orders"};
				if (trade->makerOrderHash != orderHashes.at(trade->makerOrderId) || trade->takerOrderHash != orderHashes.at(trade->takerOrderId)) throw std::runtime_error{"a trade must carry the hashes of both its orders"};
			}
			else if (const auto* done{std::get_if<equili::OrderDone>(&event.body)})
			{
				if (done->marketId != MarketOfOrder(done->orderId).id) throw std::runtime_error{"OrderDone must name the market of its order"};
			}
			else if (const auto* fees{std::get_if<equili::MarketFeesChanged>(&event.body)})
			{
				takerFees[fees->marketId] = fees->takerFeeBps;
			}
			else if (const auto* approved{std::get_if<equili::WithdrawalApproved>(&event.body)})
			{
				if (approved->withdrawalId != ++lastWithdrawalId) throw std::runtime_error{"withdrawal ids must go 1, 2, 3 and so on, without gaps"};
				withdrawn[approved->asset] += approved->amount;
			}
		}
		CheckInvariants();
	}

	void ScenarioRunner::Expect(const std::vector<std::string>& words)
	{
		const std::string& kind{Word(words, 1)};
		while (next < pending.size() && !Checked(pending[next])) ++next; // unchecked kinds are skipped
		if (next >= pending.size()) throw std::runtime_error{"expected " + kind + ", but there are no more events"};
		const equili::Event& event{pending[next++]};
		bool matches{};

		if (kind == "deposit")
		{
			const auto* deposit{std::get_if<equili::DepositCredited>(&event.body)};
			const AssetInfo& asset{Asset(Word(words, 3))};
			matches = deposit != nullptr && deposit->account == Account(Word(words, 2)) && deposit->asset == asset.id && deposit->amount == ToAtoms(Word(words, 4), asset.decimals);
		}
		else if (kind == "accepted")
		{
			const auto* accepted{std::get_if<equili::OrderAccepted>(&event.body)};
			matches = accepted != nullptr && accepted->orderId == OrderIdOf(Word(words, 2));
		}
		else if (kind == "rejected")
		{
			const auto* rejected{std::get_if<equili::OrderRejected>(&event.body)};
			matches = rejected != nullptr && equili::Name(rejected->reason) == Word(words, 3);
		}
		else if (kind == "trade")
		{
			const auto* trade{std::get_if<equili::Trade>(&event.body)};
			const std::map<std::string, std::string> options{Options(words, 4)};
			if (trade != nullptr)
			{
				const equili::MarketConfig& market{MarketById(trade->marketId)};
				const int feeDecimals{Decimals(market.quoteAsset)};
				matches = trade->price == ToTicks(Word(words, 2), market) && trade->quantity == ToLots(Word(words, 3), market);
				for (const auto& [key, value] : options)
				{
					if (!matches) break;
					if (key == "maker") matches = trade->makerOrderId == OrderIdOf(value);
					else if (key == "taker") matches = trade->takerOrderId == OrderIdOf(value);
					else if (key == "maker-fee") matches = trade->makerFee == ToAtoms(value, feeDecimals);
					else if (key == "taker-fee") matches = trade->takerFee == ToAtoms(value, feeDecimals);
					else throw std::runtime_error{"unknown trade field " + key};
				}
			}
		}
		else if (kind == "rested")
		{
			const auto* rested{std::get_if<equili::OrderRested>(&event.body)};
			if (rested != nullptr)
			{
				const equili::MarketConfig& market{MarketOfOrder(rested->orderId)};
				matches = rested->orderId == OrderIdOf(Word(words, 2)) && rested->price == ToTicks(Word(words, 3), market) && rested->remaining == ToLots(Word(words, 4), market);
			}
		}
		else if (kind == "done")
		{
			const auto* done{std::get_if<equili::OrderDone>(&event.body)};
			const std::map<std::string, std::string> options{Options(words, 4)};
			matches = done != nullptr && done->orderId == OrderIdOf(Word(words, 2)) && equili::Name(done->reason) == Word(words, 3);
			if (matches && options.contains("filled")) matches = done->filled == ToLots(options.at("filled"), MarketById(done->marketId));
		}
		else if (kind == "cancel-rejected")
		{
			const auto* rejected{std::get_if<equili::CancelRejected>(&event.body)};
			matches = rejected != nullptr && rejected->orderId == OrderIdOf(Word(words, 2));
		}
		else if (kind == "level")
		{
			const auto* changed{std::get_if<equili::LevelChanged>(&event.body)};
			const equili::MarketConfig& market{Market(Word(words, 2))};
			const std::map<std::string, std::string> options{Options(words, 5)};
			const equili::Side side{Word(words, 3) == "bid" ? equili::Side::Buy : equili::Side::Sell};
			matches = changed != nullptr && changed->marketId == market.id && changed->side == side && changed->price == ToTicks(Word(words, 4), market);
			if (matches && options.contains("qty")) matches = changed->totalQuantity == ToLots(options.at("qty"), market);
			if (matches && options.contains("orders")) matches = changed->orderCount == std::stoul(options.at("orders"));
		}
		else if (kind == "balance")
		{
			const auto* changed{std::get_if<equili::BalanceChanged>(&event.body)};
			const AssetInfo& asset{Asset(Word(words, 3))};
			const std::map<std::string, std::string> options{Options(words, 4)};
			matches = changed != nullptr && changed->account == Account(Word(words, 2)) && changed->asset == asset.id;
			if (matches && options.contains("available")) matches = changed->available == ToAtoms(options.at("available"), asset.decimals);
			if (matches && options.contains("locked")) matches = changed->locked == ToAtoms(options.at("locked"), asset.decimals);
		}
		else if (kind == "market-fees")
		{
			const auto* changed{std::get_if<equili::MarketFeesChanged>(&event.body)};
			const std::map<std::string, std::string> options{Options(words, 3)};
			matches = changed != nullptr && changed->marketId == Market(Word(words, 2)).id;
			if (matches && options.contains("taker")) matches = changed->takerFeeBps == std::stoi(options.at("taker"));
			if (matches && options.contains("maker")) matches = changed->makerFeeBps == std::stoi(options.at("maker"));
		}
		else if (kind == "market-status")
		{
			const auto* changed{std::get_if<equili::MarketStatusChanged>(&event.body)};
			matches = changed != nullptr && changed->marketId == Market(Word(words, 2)).id && equili::Name(changed->status) == Word(words, 3);
		}
		else if (kind == "chain-cancel")
		{
			const auto* applied{std::get_if<equili::ChainCancelApplied>(&event.body)};
			const std::string& order{Word(words, 3)};
			matches = applied != nullptr && applied->account == Account(Word(words, 2)) && applied->cancelledOrderId == (order == "none" ? 0 : OrderIdOf(order));
		}
		else if (kind == "cancel-all-done")
		{
			const auto* done{std::get_if<equili::CancelAllDone>(&event.body)};
			matches = done != nullptr && done->account == Account(Word(words, 2)) && done->cancelledCount == std::stoul(Word(words, 3));
		}
		else if (kind == "withdrawal")
		{
			const auto* approved{std::get_if<equili::WithdrawalApproved>(&event.body)};
			const AssetInfo& asset{Asset(Word(words, 3))};
			const bool forced{words.size() > 5 && words[5] == "forced"};
			matches = approved != nullptr && approved->account == Account(Word(words, 2)) && approved->asset == asset.id && approved->amount == ToAtoms(Word(words, 4), asset.decimals) && approved->forced == forced;
		}
		else if (kind == "withdrawal-rejected")
		{
			const auto* rejected{std::get_if<equili::WithdrawalRejected>(&event.body)};
			matches = rejected != nullptr && rejected->account == Account(Word(words, 2)) && equili::Name(rejected->reason) == Word(words, 3);
		}
		else
		{
			throw std::runtime_error{"unknown or not yet supported expectation: " + kind};
		}

		if (!matches) throw std::runtime_error{"expected " + kind + ", but the engine reported: " + Describe(event)};
	}

	void ScenarioRunner::Assert(const std::vector<std::string>& words)
	{
		const std::string& kind{Word(words, 1)};
		if (kind == "balance")
		{
			const AssetInfo& asset{Asset(Word(words, 3))};
			const std::map<std::string, std::string> options{Options(words, 4)};
			const equili::Balance balance{engine->Balances().Get(Account(Word(words, 2)), asset.id)};
			if (options.contains("available") && balance.available != ToAtoms(options.at("available"), asset.decimals)) throw std::runtime_error{"available is " + FromAtoms(balance.available, asset.decimals)};
			if (options.contains("locked") && balance.locked != ToAtoms(options.at("locked"), asset.decimals)) throw std::runtime_error{"locked is " + FromAtoms(balance.locked, asset.decimals)};
			return;
		}
		const equili::MarketConfig& market{Market(Word(words, 2))};
		const equili::OrderBook& book{*engine->Book(market.id)};
		const equili::Side side{Word(words, 3) == "bid" ? equili::Side::Buy : equili::Side::Sell};
		if (kind == "level")
		{
			const equili::Price price{ToTicks(Word(words, 4), market)};
			const std::map<std::string, std::string> options{Options(words, 5)};
			const equili::Quantity quantity{book.LevelQuantity(side, price)};
			const std::size_t count{book.LevelOrderCount(side, price)};
			if (options.contains("qty") && quantity != ToLots(options.at("qty"), market)) throw std::runtime_error{"the level holds " + QuantityText(quantity, market)};
			if (options.contains("orders") && count != std::stoul(options.at("orders"))) throw std::runtime_error{"the level has " + std::to_string(count) + " orders"};
		}
		else if (kind == "empty")
		{
			const std::optional<equili::Price> best{side == equili::Side::Buy ? book.BestBid() : book.BestAsk()};
			if (best.has_value()) throw std::runtime_error{"the side is not empty: best price " + PriceText(*best, market)};
		}
		else
		{
			throw std::runtime_error{"unknown assertion: " + kind};
		}
	}

	bool ScenarioRunner::Checked(const equili::Event& event) const
	{
		if (std::holds_alternative<equili::LevelChanged>(event.body)) return checkLevels;
		if (std::holds_alternative<equili::BalanceChanged>(event.body)) return checkBalances;
		return true;
	}

	void ScenarioRunner::CheckJournal() // the journal must give back exactly the commands the engine was given
	{
		if (!journal.has_value()) return;
		journal->Sync();
		const equili::JournalContents read{equili::ReadJournal(journalPath)};
		if (read.status != equili::JournalStatus::Complete) throw std::runtime_error{"the journal reads back with a problem, " + read.problem};
		if (read.validBytes != std::filesystem::file_size(journalPath)) throw std::runtime_error{"the journal's whole records end at byte " + std::to_string(read.validBytes) + ", before the end of the file"};
		if (read.commands != sent) throw std::runtime_error{"the journal gives back " + std::to_string(read.commands.size()) + " commands that aren't the " + std::to_string(sent.size()) + " that were sent"};
	}

	void ScenarioRunner::CheckReplay() // two restarts: one replays the journal and takes a snapshot, the next starts from that snapshot, and both must end up exactly where the engine is
	{
		if (!journal.has_value()) return;
		journal.reset(); // closes the file, as a crash or a shutdown would
		{
			equili::Sequencer restarted{journalFolder};
			if (restarted.LastSeq() != lastSeq) throw std::runtime_error{"the restarted sequencer is at seq " + std::to_string(restarted.LastSeq()) + ", not " + std::to_string(lastSeq)};
			const std::vector<equili::Event> replayed{restarted.TakeReplayed()};
			const auto [ours, theirs]{std::ranges::mismatch(history, replayed)};
			if (ours != history.end() || theirs != replayed.end())
			{
				const auto at{static_cast<std::size_t>(ours - history.begin())};
				const std::string expected{ours != history.end() ? "seq " + std::to_string(ours->seq) + " " + Describe(*ours) : "nothing more"};
				const std::string actual{theirs != replayed.end() ? "seq " + std::to_string(theirs->seq) + " " + Describe(*theirs) : "nothing more"};
				throw std::runtime_error{"the replay differs at event " + std::to_string(at + 1) + ": the engine reported " + expected + ", the replay " + actual};
			}
			CheckSameState(restarted.Engine(), "the replay");
			restarted.TakeSnapshot(); // a snapshot at the last seq, and a new, empty journal after it
		}

		equili::Sequencer fromSnapshot{journalFolder};
		if (fromSnapshot.LastSeq() != lastSeq || !fromSnapshot.TakeReplayed().empty()) throw std::runtime_error{"a restart from the snapshot should be at seq " + std::to_string(lastSeq) + " with nothing to replay"};
		if (fromSnapshot.Engine().State() != engine->State()) throw std::runtime_error{"the engine started from the snapshot file isn't in the engine's state"};
		CheckSameState(fromSnapshot.Engine(), "the engine started from the snapshot file");

		const equili::Time later{now + 31LL * 24 * 60 * 60 * 1'000}; // past every order's expiry, so whatever still rests expires
		engine->Apply(equili::Command{.seq = lastSeq + 1, .timestamp = later, .body = equili::TimeAdvance{}});
		if (fromSnapshot.Submit(equili::TimeAdvance{}, later) != engine->TakeEvents()) throw std::runtime_error{"after the restart from the snapshot, the next command gives different events"};
		CheckSameState(fromSnapshot.Engine(), "the engine started from the snapshot file");
	}

	void ScenarioRunner::CheckCopies() // every copy has had every command since its state was saved, so each must now be the engine's equal
	{
		const equili::EngineState state{engine->State()};
		for (std::size_t i{}; i < copies.size(); ++i)
		{
			if (copies[i].State() != state) throw std::runtime_error{"the engine restored from the state after command " + std::to_string(i + 1) + " ends in a different state"};
			CheckSameState(copies[i], "the engine restored after command " + std::to_string(i + 1));
		}
	}

	void ScenarioRunner::CheckSameState(const equili::MatchingEngine& other, const std::string& who) const // everything a query can see must be the same
	{
		for (const auto& [symbol, market] : marketTable)
		{
			for (const equili::Side side : {equili::Side::Buy, equili::Side::Sell})
			{
				std::vector<equili::Order> mine{};
				std::vector<equili::Order> theirs{};
				engine->Book(market.id)->ForEachOrder(side, [&](const equili::Order& order) { mine.push_back(order); return true; });
				other.Book(market.id)->ForEachOrder(side, [&](const equili::Order& order) { theirs.push_back(order); return true; });
				if (mine != theirs) throw std::runtime_error{who + "'s " + symbol + " book isn't the engine's"};
			}
		}
		for (const auto& [address, label] : accountLabels)
		{
			for (const auto& [symbol, asset] : assetTable)
			{
				if (engine->Balances().Get(address, asset.id) != other.Balances().Get(address, asset.id)) throw std::runtime_error{who + "'s " + symbol + " balance of " + label + " isn't the engine's"};
			}
			if (engine->OpenOrders(address) != other.OpenOrders(address)) throw std::runtime_error{who + "'s open-order count of " + label + " isn't the engine's"};
		}
		for (const auto& [symbol, asset] : assetTable)
		{
			if (engine->Balances().Total(asset.id) != other.Balances().Total(asset.id)) throw std::runtime_error{who + "'s total " + symbol + " isn't the engine's"};
		}
	}

	void ScenarioRunner::CheckAllExpected()
	{
		while (next < pending.size() && !Checked(pending[next])) ++next;
		if (next < pending.size()) throw std::runtime_error{"the engine also reported " + Describe(pending[next]) + ", but no expect line matches it"};
	}

	void ScenarioRunner::CheckInvariants()
	{
		for (const auto& [symbol, asset] : assetTable) // spec 10.5: no money appears or disappears
		{
			if (engine->Balances().Total(asset.id) != deposited[asset.id] - withdrawn[asset.id]) throw std::runtime_error{"conservation is broken for " + symbol};
		}
		std::map<std::pair<equili::Address, equili::AssetId>, equili::Amount> inOrders{}; // spec 10.2: locks match the resting orders
		std::map<equili::Address, std::uint32_t> resting{}; // and the engine's open-order counts match them too
		std::map<std::tuple<equili::MarketId, equili::Side, equili::Price>, std::pair<equili::Quantity, std::uint32_t>> book{}; // the real book, level by level
		for (const auto& [symbol, market] : marketTable)
		{
			engine->Book(market.id)->ForEachOrder(equili::Side::Buy, [&](const equili::Order& order)
			{
				inOrders[{order.account, market.quoteAsset}] += equili::BuyLock(market, order.price, order.remaining, order.maxFeeBps);
				++resting[order.account];
				auto& level{book[{market.id, equili::Side::Buy, order.price}]};
				level.first += order.remaining;
				++level.second;
				return true;
			});
			engine->Book(market.id)->ForEachOrder(equili::Side::Sell, [&](const equili::Order& order)
			{
				inOrders[{order.account, market.baseAsset}] += equili::BaseAmount(market, order.remaining);
				++resting[order.account];
				auto& level{book[{market.id, equili::Side::Sell, order.price}]};
				level.first += order.remaining;
				++level.second;
				return true;
			});
		}
		if (book != levels) throw std::runtime_error{"the LevelChanged events don't add up to the books"}; // spec 12.2: a consumer holds the exact book
		for (const auto& [address, label] : accountLabels)
		{
			for (const auto& [symbol, asset] : assetTable)
			{
				if (engine->Balances().Get(address, asset.id).locked != inOrders[{address, asset.id}]) throw std::runtime_error{"the " + symbol + " locks of " + label + " don't match its orders"};
			}
			if (engine->OpenOrders(address) != resting[address]) throw std::runtime_error{"the open-order count of " + label + " doesn't match its orders"};
			for (const auto& [symbol, asset] : assetTable)
			{
				if (engine->Balances().Get(address, asset.id) != balances[{address, asset.id}]) throw std::runtime_error{"the BalanceChanged events don't add up to the " + symbol + " balance of " + label};
			}
		}
	}

	equili::Address ScenarioRunner::Account(const std::string& label)
	{
		if (label == "FEE")
		{
			equili::Address fee{};
			fee.fill(0xFF);
			return fee;
		}
		const auto found{accounts.find(label)};
		if (found != accounts.end()) return found->second;
		const std::size_t number{accounts.size() + 1}; // 0x00...01, 0x00...02 and so on (spec 15.1)
		equili::Address address{};
		address[18] = static_cast<std::uint8_t>(number >> 8);
		address[19] = static_cast<std::uint8_t>(number & 0xFF);
		accounts[label] = address;
		accountLabels[address] = label;
		return address;
	}

	equili::OrderId ScenarioRunner::OrderIdOf(const std::string& label) const
	{
		const auto found{orders.find(label)};
		return found == orders.end() ? 0 : found->second; // 0: no order has this id
	}

	const equili::MarketConfig& ScenarioRunner::MarketOfOrder(const equili::OrderId id) const
	{
		const auto found{orderMarkets.find(id)};
		if (found == orderMarkets.end()) throw std::runtime_error{"order " + std::to_string(id) + " was never accepted"};
		return MarketById(found->second);
	}

	std::string ScenarioRunner::Describe(const equili::Event& event) const
	{
		const auto account{[&](const equili::Address& address) { return accountLabels.contains(address) ? accountLabels.at(address) : "?"; }};
		const auto order{[&](const equili::OrderId id) { return orderLabels.contains(id) ? orderLabels.at(id) : "order" + std::to_string(id); }};
		if (const auto* e{std::get_if<equili::DepositCredited>(&event.body)}) return "deposit " + account(e->account) + " " + AssetSymbol(e->asset) + " " + FromAtoms(e->amount, Decimals(e->asset));
		if (const auto* e{std::get_if<equili::OrderAccepted>(&event.body)}) return "accepted " + order(e->orderId);
		if (const auto* e{std::get_if<equili::OrderRejected>(&event.body)}) return std::string{"rejected "} + equili::Name(e->reason);
		if (const auto* e{std::get_if<equili::Trade>(&event.body)})
		{
			const equili::MarketConfig& market{MarketById(e->marketId)};
			const int feeDecimals{Decimals(market.quoteAsset)};
			return "trade " + PriceText(e->price, market) + " " + QuantityText(e->quantity, market) + " maker=" + order(e->makerOrderId) + " taker=" + order(e->takerOrderId) + " maker-fee=" + FromAtoms(e->makerFee, feeDecimals) + " taker-fee=" + FromAtoms(e->takerFee, feeDecimals);
		}
		if (const auto* e{std::get_if<equili::OrderRested>(&event.body)}) return "rested " + order(e->orderId) + " " + PriceText(e->price, MarketOfOrder(e->orderId)) + " " + QuantityText(e->remaining, MarketOfOrder(e->orderId));
		if (const auto* e{std::get_if<equili::OrderDone>(&event.body)}) return "done " + order(e->orderId) + " " + equili::Name(e->reason) + " filled=" + QuantityText(e->filled, MarketById(e->marketId));
		if (const auto* e{std::get_if<equili::CancelRejected>(&event.body)}) return "cancel-rejected " + order(e->orderId);
		if (const auto* e{std::get_if<equili::ChainCancelApplied>(&event.body)}) return "chain-cancel " + account(e->account) + " " + (e->cancelledOrderId == 0 ? "none" : order(e->cancelledOrderId)) + " (hash " + LabelOf(e->orderHash) + ")";
		if (const auto* e{std::get_if<equili::CancelAllDone>(&event.body)}) return "cancel-all-done " + account(e->account) + " " + std::to_string(e->cancelledCount);
		if (const auto* e{std::get_if<equili::WithdrawalApproved>(&event.body)}) return "withdrawal " + account(e->account) + " " + AssetSymbol(e->asset) + " " + FromAtoms(e->amount, Decimals(e->asset)) + (e->forced ? " forced" : "");
		if (const auto* e{std::get_if<equili::WithdrawalRejected>(&event.body)}) return "withdrawal-rejected " + account(e->account) + " " + equili::Name(e->reason);
		if (const auto* e{std::get_if<equili::LevelChanged>(&event.body)}) return "level " + MarketSymbol(e->marketId) + (e->side == equili::Side::Buy ? " bid " : " ask ") + PriceText(e->price, MarketById(e->marketId)) + " qty=" + QuantityText(e->totalQuantity, MarketById(e->marketId)) + " orders=" + std::to_string(e->orderCount);
		if (const auto* e{std::get_if<equili::BalanceChanged>(&event.body)}) return "balance " + account(e->account) + " " + AssetSymbol(e->asset) + " available=" + FromAtoms(e->available, Decimals(e->asset)) + " locked=" + FromAtoms(e->locked, Decimals(e->asset));
		if (const auto* e{std::get_if<equili::MarketFeesChanged>(&event.body)}) return "market-fees " + MarketSymbol(e->marketId) + " taker=" + std::to_string(e->takerFeeBps) + " maker=" + std::to_string(e->makerFeeBps);
		if (const auto* e{std::get_if<equili::MarketStatusChanged>(&event.body)}) return "market-status " + MarketSymbol(e->marketId) + " " + equili::Name(e->status);
		if (const auto* e{std::get_if<equili::AdminRejected>(&event.body)}) return std::string{"admin-rejected "} + equili::Name(e->commandType) + " " + equili::Name(e->reason);
		return "an event of another kind";
	}
}

int main(const int argc, char* argv[])
{
	int passed{};
	for (int i{1}; i < argc; ++i)
	{
		ScenarioRunner runner{};
		try
		{
			runner.Run(argv[i]);
			std::cout << "PASS " << argv[i] << '\n';
			++passed;
		}
		catch (const std::exception& error)
		{
			std::cout << "FAIL " << argv[i] << ", " << error.what() << '\n';
		}
	}
	std::cout << passed << " of " << argc - 1 << " scenarios passed\n";
	return passed == argc - 1 ? 0 : 1;
}
