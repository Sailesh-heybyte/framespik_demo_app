#include "event_memory.h"

#include <stdexcept>

namespace fpk::edit {

void eventMemoryLoad(const std::string &) { throw std::runtime_error("event_memory::load"); }

}  // namespace fpk::edit
