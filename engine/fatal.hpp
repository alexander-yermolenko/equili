#pragma once

#include <cstdlib>
#include <iostream>

namespace equili
{
	[[noreturn]] inline void Fatal(const char* message)
	{
		std::cerr << "FATAL: " << message << '\n';
		std::abort();
	}
}
