// winsock2.h must come before windows.h.
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>

#include "network.h"

#include <array>
#include <cstring>
#include <map>
#include <mutex>
#include <set>

#include "session.h"

namespace {

using ConnectFn = int(WSAAPI*)(SOCKET, const sockaddr*, int);
using SendtoFn = int(WSAAPI*)(SOCKET, const char*, int, int, const sockaddr*, int);
using IoctlFn = int(WSAAPI*)(SOCKET, DWORD, LPVOID, DWORD, LPVOID, DWORD, LPDWORD, LPWSAOVERLAPPED, LPWSAOVERLAPPED_COMPLETION_ROUTINE);
using GetaddrinfoFn = int(WSAAPI*)(PCSTR, PCSTR, const ADDRINFOA*, PADDRINFOA*);
using GethostnameFn = int(WSAAPI*)(char*, int);
using FreeaddrinfoFn = void(WSAAPI*)(PADDRINFOA);
using ConnectExFn = BOOL(PASCAL*)(SOCKET, const sockaddr*, int, PVOID, DWORD, LPDWORD, LPOVERLAPPED);

ConnectFn connectOriginal = nullptr;
SendtoFn sendtoOriginal = nullptr;
IoctlFn ioctlOriginal = nullptr;
GetaddrinfoFn getaddrinfoOriginal = nullptr;
GethostnameFn gethostnameOriginal = nullptr;
FreeaddrinfoFn freeaddrinfoOriginal = nullptr;
ConnectExFn connectExOriginal = nullptr;

constexpr DWORD FIND_EXTENSION = 0xC8000006;  // SIO_GET_EXTENSION_FUNCTION_POINTER
constexpr int LOCAL_FAMILY = 1;               // AF_UNIX: communication inside the process, never on the network

// True if the destination stays inside the console. An unreadable address is considered external.
bool internal(const sockaddr* a, int byteSize, std::string& text) {
    if (!a || byteSize < 2) { text = "unreadable address"; return false; }
    if (a->sa_family == LOCAL_FAMILY) { text = "local socket"; return true; }
    if (a->sa_family == AF_UNSPEC) { text = "disconnection"; return true; }
    const auto* o = reinterpret_cast<const uint8_t*>(a);
    const unsigned port = byteSize >= 4 ? static_cast<unsigned>(o[2]) << 8 | o[3] : 0;
    if (a->sa_family == AF_INET && byteSize >= 8) {
        const uint8_t* ip = o + 4;
        text = format("%u.%u.%u.%u:%u", ip[0], ip[1], ip[2], ip[3], port);
        return ip[0] == 127 || (ip[0] | ip[1] | ip[2] | ip[3]) == 0;
    }
    if (a->sa_family == AF_INET6 && byteSize >= 24) {
        const uint8_t* ip = o + 8;
        text = "[";
        for (int i = 0; i < 16; i += 2) text += format(i ? ":%x" : "%x", static_cast<unsigned>(ip[i]) << 8 | ip[i + 1]);
        text += format("]:%u", port);
        static const uint8_t zeroCount[16] = {};
        static const uint8_t ipv4[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF};
        if (std::memcmp(ip, zeroCount, 15) == 0 && ip[15] <= 1) return true;                      // :: or ::1
        return std::memcmp(ip, ipv4, 12) == 0 && (ip[12] == 127 || (ip[12] | ip[13] | ip[14] | ip[15]) == 0);
    }
    text = format("address family %d", static_cast<int>(a->sa_family));
    return false;
}

// The five servers the client queries for its news and updates. Exact names, no subdomains.
const std::set<std::string> FILE_SERVERS = {"dl.pokemmo.com", "files.pokemmo.com", "dl.pokemmo.eu", "files.pokemmo.eu", "dl.pokemmo.download"};
constexpr unsigned HTTPS_PORT = 443;
// Signing in and playing. The port is not known in advance: it is free for the addresses of these two names only, and recorded.
const std::string SIGN_IN = "loginserver.pokemmo.com", GAME = "gameserver.pokemmo.com";

// Addresses obtained for these servers, in IPv6 form (an IPv4 address becomes ::ffff:a.b.c.d).
using Address = std::array<uint8_t, 16>;
std::mutex addressMutex;
std::map<Address, std::string> allowedAddresses, gameAddresses;

// The game receives the chat address as a number, with no name to check: the ones seen in the journal, and this port only.
constexpr unsigned CHAT_PORT = 7780;
const std::set<Address> CHAT_ADDRESSES = {
    {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 185, 180, 13, 136},                                     // 185.180.13.136
    {0x2A, 0x02, 0x6E, 0xA0, 0xC8, 0x93, 0x00, 0x01, 0x00, 0x00, 0xB8, 0xE6, 0xEC, 0xC4, 0x45, 0xAD},  // 2a02:6ea0:c893:1:0:b8e6:ecc4:45ad
};

bool readAddress(const sockaddr* a, size_t byteSize, Address& address, unsigned& port) {
    if (!a || byteSize < 8) return false;
    const auto* o = reinterpret_cast<const uint8_t*>(a);
    port = static_cast<unsigned>(o[2]) << 8 | o[3];
    if (a->sa_family == AF_INET) {
        address = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, o[4], o[5], o[6], o[7]};
        return true;
    }
    if (a->sa_family != AF_INET6 || byteSize < 24) return false;
    std::memcpy(address.data(), o + 8, 16);
    return true;
}

// Remembers the addresses of an allowed server and returns how many there are.
size_t remember(const std::string& server, const ADDRINFOA* list) {
    size_t itemCount = 0;
    const std::lock_guard guard(addressMutex);
    auto& known = server == SIGN_IN || server == GAME ? gameAddresses : allowedAddresses;
    for (const ADDRINFOA* i = list; i; i = i->ai_next) {
        Address address{};
        unsigned port = 0;
        if (!readAddress(i->ai_addr, i->ai_addrlen, address, port)) continue;
        known[address] = server;
        ++itemCount;
    }
    return itemCount;
}

// Name of the allowed server this address belongs to, empty otherwise.
std::string allowedServer(const sockaddr* a, int byteSize) {
    Address address{};
    unsigned port = 0;
    if (byteSize < 0 || !readAddress(a, static_cast<size_t>(byteSize), address, port)) return {};
    if (port == CHAT_PORT && CHAT_ADDRESSES.count(address)) return "chat server";
    const std::lock_guard guard(addressMutex);
    if (const auto j = gameAddresses.find(address); j != gameAddresses.end()) return j->second + format(", port %u", port);
    if (port != HTTPS_PORT) return {};
    const auto i = allowedAddresses.find(address);
    return i == allowedAddresses.end() ? std::string() : i->second;
}

bool allow(const char* function, const sockaddr* a, int byteSize, std::string& text) {
    if (internal(a, byteSize, text)) return true;
    session::noteOnce(std::string("network REFUSED: ") + function + " to " + text);
    SetLastError(WSAENETUNREACH);  // WSASetLastError uses the same slot
    return false;
}

int WSAAPI connectWatched(SOCKET s, const sockaddr* a, int byteSize) {
    std::string text;
    const std::string server = allowedServer(a, byteSize);
    if (server.empty() && !allow("connect", a, byteSize, text)) return SOCKET_ERROR;
    const std::string target = server.empty() ? "internal network: connect" : "network ALLOWED: " + server;
    const int r = connectOriginal(s, a, byteSize);
    const DWORD error = r == 0 ? 0 : GetLastError();
    if (r == 0) session::noteOnce(target + ", connected");
    else if (error == WSAEWOULDBLOCK) session::noteOnce(target + ", connecting");
    else session::noteOnce(target + format(", failed %lu ", error) + text);
    if (r != 0) SetLastError(error);
    return r;
}

int WSAAPI sendtoWatched(SOCKET s, const char* bytes, int n, int flags, const sockaddr* a, int byteSize) {
    std::string text;
    // Without an address, the data follows the connection, which has already been checked.
    if (a && !allow("sendto", a, byteSize, text)) return SOCKET_ERROR;
    return sendtoOriginal(s, bytes, n, flags, a, byteSize);
}

BOOL PASCAL connectExWatched(SOCKET s, const sockaddr* a, int byteSize, PVOID bytes, DWORD n, LPDWORD sentBytes, LPOVERLAPPED overlapped) {
    std::string text;
    const std::string server = allowedServer(a, byteSize);
    if (!server.empty()) session::noteOnce("network ALLOWED: " + server + ", ConnectEx");
    else if (!allow("ConnectEx", a, byteSize, text)) return FALSE;
    return connectExOriginal(s, a, byteSize, bytes, n, sentBytes, overlapped);
}

int WSAAPI ioctlWatched(SOCKET s, DWORD code, LPVOID inputBuffer, DWORD inputSize, LPVOID outputBuffer, DWORD outputSize, LPDWORD returnedBytes,
                          LPWSAOVERLAPPED overlapped, LPWSAOVERLAPPED_COMPLETION_ROUTINE completion) {
    static const GUID CONNECTEX = {0x25a207b9, 0xddf3, 0x4660, {0x8e, 0xe9, 0x76, 0xe5, 0x8c, 0x74, 0x06, 0x3e}};
    static const GUID SENDMSG_GUID = {0xa441e712, 0x754f, 0x43ca, {0x84, 0xa7, 0x0d, 0xee, 0x44, 0xcf, 0x60, 0x6d}};
    const bool isLookup = code == FIND_EXTENSION && inputBuffer && inputSize >= sizeof(GUID);
    if (isLookup && std::memcmp(inputBuffer, &SENDMSG_GUID, sizeof(GUID)) == 0) {
        session::noteOnce("network: WSASendMsg reported as missing");
        SetLastError(WSAEOPNOTSUPP);
        return SOCKET_ERROR;
    }
    const int r = ioctlOriginal(s, code, inputBuffer, inputSize, outputBuffer, outputSize, returnedBytes, overlapped, completion);
    if (r == 0 && isLookup && std::memcmp(inputBuffer, &CONNECTEX, sizeof(GUID)) == 0 && outputBuffer && outputSize >= sizeof(void*)) {
        std::memcpy(&connectExOriginal, outputBuffer, sizeof(void*));
        const ConnectExFn watched = &connectExWatched;
        std::memcpy(outputBuffer, &watched, sizeof(void*));
    }
    return r;
}

int WSAAPI getaddrinfoWatched(PCSTR name, PCSTR service, const ADDRINFOA* hints, PADDRINFOA* result) {
    if (!name || !*name) return getaddrinfoOriginal(name, service, hints, result);
    char host[256] = {};
    if (gethostnameOriginal) gethostnameOriginal(host, 255);
    if (_stricmp(name, "localhost") == 0 || (host[0] && _stricmp(name, host) == 0)) return getaddrinfoOriginal(name, service, hints, result);
    // An address written as a number asks nothing of the network.
    ADDRINFOA numericHints{};
    if (hints) numericHints = *hints;
    numericHints.ai_flags |= AI_NUMERICHOST;
    if (getaddrinfoOriginal(name, service, &numericHints, result) == 0) return 0;
    std::string server = name;
    for (char& c : server)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    if (FILE_SERVERS.count(server) || server == SIGN_IN || server == GAME) {
        const int r = getaddrinfoOriginal(name, service, hints, result);
        const DWORD error = GetLastError();
        const size_t itemCount = r == 0 && result ? remember(server, *result) : 0;
        // The login server can give the game address as a number: it must already be known.
        if (server == SIGN_IN && freeaddrinfoOriginal) {
            PADDRINFOA game = nullptr;
            if (getaddrinfoOriginal(GAME.c_str(), nullptr, nullptr, &game) == 0) {
                remember(GAME, game);
                freeaddrinfoOriginal(game);
            }
        }
        session::noteOnce("network ALLOWED: lookup of " + server + (r == 0 ? format(", %zu address(es)", itemCount) : format(", failed %d", r)));
        SetLastError(error);
        return r;
    }
    session::noteOnce("network REFUSED: name lookup " + server);
    SetLastError(WSAHOST_NOT_FOUND);
    return WSAHOST_NOT_FOUND;
}

// Reachability test (ping).
DWORD WINAPI echoRefused() {
    session::noteOnce("network REFUSED: ping");
    SetLastError(ERROR_NETWORK_UNREACHABLE);
    return 0;
}

}  // namespace

namespace network {

std::vector<Hook> hooks() {
    if (const HMODULE winsock = hidden().getModuleHandle ? hidden().getModuleHandle(L"ws2_32.dll") : nullptr) {
        gethostnameOriginal = reinterpret_cast<GethostnameFn>(GetProcAddress(winsock, "gethostname"));
        freeaddrinfoOriginal = reinterpret_cast<FreeaddrinfoFn>(GetProcAddress(winsock, "freeaddrinfo"));
    }
    void* const echo = reinterpret_cast<void*>(&echoRefused);  // x64: the caller cleans the stack, the arguments are ignored
    return {
        {"ws2_32.dll", "connect", 4, reinterpret_cast<void*>(&connectWatched), reinterpret_cast<void**>(&connectOriginal), true},
        {"ws2_32.dll", "sendto", 20, reinterpret_cast<void*>(&sendtoWatched), reinterpret_cast<void**>(&sendtoOriginal), true},
        {"ws2_32.dll", "WSAIoctl", 0, reinterpret_cast<void*>(&ioctlWatched), reinterpret_cast<void**>(&ioctlOriginal), true},
        {"ws2_32.dll", "getaddrinfo", 0, reinterpret_cast<void*>(&getaddrinfoWatched), reinterpret_cast<void**>(&getaddrinfoOriginal), true},
        {"iphlpapi.dll", "IcmpSendEcho", 0, echo, nullptr, false},
        {"iphlpapi.dll", "IcmpSendEcho2Ex", 0, echo, nullptr, false},
        {"iphlpapi.dll", "Icmp6SendEcho2", 0, echo, nullptr, false},
    };
}

bool isRefusedDll(const std::string& name) {
    static const std::set<std::string> dlls = {"winhttp.dll", "wininet.dll", "urlmon.dll", "websocket.dll", "dnsapi.dll", "webio.dll"};
    return dlls.count(name) != 0;
}

bool replaceLookup(HMODULE module, const char* name, void*& address) {
    if (!module || !hidden().getModuleHandle) return false;
    const HMODULE winsock = hidden().getModuleHandle(L"ws2_32.dll");
    if (module != winsock && module != hidden().getModuleHandle(L"mswsock.dll")) return false;
    // Lookup by number: only functions 4 and 20 leave the console.
    const auto number = reinterpret_cast<uintptr_t>(name);
    const std::string key = number > 0xFFFF ? std::string(name) : number == 4 ? "connect" : number == 20 ? "sendto" : "";
    if (key == "connect") { address = reinterpret_cast<void*>(&connectWatched); return true; }
    if (key == "sendto") { address = reinterpret_cast<void*>(&sendtoWatched); return true; }
    if (key == "WSAIoctl") { address = reinterpret_cast<void*>(&ioctlWatched); return true; }
    if (key == "getaddrinfo") { address = reinterpret_cast<void*>(&getaddrinfoWatched); return true; }
    static const std::set<std::string> refusedNames = {"WSAConnect", "WSAConnectByNameA", "WSAConnectByNameW", "WSAConnectByList", "WSASendTo", "WSASendMsg",
                                                   "WSAJoinLeaf", "GetAddrInfoW", "GetAddrInfoExA", "GetAddrInfoExW", "gethostbyname", "ConnectEx"};
    if (!refusedNames.count(key)) return false;
    session::noteOnce("network REFUSED: function " + key);
    SetLastError(ERROR_PROC_NOT_FOUND);
    address = nullptr;
    return true;
}

}  // namespace network
