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
	class Sequencer
	{
	public:
		explicit Sequencer(const std::filesystem::path&);

		std::vector<Event> Submit(const CommandBody&, Time);
		std::vector<Event> TakeReplayed();
		const MatchingEngine& Engine() const;
		std::uint64_t LastSeq() const;

	private:
		MatchingEngine engine{};
		std::optional<JournalWriter> journal{};
		std::vector<Event> replayed{};
		std::uint64_t lastSeq{};
		Time lastTime{};
	};
}
