#pragma once

#include "codec.hpp"

#include <filesystem>
#include <span>

namespace equili
{
	Bytes ReadFile(const std::filesystem::path&);
	void WriteAll(int, std::span<const std::uint8_t>);
	void SyncFolder(const std::filesystem::path&);
	void WriteFileAtomically(const std::filesystem::path&, std::span<const std::uint8_t>);
}
