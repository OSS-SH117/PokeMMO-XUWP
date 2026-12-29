// Checks the client files. Without a USB drive, installs them into LocalState\client from the official archive if needed.
#pragma once
#include <string>

namespace setup {

// True if the complete client is in place. Otherwise `cause` says what to do.
bool verifyClient(std::string& cause);

}  // namespace setup
