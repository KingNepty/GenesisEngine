#pragma once

/// @file MeshPrimitives.h
/// @brief Procedural primitive mesh generation and `.gena` mesh serialization.

#include <Genesis/Asset/GenaFormat.h>
#include <Genesis/Core/Result.h>
#include <Genesis/Core/Types.h>
#include <Genesis/Core/Containers/Array.h>

namespace Genesis::Core::Memory
{
class Allocator;
}

namespace Genesis::Asset
{

/// @brief Errors produced while generating primitive mesh data.
enum class MeshPrimitiveError : u8
{
    InvalidParameter,
};

/// @brief Runtime primitive mesh vertex layout.
/// @details Matches the startup demo mesh layout: position, normal, uv, tangent.
struct MeshPrimitiveVertex
{
    f32 px;
    f32 py;
    f32 pz;
    f32 nx;
    f32 ny;
    f32 nz;
    f32 u;
    f32 v;
    f32 tx;
    f32 ty;
    f32 tz;
    f32 tw;
};

/// @brief In-memory procedural mesh buffers.
struct MeshPrimitiveData
{
    explicit MeshPrimitiveData(Core::Memory::Allocator* allocator)
        : vertices(allocator)
        , indices(allocator)
    {
    }

    Array<MeshPrimitiveVertex> vertices;
    Array<u32>                 indices;
};

enum class PlanePrimitiveOrigin : u8
{
    Center = 0,
    CornerMinXZ,
};

/// @brief Plane generation parameters.
struct PlanePrimitiveDesc
{
    f32 width = 1.0f;
    f32 depth = 1.0f;
    u32 subdivisionsX = 1;
    u32 subdivisionsZ = 1;
    PlanePrimitiveOrigin origin = PlanePrimitiveOrigin::Center;
};

/// @brief UV sphere generation parameters.
struct SpherePrimitiveDesc
{
    f32 radius = 0.5f;
    u32 segments = 24;
    u32 rings = 16;
};

/// @brief Cylinder generation parameters.
struct CylinderPrimitiveDesc
{
    f32 radius = 0.5f;
    f32 height = 1.0f;
    u32 segments = 24;
    bool capTop = true;
    bool capBottom = true;
};

/// @brief Cone generation parameters.
struct ConePrimitiveDesc
{
    f32 radius = 0.5f;
    f32 height = 1.0f;
    u32 segments = 24;
    bool capBottom = true;
};

/// @brief Capsule generation parameters.
/// @details `height` is total tip-to-tip height (including hemispheres).
struct CapsulePrimitiveDesc
{
    f32 radius = 0.5f;
    f32 height = 2.0f;
    u32 segments = 24;
    u32 hemiRings = 8;
};

/// @brief Creates a unit cube centered at origin.
[[nodiscard]] Result<MeshPrimitiveData, MeshPrimitiveError>
CreateCubePrimitive(Core::Memory::Allocator* allocator);

/// @brief Creates an XZ plane centered at origin or aligned from the local min corner.
[[nodiscard]] Result<MeshPrimitiveData, MeshPrimitiveError>
CreatePlanePrimitive(const PlanePrimitiveDesc& desc, Core::Memory::Allocator* allocator);

/// @brief Creates a UV sphere centered at origin.
[[nodiscard]] Result<MeshPrimitiveData, MeshPrimitiveError>
CreateSpherePrimitive(const SpherePrimitiveDesc& desc, Core::Memory::Allocator* allocator);

/// @brief Creates a Y-up cylinder centered at origin.
[[nodiscard]] Result<MeshPrimitiveData, MeshPrimitiveError>
CreateCylinderPrimitive(const CylinderPrimitiveDesc& desc, Core::Memory::Allocator* allocator);

/// @brief Creates a Y-up cone centered at origin.
[[nodiscard]] Result<MeshPrimitiveData, MeshPrimitiveError>
CreateConePrimitive(const ConePrimitiveDesc& desc, Core::Memory::Allocator* allocator);

/// @brief Creates a Y-up capsule centered at origin.
[[nodiscard]] Result<MeshPrimitiveData, MeshPrimitiveError>
CreateCapsulePrimitive(const CapsulePrimitiveDesc& desc, Core::Memory::Allocator* allocator);

/// @brief Serializes primitive mesh data as a `.gena` mesh byte buffer.
[[nodiscard]] Result<Array<u8>, MeshPrimitiveError>
BuildGenaMeshBytes(const MeshPrimitiveData& mesh, Core::Memory::Allocator* allocator);

} // namespace Genesis::Asset
