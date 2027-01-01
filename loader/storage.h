// Chooses where the client is: a PokeMMO-Client folder on a USB drive, or LocalState.
#pragma once
#include <string>
#include <vector>

namespace storage {

// True if the files the game cannot start without are there.
bool holdsClient(const std::wstring& folder);

// First folder that holds the client and accepts new files (settings, logs, updates); empty if there is none.
// `notes` says why each folder was kept or refused.
std::wstring firstUsable(const std::vector<std::wstring>& folders, std::vector<std::string>& notes);

// Where a client can be installed: the first folder that exists and accepts new files, otherwise the first one that can be created.
// Empty if there is none.
std::wstring firstInstallable(const std::vector<std::wstring>& folders);

// PokeMMO-Client at the root of a USB drive. The console normally calls the first one E:.
std::vector<std::wstring> usbFolders();

}  // namespace storage
