// Loads the client with LoadLibrary, links its imports and hooks some of them.
#pragma once
#include <string>
#include <vector>

#include "pe.h"
#include "platform.h"

struct Module {
    uint8_t* base = nullptr;
    size_t byteSize = 0;
    ImagePe pe;                              // read from the image in memory
    std::vector<std::string> absentImports;  // imports linked to a stub
};

// Links the imports, but does not call the entry point.
bool loadWithSystem(const std::wstring& filePath, Module& module, std::string& cause);

// Import to replace. `number` is for DLLs imported by number (ws2_32); `originalFunction` receives the original address.
struct Hook {
    const char* dll;      // nullptr: all of them
    const char* name;
    uint16_t number;      // 0: none
    void* address;
    void** originalFunction;       // nullptr: not needed
    bool required;
};
// All or nothing for required hooks: if one of them is missing, no import is modified.
bool hookImports(Module& module, const std::vector<Hook>& hooks, std::string& cause);

// Describes a module already loaded by Windows.
bool openModule(HMODULE loadedModule, Module& module, std::string& cause);

// Missing imports actually called since startup.
std::vector<std::string> calledMissingImports();
