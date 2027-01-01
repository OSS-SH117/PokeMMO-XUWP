// Checks the client files. They normally come from the tools menu. If the official ZIP was put in LocalState by hand, installs it into
// LocalState\client: useful on a console that cannot download it.
#pragma once
#include <string>

namespace setup {

// True if the complete client is in place. Otherwise `cause` says what to do.
bool verifyClient(std::string& cause);

// True if PokeMMO-Client.zip is in LocalState.
bool archiveAvailable();

}  // namespace setup
