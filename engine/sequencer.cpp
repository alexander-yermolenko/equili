#include "sequencer.hpp"
#include "commands.hpp"
#include "engine_state.hpp"
#include "events.hpp"
#include "fatal.hpp"
#include "files.hpp"
#include "journal.hpp"
#include "matching_engine.hpp"
#include "snapshot.hpp"
#include "types.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace equili
{
	namespace
	{
		std::filesystem::path Numbered(const std::filesystem::path& folder, const std::string& prefix, const std::uint64_t seq, const std::string& extension)
		{
			std::string digits{std::to_string(seq)};
			digits.insert(0, 20 - digits.size(), '0');
			return folder / (prefix + digits + extension);
		}

		std::vector<std::uint64_t> SeqsOf(const std::filesystem::path& folder, const std::string& prefix, const std::string& extension)
		{
			std::vector<std::uint64_t> seqs{};
			for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator{folder})
			{
				const std::string name{entry.path().filename().string()};
				if (name.size() != prefix.size() + 20 + extension.size() || !name.starts_with(prefix) || !name.ends_with(extension)) continue;
				const char* digits{name.data() + prefix.size()};
				std::uint64_t seq{};
				const auto [end, error]{std::from_chars(digits, digits + 20, seq)};
				if (error == std::errc{} && end == digits + 20) seqs.push_back(seq);
			}
			std::ranges::sort(seqs);
			return seqs;
		}
	}

	std::filesystem::path SnapshotFile(const std::filesystem::path& folder, const std::uint64_t seq)
	{
		return Numbered(folder, "snapshot-", seq, ".eqs");
	}

	std::filesystem::path JournalFile(const std::filesystem::path& folder, const std::uint64_t seq)
	{
		return Numbered(folder, "journal-", seq, ".eqj");
	}

	Sequencer::Sequencer(const std::filesystem::path& where) : folder{where}
	{
		std::filesystem::create_directories(folder);
		const std::vector<std::uint64_t> snapshots{SeqsOf(folder, "snapshot-", ".eqs")};
		std::uint64_t start{};
		if (!snapshots.empty())
		{
			start = snapshots.back();
			const std::optional<EngineState> state{DecodeSnapshot(ReadFile(SnapshotFile(folder, start)))};
			if (!state.has_value() || state->lastSeq != start) Fatal((SnapshotFile(folder, start).string() + " is damaged: move it out of the folder to start from the one before").c_str());
			engine = MatchingEngine{*state};
			lastSeq = state->lastSeq;
			lastTime = state->now;
		}
		std::vector<std::uint64_t> journals{SeqsOf(folder, "journal-", ".eqj")};
		std::erase_if(journals, [start](const std::uint64_t seq) { return seq < start; });
		if (journals.empty()) journals.push_back(start);
		JournalContents contents{};
		for (const std::uint64_t first : journals)
		{
			contents = ReadJournal(JournalFile(folder, first));
			const bool newest{first == journals.back()};
			if (contents.status == JournalStatus::Damaged || (!newest && contents.status != JournalStatus::Complete)) Fatal((JournalFile(folder, first).string() + " is damaged, " + contents.problem).c_str());
			for (const Command& command : contents.commands)
			{
				engine.Apply(command);
				lastSeq = command.seq;
				lastTime = command.timestamp;
			}
		}
		replayed = engine.TakeEvents();
		journal.emplace(JournalFile(folder, journals.back()), contents);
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

	void Sequencer::TakeSnapshot()
	{
		journal->Sync();
		WriteFileAtomically(SnapshotFile(folder, lastSeq), EncodeSnapshot(engine.State()));
		journal.reset();
		journal.emplace(JournalFile(folder, lastSeq), JournalContents{});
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
