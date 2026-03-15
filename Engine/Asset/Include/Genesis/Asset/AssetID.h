#pragma once

/// @file AssetID.h
/// @brief 128-bit unique identifier for all Genesis assets.
/// @details AssetID is the engine-wide stable identity for an asset. It
///          survives file renames (stored in the .genasset sidecar), maps to
///          one AssetDescriptor in the AssetDatabase, and is the handle used
///          at runtime to request loading through AssetManager.
///
///          Generation: Uses Win32 QueryPerformanceCounter + thread/process IDs
///          for entropy. No global mutable state is required.
///
///          String form: "XXXXXXXXXXXXXXXX-XXXXXXXXXXXXXXXX" (32 hex chars + dash)
///          Example:     "a1b2c3d4e5f67890-0102030405060708"

#include <Genesis/Core/Types.h>
#include <Genesis/Core/String/StringView.h>

namespace Genesis::Asset
{

/// @brief 128-bit unique asset identifier.
///
/// Two fields (high, low) each storing 64 bits for a total of 128 bits.
/// A zero-valued AssetID (both fields zero) is always treated as invalid.
struct AssetID
{
    u64 high = 0;
    u64 low  = 0;

    // ── Validity ─────────────────────────────────────────────────────────

    /// @brief Returns true if this ID is non-zero (valid).
    [[nodiscard]] bool IsValid() const
    {
        return (high != 0) || (low != 0);
    }

    // ── Factory ──────────────────────────────────────────────────────────

    /// @brief Generates a new unique AssetID using OS entropy.
    /// @note Not thread-safe. Call from the main/editor thread only.
    [[nodiscard]] static AssetID Generate();

    /// @brief Returns the canonical invalid (zero) AssetID.
    [[nodiscard]] static constexpr AssetID Invalid()
    {
        return AssetID{};
    }

    // ── Serialization ─────────────────────────────────────────────────────

    /// @brief Parses an AssetID from its canonical string form.
    /// @param str String in the form "XXXXXXXXXXXXXXXX-XXXXXXXXXXXXXXXX".
    /// @return Parsed AssetID, or AssetID::Invalid() on malformed input.
    [[nodiscard]] static AssetID FromString(StringView str);

    /// @brief Writes this AssetID to a caller-owned buffer in canonical form.
    /// @param buf      Output buffer. Must be at least 34 bytes.
    /// @param bufSize  Size of buf in bytes. If < 34 the output is truncated.
    void ToString(char* buf, usize bufSize) const;

    // ── Comparison ────────────────────────────────────────────────────────

    [[nodiscard]] bool operator==(AssetID other) const
    {
        return high == other.high && low == other.low;
    }

    [[nodiscard]] bool operator!=(AssetID other) const
    {
        return !(*this == other);
    }
};

static_assert(sizeof(AssetID) == 16, "AssetID must be exactly 16 bytes");

} // namespace Genesis::Asset
