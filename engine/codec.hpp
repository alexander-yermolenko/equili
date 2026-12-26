#pragma once

#include "commands.hpp"
#include "types.hpp"

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace equili
{
	using Bytes = std::vector<std::uint8_t>;

	template <typename T>
	concept FixedNumber = std::same_as<T, std::uint8_t> || std::same_as<T, std::uint16_t> || std::same_as<T, std::uint32_t> || std::same_as<T, std::uint64_t> || std::same_as<T, std::int64_t> || std::same_as<T, Amount>;

	class Writer
	{
	public:
		template <FixedNumber T>
		Writer& operator<<(const T value)
		{
			return Number(static_cast<Amount>(value), sizeof(T));
		}

		Writer& operator<<(const Address&);
		Writer& operator<<(const Hash&);
		Writer& operator<<(const std::string&);
		Writer& operator<<(Side);
		Writer& operator<<(TimeInForce);
		Writer& operator<<(MarketStatus);

		Bytes Take();

	private:
		Writer& Number(Amount, std::size_t);

		Bytes bytes{};
	};

	class Reader
	{
	public:
		explicit Reader(std::span<const std::uint8_t>);

		template <FixedNumber T>
		Reader& operator>>(T& value)
		{
			value = static_cast<T>(Number(sizeof(T)));
			return *this;
		}

		Reader& operator>>(Address&);
		Reader& operator>>(Hash&);
		Reader& operator>>(std::string&);
		Reader& operator>>(Side&);
		Reader& operator>>(TimeInForce&);
		Reader& operator>>(MarketStatus&);

		void Fail();
		bool Failed() const;
		bool AtEnd() const;

	private:
		std::span<const std::uint8_t> Take(std::size_t);
		Amount Number(std::size_t);

		std::span<const std::uint8_t> data{};
		std::size_t position{};
		bool failed{};
	};

		Writer& operator<<(Writer&, const Init&);
	Reader& operator>>(Reader&, Init&);
	Writer& operator<<(Writer&, const MarketConfig&);
	Reader& operator>>(Reader&, MarketConfig&);
	Bytes Encode(const Command&);
	std::optional<Command> Decode(std::span<const std::uint8_t>);
}
