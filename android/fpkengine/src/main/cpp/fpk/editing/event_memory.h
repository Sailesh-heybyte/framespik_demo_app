#pragma once

#include <string>

namespace fpk::edit {

// event_memory.load. Throws: the store format is not translated.
void eventMemoryLoad(const std::string &eventDir);

}  // namespace fpk::edit
