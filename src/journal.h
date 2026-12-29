// Journal written to LocalState, readable through the Device Portal.
#pragma once
#include <string>

namespace journal {

void line(const std::string& text);
void step(const std::string& text);  // line + marker kept in case of a sudden stop

}  // namespace journal
