#pragma once

#include "commands.hpp"
#include "events.hpp"
#include "journal.hpp"
#include "matching_engine.hpp"
#include "types.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <vector>

namespace equili
{
	std::filesystem::path SnapshotFile(const std::filesystem::path&, std::uint64_t);
	std::filesystem::path JournalFile(const std::filesystem::path&, std::uint64_t);

	class Sequencer
	{
	public:
		explicit Sequencer(const std::filesystem::path&);

		std::vector<Event> Submit(const CommandBody&, Time);
		void TakeSnapshot();
		std::vector<Event> TakeReplayed();
		const MatchingEngine& Engine() const;
		std::uint64_t LastSeq() const;

	private:
		std::filesystem::path folder{};
		MatchingEngine engine{};
		std::optional<JournalWriter> journal{};
		std::vector<Event> replayed{};
		std::uint64_t lastSeq{};
		Time lastTime{};
	};
}
