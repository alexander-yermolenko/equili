#include "sequencer.hpp"
#include "commands.hpp"
#include "events.hpp"
#include "fatal.hpp"
#include "journal.hpp"
#include "matching_engine.hpp"
#include "types.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace equili
{
	Sequencer::Sequencer(const std::filesystem::path& path)
	{
		const JournalContents contents{ReadJournal(path)};
		if (contents.status == JournalStatus::Damaged) Fatal(("the journal is damaged, " + contents.problem).c_str());
		for (const Command& command : contents.commands)
		{
			engine.Apply(command);
			lastSeq = command.seq;
			lastTime = command.timestamp;
		}
		replayed = engine.TakeEvents();
		journal.emplace(path, contents);
	}

	std::vector<Event> Sequencer::Submit(const CommandBody& body, const Time clock)
	{
		const Command command{.seq = lastSeq + 1, .timestamp = std::max(clock, lastTime), .body = body};
		journal->Append(command);
		journal->Sync();
		engine.Apply(command);
		lastSeq = command.seq;
		lastTime = command.timestamp;
		return engine.TakeEvents();
	}

	std::vector<Event> Sequencer::TakeReplayed()
	{
		return std::exchange(replayed, {});
	}

	const MatchingEngine& Sequencer::Engine() const
	{
		return engine;
	}

	std::uint64_t Sequencer::LastSeq() const
	{
		return lastSeq;
	}
}
