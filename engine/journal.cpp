#include "journal.hpp"
#include "codec.hpp"
#include "commands.hpp"
#include "fatal.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <span>
#include <string>
#include <utility>

#include <fcntl.h>
#include <unistd.h>

namespace equili
{
	namespace
	{
		constexpr std::array<std::uint32_t, 256> crcTable{[]
		{
			std::array<std::uint32_t, 256> table{};
			for (std::uint32_t i{}; i < table.size(); ++i)
			{
				std::uint32_t crc{i};
				for (int bit{}; bit < 8; ++bit) crc = (crc & 1) != 0 ? (crc >> 1) ^ 0x82F63B78 : crc >> 1;
				table[i] = crc;
			}
			return table;
		}()};

		void AddBytes(Bytes& bytes, const std::span<const std::uint8_t> more)
		{
			bytes.insert(bytes.end(), more.begin(), more.end());
		}

		bool OnlyZeros(const std::span<const std::uint8_t> bytes)
		{
			return std::ranges::all_of(bytes, [](const std::uint8_t byte) { return byte == 0; });
		}

		JournalContents Stop(JournalContents journal, const JournalStatus status, const std::string& what)
		{
			journal.status = status;
			journal.problem = "byte " + std::to_string(journal.validBytes) + ": " + what;
			return journal;
		}

		void SyncFolder(const std::filesystem::path& folder)
		{
			const int handle{::open(folder.empty() ? "." : folder.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
			if (handle < 0 || ::fsync(handle) != 0) Fatal("can't sync the journal's folder");
			::close(handle);
		}
	}

	JournalWriter::JournalWriter(const std::filesystem::path& path, const JournalContents& journal)
	{
		if (journal.status == JournalStatus::Damaged) Fatal("the journal is damaged: a person has to look at it first");
		const bool isNew{!std::filesystem::exists(path)};
		file = ::open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
		if (file < 0) Fatal("can't open the journal");
		if (::ftruncate(file, static_cast<off_t>(journal.validBytes)) != 0) Fatal("can't cut the journal");
		if (journal.validBytes == 0) AddBytes(pending, JournalHeader);
		Sync();
		if (isNew) SyncFolder(path.parent_path());
	}

	JournalWriter::~JournalWriter()
	{
		Sync();
		::close(file);
	}

	void JournalWriter::Append(const Command& command)
	{
		AddBytes(pending, Frame(command));
	}

	void JournalWriter::Sync()
	{
		std::span<const std::uint8_t> rest{pending};
		while (!rest.empty())
		{
			const ssize_t written{::write(file, rest.data(), rest.size())};
			if (written < 0 && errno == EINTR) continue;
			if (written <= 0) Fatal("can't write the journal");
			rest = rest.subspan(static_cast<std::size_t>(written));
		}
		pending.clear();
		if (::fsync(file) != 0) Fatal("can't sync the journal");
	}

		std::uint32_t Crc32c(const std::span<const std::uint8_t> bytes)
	{
		std::uint32_t crc{0xFFFFFFFF};
		for (const std::uint8_t byte : bytes) crc = crcTable[(crc ^ byte) & 0xFF] ^ (crc >> 8);
		return ~crc;
	}

	Bytes Frame(const Command& command)
	{
		const Bytes payload{Encode(command)};
		Writer out{};
		out << static_cast<std::uint32_t>(payload.size());
		Bytes record{out.Take()};
		out << Crc32c(record) << Crc32c(payload);
		AddBytes(record, out.Take());
		AddBytes(record, payload);
		return record;
	}

	JournalContents ParseJournal(const std::span<const std::uint8_t> bytes)
	{
		JournalContents journal{};
		if (bytes.empty()) return journal;
		const std::size_t headerPart{std::min(bytes.size(), JournalHeader.size())};
		if (!std::ranges::equal(bytes.first(headerPart), std::span{JournalHeader}.first(headerPart))) return Stop(std::move(journal), JournalStatus::Damaged, "this isn't an Equili journal in format 1");
		if (headerPart < JournalHeader.size()) return Stop(std::move(journal), JournalStatus::TornTail, "the file header is cut short");
		journal.validBytes = JournalHeader.size();
		while (journal.validBytes < bytes.size())
		{
			const std::span<const std::uint8_t> rest{bytes.subspan(journal.validBytes)};
			if (rest.size() < RecordHeaderSize) return Stop(std::move(journal), JournalStatus::TornTail, "a record header is cut short");
			std::uint32_t length{};
			std::uint32_t lengthCheck{};
			std::uint32_t payloadCheck{};
			Reader header{rest.first(RecordHeaderSize)};
			header >> length >> lengthCheck >> payloadCheck;
			if (Crc32c(rest.first(sizeof(length))) != lengthCheck) return Stop(std::move(journal), OnlyZeros(rest) ? JournalStatus::TornTail : JournalStatus::Damaged, "a record's length fails its checksum");
			if (rest.size() - RecordHeaderSize < length) return Stop(std::move(journal), JournalStatus::TornTail, "a record is cut short");
			const std::span<const std::uint8_t> payload{rest.subspan(RecordHeaderSize, length)};
			if (Crc32c(payload) != payloadCheck) return Stop(std::move(journal), OnlyZeros(rest.subspan(RecordHeaderSize + length)) ? JournalStatus::TornTail : JournalStatus::Damaged, "a record fails its checksum");
			const std::optional<Command> command{Decode(payload)};
			if (!command.has_value()) return Stop(std::move(journal), JournalStatus::Damaged, "a record passes its checksum but isn't a command");
			journal.commands.push_back(*command);
			journal.validBytes += RecordHeaderSize + length;
		}
		return journal;
	}

	JournalContents ReadJournal(const std::filesystem::path& path)
	{
		if (!std::filesystem::exists(path)) return {};
		std::ifstream file{path, std::ios::binary};
		Bytes bytes(std::filesystem::file_size(path));
		file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
		if (!file) Fatal("can't read the journal");
		return ParseJournal(bytes);
	}
}
