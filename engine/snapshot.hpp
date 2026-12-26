#pragma once

#include "codec.hpp"
#include "engine_state.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace equili
{
	constexpr std::array<std::uint8_t, 8> SnapshotHeader{'E', 'Q', 'S', 'N', 1, 0, 0, 0};

	Bytes EncodeSnapshot(const EngineState&);
	std::optional<EngineState> DecodeSnapshot(std::span<const std::uint8_t>);
}
