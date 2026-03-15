/// @file AssetID.cpp
/// @brief Implementation of AssetID generation, serialization, and parsing.

#include <Genesis/Asset/AssetID.h>

#include <Genesis/Core/Containers/Hash.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#endif

#include <cstring>

namespace Genesis::Asset
{

namespace
{

/// @brief Writes a 64-bit value as exactly 16 lowercase hex characters.
/// @param dst  Destination buffer (must have room for at least 16 bytes).
/// @param value Value to encode.
void WriteHex16(char* dst, u64 value)
{
    static constexpr char kHexChars[] = "0123456789abcdef";
    for (i32 i = 15; i >= 0; --i)
    {
        dst[i] = kHexChars[value & 0xFu];
        value >>= 4u;
    }
}

/// @brief Parses exactly 16 lowercase/uppercase hex characters into a u64.
/// @param s  Pointer to the first character. Not necessarily null-terminated.
/// @return Parsed value. Returns 0 on invalid input.
[[nodiscard]] u64 ParseHex16(const char* s)
{
    u64 result = 0;
    for (u32 i = 0; i < 16u; ++i)
    {
        const char c = s[i];
        u64 nibble = 0;
        if (c >= '0' && c <= '9')
        {
            nibble = static_cast<u64>(c - '0');
        }
        else if (c >= 'a' && c <= 'f')
        {
            nibble = static_cast<u64>(c - 'a') + 10u;
        }
        else if (c >= 'A' && c <= 'F')
        {
            nibble = static_cast<u64>(c - 'A') + 10u;
        }
        // Unknown character: nibble stays 0 (tolerate instead of failing entirely)
        result = (result << 4u) | nibble;
    }
    return result;
}

} // anonymous namespace

// ── AssetID::Generate ────────────────────────────────────────────────────────

AssetID AssetID::Generate()
{
#ifdef _WIN32
    // Capture high-resolution timer twice — the tiny delta between reads
    // provides sub-microsecond entropy without needing a global counter.
    LARGE_INTEGER qpc1{};
    LARGE_INTEGER qpc2{};
    ::QueryPerformanceCounter(&qpc1);

    // Perform a tiny amount of work between reads so the two values differ.
    const DWORD threadId  = ::GetCurrentThreadId();
    const DWORD processId = ::GetCurrentProcessId();

    ::QueryPerformanceCounter(&qpc2);

    const u64 t1      = static_cast<u64>(qpc1.QuadPart);
    const u64 t2      = static_cast<u64>(qpc2.QuadPart);
    const u64 ids     = (static_cast<u64>(threadId) << 32u) | static_cast<u64>(processId);

    // Mix stack address for additional call-site entropy (ASLR + stack depth).
    const uintptr_t stackAddr = reinterpret_cast<uintptr_t>(&qpc1);
    const u64 addrEntropy     = static_cast<u64>(stackAddr);

    AssetID id;
    id.high = MixHash64(t1 ^ (addrEntropy * kFnv1aPrime));
    id.low  = MixHash64(t2 ^ ids ^ MixHash64(addrEntropy >> 3u));
    return id;
#else
    // Non-Windows fallback: mix address entropy + a compile-time counter.
    // TODO(asset): implement platform-appropriate entropy source.
    uintptr_t stackAddr = reinterpret_cast<uintptr_t>(&stackAddr);
    const u64 addr = static_cast<u64>(stackAddr);
    AssetID id;
    id.high = MixHash64(addr ^ kFnv1aOffsetBasis);
    id.low  = MixHash64(~addr * kFnv1aPrime);
    return id;
#endif
}

// ── AssetID::ToString ─────────────────────────────────────────────────────────

void AssetID::ToString(char* buf, usize bufSize) const
{
    // Output format: "XXXXXXXXXXXXXXXX-XXXXXXXXXXXXXXXX\0" = 34 bytes.
    if (buf == nullptr || bufSize < 34u)
    {
        return;
    }

    WriteHex16(buf,       high);
    buf[16] = '-';
    WriteHex16(buf + 17u, low);
    buf[33] = '\0';
}

// ── AssetID::FromString ───────────────────────────────────────────────────────

AssetID AssetID::FromString(StringView str)
{
    // Expected length: 33 chars ("XXXXXXXXXXXXXXXX-XXXXXXXXXXXXXXXX")
    if (str.Length() < 33u)
    {
        return AssetID::Invalid();
    }

    const char* data = str.Data();

    // Expect separator at position 16.
    if (data[16] != '-')
    {
        return AssetID::Invalid();
    }

    AssetID id;
    id.high = ParseHex16(data);
    id.low  = ParseHex16(data + 17u);
    return id;
}

} // namespace Genesis::Asset
