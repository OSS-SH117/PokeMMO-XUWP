#include "storage.h"

#include "../src/platform.h"

namespace storage {
namespace {

bool acceptsFiles(const std::wstring& folder, DWORD& error) {
    const std::wstring trial = folder + L"\\.pokemmo-xuwp-write-test";
    if (!writeFile(trial, "ok", 2, false, error)) return false;
    DeleteFileW(trial.c_str());
    return true;
}

}  // namespace

bool holdsClient(const std::wstring& folder) {
    return fileExists(folder + L"\\PokeMMO.exe") && fileExists(folder + L"\\data\\resources.zip");
}

std::wstring firstUsable(const std::vector<std::wstring>& folders, std::vector<std::string>& notes) {
    for (const auto& folder : folders) {
        const std::string name = toUtf8(folder);
        WIN32_FILE_ATTRIBUTE_DATA a{};
        DWORD error = 0;
        if (!GetFileAttributesExW(folder.c_str(), GetFileExInfoStandard, &a)) {
            error = GetLastError();
            notes.push_back(name + format(": not available, error %lu", error));
        } else if (!holdsClient(folder)) {
            notes.push_back(name + ": found, but PokeMMO.exe or data\\resources.zip is missing or unreadable");
        } else if (!acceptsFiles(folder, error)) {
            notes.push_back(name + format(": client found, but the folder is read-only, error %lu", error));
        } else {
            notes.push_back(name + ": client found, used");
            return folder;
        }
    }
    return {};
}

std::wstring firstInstallable(const std::vector<std::wstring>& folders) {
    for (const auto& folder : folders) {
        WIN32_FILE_ATTRIBUTE_DATA a{};
        DWORD error = 0;
        if (GetFileAttributesExW(folder.c_str(), GetFileExInfoStandard, &a) && acceptsFiles(folder, error)) return folder;
    }
    for (const auto& folder : folders) {
        WIN32_FILE_ATTRIBUTE_DATA a{};
        DWORD error = 0;
        if (!GetFileAttributesExW(folder.c_str(), GetFileExInfoStandard, &a) && acceptsFiles(folder.substr(0, folder.rfind(L'\\')), error)) return folder;
    }
    return {};
}

std::vector<std::wstring> usbFolders() {
    std::vector<std::wstring> folders;
    for (const wchar_t* drive : {L"E:", L"F:", L"G:"}) folders.push_back(std::wstring(drive) + L"\\PokeMMO-Client");
    return folders;
}

}  // namespace storage
