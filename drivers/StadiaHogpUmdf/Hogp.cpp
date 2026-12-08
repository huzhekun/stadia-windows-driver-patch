#include "Hogp.h"

namespace stadia {

bool ReadReportLengths(const AttributeValue& map, ReportLengths& lengths) noexcept {
    // Count wire bits across all Main items for each numbered report. Only
    // these three Global items affect its size, including across Push/Pop.
    struct Globals { UINT32 size, count, id; } global{};
    Globals stack[MaxAttributeBytes]{};
    UINT32 depth = 0;
    UINT32 reportBits[3][256]{};
    if (!map.length || map.length > sizeof(map.bytes)) {
        return false;
    }

    for (UINT32 i = 0; i < map.length;) {
        const BYTE prefix = map.bytes[i++];
        if (prefix == 0xfe) {
            if (map.length - i < 2 || map.bytes[i] > map.length - i - 2) {
                return false;
            }
            i += 2 + map.bytes[i];
            continue;
        }
        const UINT32 size = (prefix & 3) == 3 ? 4 : prefix & 3;
        if (size > map.length - i) {
            return false;
        }
        UINT32 data = 0;
        for (UINT32 byte = 0; byte < size; ++byte) {
            data |= static_cast<UINT32>(map.bytes[i++]) << (8 * byte);
        }

        const BYTE tag = prefix & 0xfc;
        switch (tag) {
        case 0x74: global.size = data; break;
        case 0x94: global.count = data; break;
        case 0x84:
            if (!data || data > 255) {
                return false;
            }
            global.id = data;
            break;
        case 0xa4: stack[depth++] = global; break;
        case 0xb4:
            if (!depth) {
                return false;
            }
            global = stack[--depth];
            break;
        case 0x80: // Input
        case 0x90: // Output
        case 0xb0: { // Feature
            const UINT32 typeIndex = tag == 0x80 ? 0 : tag == 0x90 ? 1 : 2;
            UINT32& total = reportBits[typeIndex][global.id];
            const UINT64 bits = static_cast<UINT64>(global.size) * global.count;
            if (!global.id || bits > MaxAttributeBytes * 8 - total) {
                return false;
            }
            total += static_cast<UINT32>(bits);
            break;
        }
        }
    }

    if (depth) {
        return false;
    }
    for (UINT32 type = 0; type < 3; ++type) {
        for (UINT32 id = 0; id < 256; ++id) {
            lengths.payloadBytes[type][id] = static_cast<USHORT>((reportBits[type][id] + 7) / 8);
        }
    }
    return true;
}

} // namespace stadia
