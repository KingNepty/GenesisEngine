#pragma once

/// @file SceneSerializer.h
/// @brief Save/load world state to text scene files.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Result.h>
#include <Genesis/Core/String/StringView.h>

namespace Genesis::Core::Memory
{
class Allocator;
}

namespace Genesis::Scene
{

class World;

/// @brief Scene serialization errors.
enum class SceneSerializerError : u8
{
    InvalidPath,
    IoReadFailed,
    IoWriteFailed,
    InvalidFormat,
};

/// @brief Serializes world ECS data to/from text files.
class SceneSerializer
{
public:
    explicit SceneSerializer(Core::Memory::Allocator* allocator);

    SceneSerializer(const SceneSerializer&) = delete;
    SceneSerializer& operator=(const SceneSerializer&) = delete;
    SceneSerializer(SceneSerializer&&) = delete;
    SceneSerializer& operator=(SceneSerializer&&) = delete;

    /// @brief Saves a world to disk.
    [[nodiscard]] Result<void, SceneSerializerError> SaveWorld(World& world, StringView path) const;

    /// @brief Loads a world from disk, replacing existing world entities.
    [[nodiscard]] Result<void, SceneSerializerError> LoadWorld(World& world, StringView path) const;

private:
    Core::Memory::Allocator* m_allocator = nullptr;
};

} // namespace Genesis::Scene
