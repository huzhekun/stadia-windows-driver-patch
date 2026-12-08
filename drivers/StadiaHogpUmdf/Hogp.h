#pragma once

#include <Windows.h>

namespace stadia {

constexpr USHORT VendorId = 0x18d1;
constexpr USHORT ProductId = 0x9400;
constexpr BYTE RumbleId = 0x05;
constexpr UINT32 RumbleBytes = 4;
constexpr UINT32 MaxAttributeBytes = 512;

enum class ReportType : BYTE { Input = 1, Output = 2, Feature = 3 };

struct AttributeValue {
    UINT32 length;
    BYTE bytes[MaxAttributeBytes];
};

struct HidMetadata {
    USHORT hidVersion;
    BYTE countryCode;
    AttributeValue reportMap;
};

struct ReportLengths {
    USHORT payloadBytes[3][256];

    USHORT Get(ReportType type, BYTE id) const noexcept {
        return payloadBytes[static_cast<BYTE>(type) - 1][id];
    }
};

bool ReadReportLengths(const AttributeValue& map, ReportLengths& lengths) noexcept;

} // namespace stadia
