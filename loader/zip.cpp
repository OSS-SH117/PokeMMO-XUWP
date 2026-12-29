#include "zip.h"

#include <algorithm>
#include <array>

namespace zip {
namespace {

uint32_t read16(const uint8_t* p) { return p[0] | static_cast<uint32_t>(p[1]) << 8; }
uint32_t read32(const uint8_t* p) { return read16(p) | read16(p + 2) << 16; }

bool safeName(const std::string& name) {
    if (name.empty() || name.front() == '/') return false;
    size_t start = 0;
    for (size_t i = 0; i <= name.size(); ++i) {
        if (i < name.size() && name[i] != '/') {
            const auto c = static_cast<unsigned char>(name[i]);
            if (c < 32 || c == ':' || c == '\\') return false;
            continue;
        }
        const std::string part = name.substr(start, i - start);
        if (part == "." || part == ".." || (part.empty() && i < name.size())) return false;
        start = i + 1;
    }
    return true;
}

uint32_t crc32(const std::vector<uint8_t>& d) {
    static const std::array<uint32_t, 256> table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    uint32_t c = 0xFFFFFFFFu;
    for (const uint8_t o : d) c = table[(c ^ o) & 0xFF] ^ (c >> 8);
    return ~c;
}

// ---- DEFLATE (RFC 1951) ---------------------------------------------------------------------------------------------------

struct Bits {
    const uint8_t* p;
    const uint8_t* ending;
    uint64_t buffer = 0;
    int itemCount = 0;
    bool ok = true;

    uint32_t fetch(int k) {
        while (itemCount < k) {
            if (p == ending) { ok = false; return 0; }
            buffer |= static_cast<uint64_t>(*p++) << itemCount;
            itemCount += 8;
        }
        const auto v = static_cast<uint32_t>(buffer & ((uint64_t{1} << k) - 1));
        buffer >>= k;
        itemCount -= k;
        return v;
    }
};

struct Huffman {
    std::array<uint16_t, 16> itemCount{};
    std::array<uint16_t, 288> symbols{};

    bool build(const uint8_t* lengths, int n) {
        itemCount.fill(0);
        for (int i = 0; i < n; ++i) ++itemCount[lengths[i]];
        itemCount[0] = 0;
        int remaining = 1;
        std::array<uint16_t, 16> position{};
        for (size_t l = 1; l < 16; ++l) {
            remaining = remaining * 2 - itemCount[l];
            if (remaining < 0) return false;
            if (l < 15) position[l + 1] = static_cast<uint16_t>(position[l] + itemCount[l]);
        }
        for (int i = 0; i < n; ++i)
            if (lengths[i]) symbols[position[lengths[i]]++] = static_cast<uint16_t>(i);
        return true;
    }

    int fetch(Bits& b) const {
        int code = 0, firstEntry = 0, index = 0;
        for (size_t l = 1; l < 16; ++l) {
            code |= static_cast<int>(b.fetch(1));
            if (!b.ok) return -1;
            const int n = itemCount[l];
            if (code - n < firstEntry) return symbols[static_cast<size_t>(index + code - firstEntry)];
            index += n;
            firstEntry = (firstEntry + n) << 1;
            code <<= 1;
        }
        return -1;
    }
};

bool compressedBlock(Bits& b, const Huffman& literals, const Huffman& distances, std::vector<uint8_t>& s, size_t limit) {
    static const uint16_t BASE_L[] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const uint8_t LEN_EXTRA[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const uint16_t BASE_D[] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
                                      8193, 12289, 16385, 24577};
    static const uint8_t DIST_EXTRA[] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    for (;;) {
        const int l = literals.fetch(b);
        if (l < 0) return false;
        if (l == 256) return true;
        if (l < 256) {
            if (s.size() >= limit) return false;
            s.push_back(static_cast<uint8_t>(l));
            continue;
        }
        if (l > 285) return false;
        size_t length = BASE_L[l - 257];
        length += b.fetch(LEN_EXTRA[l - 257]);
        const int d = distances.fetch(b);
        if (d < 0 || d > 29) return false;
        size_t distance = BASE_D[d];
        distance += b.fetch(DIST_EXTRA[d]);
        if (!b.ok || distance > s.size() || s.size() + length > limit) return false;
        for (size_t i = s.size() - distance; length; --length, ++i) {
            const uint8_t o = s[i];
            s.push_back(o);
        }
    }
}

bool readTables(Bits& b, Huffman& literals, Huffman& distances) {
    static const uint8_t CODE_ORDER[] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    const int literalCodes = static_cast<int>(b.fetch(5)) + 257, distanceCodes = static_cast<int>(b.fetch(5)) + 1, lengthCodes = static_cast<int>(b.fetch(4)) + 4;
    if (!b.ok || literalCodes > 286 || distanceCodes > 30) return false;
    std::array<uint8_t, 320> lengths{};
    for (int i = 0; i < lengthCodes; ++i) lengths[CODE_ORDER[i]] = static_cast<uint8_t>(b.fetch(3));
    Huffman codes;
    if (!b.ok || !codes.build(lengths.data(), 19)) return false;
    lengths.fill(0);
    for (int i = 0; i < literalCodes + distanceCodes;) {
        const int s = codes.fetch(b);
        if (s < 0) return false;
        if (s < 16) { lengths[static_cast<size_t>(i++)] = static_cast<uint8_t>(s); continue; }
        uint8_t value = 0;
        int times = 0;
        if (s == 16) {
            if (i == 0) return false;
            value = lengths[static_cast<size_t>(i - 1)];
            times = 3 + static_cast<int>(b.fetch(2));
        } else {
            times = s == 17 ? 3 + static_cast<int>(b.fetch(3)) : 11 + static_cast<int>(b.fetch(7));
        }
        if (!b.ok || i + times > literalCodes + distanceCodes) return false;
        while (times--) lengths[static_cast<size_t>(i++)] = value;
    }
    return literals.build(lengths.data(), literalCodes) && distances.build(lengths.data() + literalCodes, distanceCodes);
}

bool inflate(const uint8_t* d, size_t n, std::vector<uint8_t>& s, size_t limit) {
    Bits b{d, d + n};
    for (bool last = false; !last;) {
        last = b.fetch(1) != 0;
        const uint32_t type = b.fetch(2);
        if (!b.ok) return false;
        if (type == 0) {
            b.fetch(b.itemCount % 8);
            const uint32_t byteSize = b.fetch(16), complementSize = b.fetch(16);
            if (!b.ok || byteSize != (complementSize ^ 0xFFFFu) || s.size() + byteSize > limit) return false;
            for (uint32_t i = 0; i < byteSize; ++i) s.push_back(static_cast<uint8_t>(b.fetch(8)));
            if (!b.ok) return false;
            continue;
        }
        Huffman literals, distances;
        if (type == 1) {
            std::array<uint8_t, 288> l{};
            for (size_t i = 0; i < 288; ++i) l[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
            std::array<uint8_t, 30> dist{};
            dist.fill(5);
            if (!literals.build(l.data(), 288) || !distances.build(dist.data(), 30)) return false;
        } else if (type != 2 || !readTables(b, literals, distances)) {
            return false;
        }
        if (!compressedBlock(b, literals, distances, s, limit)) return false;
    }
    return true;
}

}  // namespace

bool enumerate(const uint8_t* d, size_t n, std::vector<Entry>& entries, std::string& cause) {
    entries.clear();
    if (n < 22) { cause = "archive too short"; return false; }
    size_t ending = n - 22;
    const size_t minimum = ending > 65535 ? ending - 65535 : 0;
    while (read32(d + ending) != 0x06054B50u) {
        if (ending == minimum) { cause = "end of archive not found: incomplete download?"; return false; }
        --ending;
    }
    const uint32_t itemCount = read16(d + ending + 10);
    size_t p = read32(d + ending + 16);
    if (itemCount == 0xFFFFu || p == 0xFFFFFFFFu) { cause = "ZIP64 format not supported"; return false; }
    for (uint32_t i = 0; i < itemCount; ++i) {
        if (p > n || n - p < 46 || read32(d + p) != 0x02014B50u) { cause = "archive directory damaged"; return false; }
        const uint32_t flags = read16(d + p + 8), nameSize = read16(d + p + 28), extraSize = read16(d + p + 30), commentSize = read16(d + p + 32);
        if (n - p - 46 < static_cast<size_t>(nameSize) + extraSize + commentSize) { cause = "archive directory damaged"; return false; }
        Entry e;
        e.method = static_cast<uint16_t>(read16(d + p + 10));
        e.crc = read32(d + p + 16);
        e.compressedSize = read32(d + p + 20);
        e.byteSize = read32(d + p + 24);
        const size_t local = read32(d + p + 42);
        e.name.assign(reinterpret_cast<const char*>(d + p + 46), nameSize);
        std::replace(e.name.begin(), e.name.end(), '\\', '/');
        if (!safeName(e.name)) { cause = "path refused in the archive"; return false; }
        if (flags & 1) { cause = "encrypted archive"; return false; }
        if (e.method != 0 && e.method != 8) { cause = "compression not supported: " + e.name; return false; }
        if (local > n || n - local < 30 || read32(d + local) != 0x04034B50u) { cause = "damaged entry: " + e.name; return false; }
        e.position = local + 30 + read16(d + local + 26) + read16(d + local + 28);
        if (e.position > n || n - e.position < e.compressedSize) { cause = "truncated entry: " + e.name; return false; }
        entries.push_back(e);
        p += 46 + static_cast<size_t>(nameSize) + extraSize + commentSize;
    }
    return true;
}

bool decompress(const uint8_t* d, size_t n, const Entry& e, std::vector<uint8_t>& output, std::string& cause) {
    output.clear();
    if (e.position > n || n - e.position < e.compressedSize) { cause = "truncated entry: " + e.name; return false; }
    // An absurd declared size must not exhaust the memory: DEFLATE never exceeds a ratio of 1032.
    if (e.byteSize / 1032 > e.compressedSize) { cause = "inconsistent size: " + e.name; return false; }
    const uint8_t* start = d + e.position;
    output.reserve(e.byteSize);
    if (e.method == 0) output.assign(start, start + e.compressedSize);
    else if (!inflate(start, e.compressedSize, output, e.byteSize)) { cause = "damaged data: " + e.name; return false; }
    if (output.size() != e.byteSize || crc32(output) != e.crc) { cause = "incorrect CRC: " + e.name; return false; }
    return true;
}

}  // namespace zip
