#include "files.hpp"
#include "codec.hpp"
#include "fatal.hpp"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>

#include <fcntl.h>
#include <unistd.h>

namespace equili
{
	Bytes ReadFile(const std::filesystem::path& path)
	{
		std::ifstream file{path, std::ios::binary};
		Bytes bytes(std::filesystem::file_size(path));
		file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
		if (!file) Fatal(("can't read " + path.string()).c_str());
		return bytes;
	}

	void WriteAll(const int file, std::span<const std::uint8_t> bytes)
	{
		while (!bytes.empty())
		{
			const ssize_t written{::write(file, bytes.data(), bytes.size())};
			if (written < 0 && errno == EINTR) continue;
			if (written <= 0) Fatal("can't write a file");
			bytes = bytes.subspan(static_cast<std::size_t>(written));
		}
	}

	void SyncFolder(const std::filesystem::path& folder)
	{
		const int handle{::open(folder.empty() ? "." : folder.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
		if (handle < 0 || ::fsync(handle) != 0) Fatal(("can't sync the folder " + folder.string()).c_str());
		::close(handle);
	}

	void WriteFileAtomically(const std::filesystem::path& path, const std::span<const std::uint8_t> bytes)
	{
		std::filesystem::path temporary{path};
		temporary += ".tmp";
		const int file{::open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644)};
		if (file < 0) Fatal(("can't create " + temporary.string()).c_str());
		WriteAll(file, bytes);
		if (::fsync(file) != 0) Fatal(("can't sync " + temporary.string()).c_str());
		::close(file);
		std::filesystem::rename(temporary, path);
		SyncFolder(path.parent_path());
	}
}
