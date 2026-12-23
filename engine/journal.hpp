#pragma once

#include "codec.hpp"
#include "commands.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace equili
{
	constexpr std::array<std::uint8_t, 8> JournalHeader{'E', 'Q', 'J', 'L', 1, 0, 0, 0};
	constexpr std::size_t RecordHeaderSize{12};

	enum class JournalStatus : std::uint8_t
	{
		Complete,
		TornTail,
		Damaged
	};

	struct JournalContents
	{
		std::vector<Command> commands{};
		std::size_t validBytes{};
		JournalStatus status{};
		std::string problem{};
	};

	class JournalWriter
	{
	public:
		JournalWriter(const std::filesystem::path&, const JournalContents&);
		~JournalWriter();

		JournalWriter(const JournalWriter&) = delete;
		JournalWriter& operator=(const JournalWriter&) = delete;

		void Append(const Command&);
		void Sync();

	private:
		int file{-1};
		Bytes pending{};
	};

	std::uint32_t Crc32c(std::span<const std::uint8_t>);
	Bytes Frame(const Command&);
	JournalContents ParseJournal(std::span<const std::uint8_t>);
	JournalContents ReadJournal(const std::filesystem::path&);
}
