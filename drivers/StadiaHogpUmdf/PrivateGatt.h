#pragma once

#include "Hogp.h"

namespace stadia {

class GattSession;

// The session and all WinRT calls belong to one initialized MTA thread.
// The two callbacks may run on COM threads and must only copy data or signal.
struct GattEvents {
    void* context;
    void (*input)(void* context, BYTE id, const AttributeValue& value) noexcept;
    void (*statusChanged)(void* context) noexcept;
};

void RegisterTrace() noexcept;
void UnregisterTrace() noexcept;
void Trace(const char* stage, HRESULT result, UINT32 detail = 0) noexcept;

HRESULT OpenGatt(UINT64 address, USHORT serviceHandle, HANDLE stop, const GattEvents& events,
                 HidMetadata& metadata, ReportLengths& lengths, GattSession*& session) noexcept;
HRESULT RefreshNotifications(GattSession& session, bool& connected) noexcept;
HRESULT ReadReport(GattSession& session, ReportType type, BYTE id, AttributeValue& value) noexcept;
HRESULT WriteReport(GattSession& session, ReportType type, BYTE id, const BYTE* data, UINT32 size) noexcept;
void CloseGatt(GattSession* session) noexcept;

} // namespace stadia
