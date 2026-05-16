/// @file MeshPrimitives.cpp
/// @brief Procedural primitive generation and `.gena` mesh serialization.

#include <Genesis/Asset/MeshPrimitives.h>

#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Math/MathCommon.h>
#include <Genesis/Core/Memory/Allocator.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace Genesis::Asset
{

namespace
{

void AppendBytes(Array<u8>& dst, const void* src, usize srcSize)
{
    const usize oldSize = dst.Size();
    dst.Resize(oldSize + srcSize);
    std::memcpy(dst.Data() + oldSize, src, srcSize);
}

void AddQuadIndices(Array<u32>& indices, u32 i0, u32 i1, u32 i2, u32 i3)
{
    indices.PushBack(i0);
    indices.PushBack(i1);
    indices.PushBack(i2);
    indices.PushBack(i0);
    indices.PushBack(i2);
    indices.PushBack(i3);
}

u32 PushVertex(
    Array<MeshPrimitiveVertex>& vertices,
    f32 px,
    f32 py,
    f32 pz,
    f32 nx,
    f32 ny,
    f32 nz,
    f32 u,
    f32 v,
    f32 tx,
    f32 ty,
    f32 tz,
    f32 tw)
{
    MeshPrimitiveVertex& out = vertices.EmplaceBack();
    out.px = px;
    out.py = py;
    out.pz = pz;
    out.nx = nx;
    out.ny = ny;
    out.nz = nz;
    out.u = u;
    out.v = v;
    out.tx = tx;
    out.ty = ty;
    out.tz = tz;
    out.tw = tw;
    return static_cast<u32>(vertices.Size() - 1);
}

} // anonymous namespace

Result<MeshPrimitiveData, MeshPrimitiveError>
CreateCubePrimitive(Core::Memory::Allocator* allocator)
{
    if (allocator == nullptr)
    {
        return Result<MeshPrimitiveData, MeshPrimitiveError>::Err(MeshPrimitiveError::InvalidParameter);
    }

    MeshPrimitiveData mesh(allocator);
    mesh.vertices.Reserve(24);
    mesh.indices.Reserve(36);

    const f32 h = 0.5f;

    // +X
    {
        const u32 i0 = PushVertex(mesh.vertices, +h, -h, -h, 1, 0, 0, 0, 1, 0, 0, -1, 1);
        const u32 i1 = PushVertex(mesh.vertices, +h, -h, +h, 1, 0, 0, 1, 1, 0, 0, -1, 1);
        const u32 i2 = PushVertex(mesh.vertices, +h, +h, +h, 1, 0, 0, 1, 0, 0, 0, -1, 1);
        const u32 i3 = PushVertex(mesh.vertices, +h, +h, -h, 1, 0, 0, 0, 0, 0, 0, -1, 1);
        AddQuadIndices(mesh.indices, i0, i1, i2, i3);
    }

    // -X
    {
        const u32 i0 = PushVertex(mesh.vertices, -h, -h, +h, -1, 0, 0, 0, 1, 0, 0, 1, 1);
        const u32 i1 = PushVertex(mesh.vertices, -h, -h, -h, -1, 0, 0, 1, 1, 0, 0, 1, 1);
        const u32 i2 = PushVertex(mesh.vertices, -h, +h, -h, -1, 0, 0, 1, 0, 0, 0, 1, 1);
        const u32 i3 = PushVertex(mesh.vertices, -h, +h, +h, -1, 0, 0, 0, 0, 0, 0, 1, 1);
        AddQuadIndices(mesh.indices, i0, i1, i2, i3);
    }

    // +Y
    {
        const u32 i0 = PushVertex(mesh.vertices, -h, +h, -h, 0, 1, 0, 0, 1, 1, 0, 0, 1);
        const u32 i1 = PushVertex(mesh.vertices, +h, +h, -h, 0, 1, 0, 1, 1, 1, 0, 0, 1);
        const u32 i2 = PushVertex(mesh.vertices, +h, +h, +h, 0, 1, 0, 1, 0, 1, 0, 0, 1);
        const u32 i3 = PushVertex(mesh.vertices, -h, +h, +h, 0, 1, 0, 0, 0, 1, 0, 0, 1);
        AddQuadIndices(mesh.indices, i0, i1, i2, i3);
    }

    // -Y
    {
        const u32 i0 = PushVertex(mesh.vertices, -h, -h, +h, 0, -1, 0, 0, 1, 1, 0, 0, 1);
        const u32 i1 = PushVertex(mesh.vertices, +h, -h, +h, 0, -1, 0, 1, 1, 1, 0, 0, 1);
        const u32 i2 = PushVertex(mesh.vertices, +h, -h, -h, 0, -1, 0, 1, 0, 1, 0, 0, 1);
        const u32 i3 = PushVertex(mesh.vertices, -h, -h, -h, 0, -1, 0, 0, 0, 1, 0, 0, 1);
        AddQuadIndices(mesh.indices, i0, i1, i2, i3);
    }

    // +Z
    {
        const u32 i0 = PushVertex(mesh.vertices, +h, -h, +h, 0, 0, 1, 0, 1, 1, 0, 0, 1);
        const u32 i1 = PushVertex(mesh.vertices, -h, -h, +h, 0, 0, 1, 1, 1, 1, 0, 0, 1);
        const u32 i2 = PushVertex(mesh.vertices, -h, +h, +h, 0, 0, 1, 1, 0, 1, 0, 0, 1);
        const u32 i3 = PushVertex(mesh.vertices, +h, +h, +h, 0, 0, 1, 0, 0, 1, 0, 0, 1);
        AddQuadIndices(mesh.indices, i0, i1, i2, i3);
    }

    // -Z
    {
        const u32 i0 = PushVertex(mesh.vertices, -h, -h, -h, 0, 0, -1, 0, 1, -1, 0, 0, 1);
        const u32 i1 = PushVertex(mesh.vertices, +h, -h, -h, 0, 0, -1, 1, 1, -1, 0, 0, 1);
        const u32 i2 = PushVertex(mesh.vertices, +h, +h, -h, 0, 0, -1, 1, 0, -1, 0, 0, 1);
        const u32 i3 = PushVertex(mesh.vertices, -h, +h, -h, 0, 0, -1, 0, 0, -1, 0, 0, 1);
        AddQuadIndices(mesh.indices, i0, i1, i2, i3);
    }

    return Result<MeshPrimitiveData, MeshPrimitiveError>::Ok(static_cast<MeshPrimitiveData&&>(mesh));
}

Result<MeshPrimitiveData, MeshPrimitiveError>
CreatePlanePrimitive(const PlanePrimitiveDesc& desc, Core::Memory::Allocator* allocator)
{
    if (allocator == nullptr || desc.subdivisionsX == 0 || desc.subdivisionsZ == 0 || desc.width <= 0.0f || desc.depth <= 0.0f)
    {
        return Result<MeshPrimitiveData, MeshPrimitiveError>::Err(MeshPrimitiveError::InvalidParameter);
    }

    MeshPrimitiveData mesh(allocator);
    const u32 vertsX = desc.subdivisionsX + 1;
    const u32 vertsZ = desc.subdivisionsZ + 1;
    mesh.vertices.Reserve(static_cast<usize>(vertsX) * static_cast<usize>(vertsZ));
    mesh.indices.Reserve(static_cast<usize>(desc.subdivisionsX) * static_cast<usize>(desc.subdivisionsZ) * 6);

    for (u32 z = 0; z < vertsZ; ++z)
    {
        const f32 vz = static_cast<f32>(z) / static_cast<f32>(desc.subdivisionsZ);
        const f32 pz = (desc.origin == PlanePrimitiveOrigin::CornerMinXZ)
            ? (vz * desc.depth)
            : ((vz - 0.5f) * desc.depth);
        for (u32 x = 0; x < vertsX; ++x)
        {
            const f32 vx = static_cast<f32>(x) / static_cast<f32>(desc.subdivisionsX);
            const f32 px = (desc.origin == PlanePrimitiveOrigin::CornerMinXZ)
                ? (vx * desc.width)
                : ((vx - 0.5f) * desc.width);
            PushVertex(mesh.vertices, px, 0.0f, pz, 0, 1, 0, vx, vz, 1, 0, 0, 1);
        }
    }

    for (u32 z = 0; z < desc.subdivisionsZ; ++z)
    {
        for (u32 x = 0; x < desc.subdivisionsX; ++x)
        {
            const u32 row0 = z * vertsX;
            const u32 row1 = (z + 1) * vertsX;
            const u32 i0 = row0 + x;
            const u32 i1 = row0 + x + 1;
            const u32 i2 = row1 + x + 1;
            const u32 i3 = row1 + x;
            AddQuadIndices(mesh.indices, i0, i1, i2, i3);
        }
    }

    return Result<MeshPrimitiveData, MeshPrimitiveError>::Ok(static_cast<MeshPrimitiveData&&>(mesh));
}

Result<MeshPrimitiveData, MeshPrimitiveError>
CreateSpherePrimitive(const SpherePrimitiveDesc& desc, Core::Memory::Allocator* allocator)
{
    if (allocator == nullptr || desc.radius <= 0.0f || desc.segments < 3 || desc.rings < 2)
    {
        return Result<MeshPrimitiveData, MeshPrimitiveError>::Err(MeshPrimitiveError::InvalidParameter);
    }

    MeshPrimitiveData mesh(allocator);
    const u32 vertsPerRing = desc.segments + 1;
    mesh.vertices.Reserve(static_cast<usize>(desc.rings + 1) * static_cast<usize>(vertsPerRing));
    mesh.indices.Reserve(static_cast<usize>(desc.rings) * static_cast<usize>(desc.segments) * 6);

    for (u32 ring = 0; ring <= desc.rings; ++ring)
    {
        const f32 v = static_cast<f32>(ring) / static_cast<f32>(desc.rings);
        const f32 theta = v * kPi;
        const f32 sinTheta = Sin(theta);
        const f32 cosTheta = Cos(theta);

        for (u32 segment = 0; segment <= desc.segments; ++segment)
        {
            const f32 u = static_cast<f32>(segment) / static_cast<f32>(desc.segments);
            const f32 phi = u * kTwoPi;
            const f32 sinPhi = Sin(phi);
            const f32 cosPhi = Cos(phi);

            const f32 nx = sinTheta * cosPhi;
            const f32 ny = cosTheta;
            const f32 nz = sinTheta * sinPhi;

            const f32 px = nx * desc.radius;
            const f32 py = ny * desc.radius;
            const f32 pz = nz * desc.radius;

            const f32 tx = -sinPhi;
            const f32 ty = 0.0f;
            const f32 tz = cosPhi;

            PushVertex(mesh.vertices, px, py, pz, nx, ny, nz, u, v, tx, ty, tz, 1.0f);
        }
    }

    for (u32 ring = 0; ring < desc.rings; ++ring)
    {
        const u32 row0 = ring * vertsPerRing;
        const u32 row1 = (ring + 1) * vertsPerRing;
        for (u32 segment = 0; segment < desc.segments; ++segment)
        {
            const u32 i0 = row0 + segment;
            const u32 i1 = row0 + segment + 1;
            const u32 i2 = row1 + segment + 1;
            const u32 i3 = row1 + segment;
            AddQuadIndices(mesh.indices, i0, i1, i2, i3);
        }
    }

    return Result<MeshPrimitiveData, MeshPrimitiveError>::Ok(static_cast<MeshPrimitiveData&&>(mesh));
}

Result<MeshPrimitiveData, MeshPrimitiveError>
CreateCylinderPrimitive(const CylinderPrimitiveDesc& desc, Core::Memory::Allocator* allocator)
{
    if (allocator == nullptr || desc.radius <= 0.0f || desc.height <= 0.0f || desc.segments < 3)
    {
        return Result<MeshPrimitiveData, MeshPrimitiveError>::Err(MeshPrimitiveError::InvalidParameter);
    }

    MeshPrimitiveData mesh(allocator);
    const u32 ringVerts = desc.segments + 1;
    const f32 yMin = -0.5f * desc.height;
    const f32 yMax = 0.5f * desc.height;

    mesh.vertices.Reserve(static_cast<usize>(ringVerts) * 2 + (desc.capTop ? ringVerts + 1 : 0) +
                          (desc.capBottom ? ringVerts + 1 : 0));
    mesh.indices.Reserve(static_cast<usize>(desc.segments) * 6 + (desc.capTop ? desc.segments * 3 : 0) +
                         (desc.capBottom ? desc.segments * 3 : 0));

    // Side surface
    for (u32 i = 0; i <= desc.segments; ++i)
    {
        const f32 u = static_cast<f32>(i) / static_cast<f32>(desc.segments);
        const f32 phi = u * kTwoPi;
        const f32 c = Cos(phi);
        const f32 s = Sin(phi);

        const f32 nx = c;
        const f32 nz = s;

        PushVertex(
            mesh.vertices,
            c * desc.radius,
            yMin,
            s * desc.radius,
            nx,
            0.0f,
            nz,
            u,
            1.0f,
            -s,
            0.0f,
            c,
            1.0f);
        PushVertex(
            mesh.vertices,
            c * desc.radius,
            yMax,
            s * desc.radius,
            nx,
            0.0f,
            nz,
            u,
            0.0f,
            -s,
            0.0f,
            c,
            1.0f);
    }

    for (u32 i = 0; i < desc.segments; ++i)
    {
        const u32 i0 = i * 2;
        const u32 i1 = i * 2 + 2;
        const u32 i2 = i * 2 + 3;
        const u32 i3 = i * 2 + 1;
        AddQuadIndices(mesh.indices, i0, i1, i2, i3);
    }

    // Top cap
    if (desc.capTop)
    {
        const u32 center = PushVertex(mesh.vertices, 0, yMax, 0, 0, 1, 0, 0.5f, 0.5f, 1, 0, 0, 1);
        const u32 ringStart = static_cast<u32>(mesh.vertices.Size());
        for (u32 i = 0; i <= desc.segments; ++i)
        {
            const f32 u = static_cast<f32>(i) / static_cast<f32>(desc.segments);
            const f32 phi = u * kTwoPi;
            const f32 c = Cos(phi);
            const f32 s = Sin(phi);
            const f32 uvx = 0.5f + c * 0.5f;
            const f32 uvy = 0.5f + s * 0.5f;
            PushVertex(mesh.vertices, c * desc.radius, yMax, s * desc.radius, 0, 1, 0, uvx, uvy, 1, 0, 0, 1);
        }
        for (u32 i = 0; i < desc.segments; ++i)
        {
            mesh.indices.PushBack(center);
            mesh.indices.PushBack(ringStart + i + 1);
            mesh.indices.PushBack(ringStart + i);
        }
    }

    // Bottom cap
    if (desc.capBottom)
    {
        const u32 center = PushVertex(mesh.vertices, 0, yMin, 0, 0, -1, 0, 0.5f, 0.5f, 1, 0, 0, 1);
        const u32 ringStart = static_cast<u32>(mesh.vertices.Size());
        for (u32 i = 0; i <= desc.segments; ++i)
        {
            const f32 u = static_cast<f32>(i) / static_cast<f32>(desc.segments);
            const f32 phi = u * kTwoPi;
            const f32 c = Cos(phi);
            const f32 s = Sin(phi);
            const f32 uvx = 0.5f + c * 0.5f;
            const f32 uvy = 0.5f + s * 0.5f;
            PushVertex(mesh.vertices, c * desc.radius, yMin, s * desc.radius, 0, -1, 0, uvx, uvy, 1, 0, 0, 1);
        }
        for (u32 i = 0; i < desc.segments; ++i)
        {
            mesh.indices.PushBack(center);
            mesh.indices.PushBack(ringStart + i);
            mesh.indices.PushBack(ringStart + i + 1);
        }
    }

    return Result<MeshPrimitiveData, MeshPrimitiveError>::Ok(static_cast<MeshPrimitiveData&&>(mesh));
}

Result<MeshPrimitiveData, MeshPrimitiveError>
CreateConePrimitive(const ConePrimitiveDesc& desc, Core::Memory::Allocator* allocator)
{
    if (allocator == nullptr || desc.radius <= 0.0f || desc.height <= 0.0f || desc.segments < 3)
    {
        return Result<MeshPrimitiveData, MeshPrimitiveError>::Err(MeshPrimitiveError::InvalidParameter);
    }

    MeshPrimitiveData mesh(allocator);
    const f32 yBase = -0.5f * desc.height;
    const f32 yApex = 0.5f * desc.height;

    mesh.vertices.Reserve(static_cast<usize>(desc.segments + 1) * 2 + (desc.capBottom ? desc.segments + 2 : 0));
    mesh.indices.Reserve(static_cast<usize>(desc.segments) * 3 + (desc.capBottom ? desc.segments * 3 : 0));

    // Side: duplicated apex per segment for stable UV/tangent.
    const f32 slope = desc.radius / desc.height;
    for (u32 i = 0; i <= desc.segments; ++i)
    {
        const f32 u = static_cast<f32>(i) / static_cast<f32>(desc.segments);
        const f32 phi = u * kTwoPi;
        const f32 c = Cos(phi);
        const f32 s = Sin(phi);

        const f32 nxRaw = c;
        const f32 nyRaw = slope;
        const f32 nzRaw = s;
        const f32 nLenInv = InvSqrt(nxRaw * nxRaw + nyRaw * nyRaw + nzRaw * nzRaw);
        const f32 nx = nxRaw * nLenInv;
        const f32 ny = nyRaw * nLenInv;
        const f32 nz = nzRaw * nLenInv;

        PushVertex(mesh.vertices, c * desc.radius, yBase, s * desc.radius, nx, ny, nz, u, 1.0f, -s, 0, c, 1);
        PushVertex(mesh.vertices, 0, yApex, 0, nx, ny, nz, u, 0.0f, -s, 0, c, 1);
    }

    for (u32 i = 0; i < desc.segments; ++i)
    {
        const u32 i0 = i * 2;
        const u32 i1 = i * 2 + 2;
        const u32 i2 = i * 2 + 1;
        mesh.indices.PushBack(i0);
        mesh.indices.PushBack(i1);
        mesh.indices.PushBack(i2);
    }

    if (desc.capBottom)
    {
        const u32 center = PushVertex(mesh.vertices, 0, yBase, 0, 0, -1, 0, 0.5f, 0.5f, 1, 0, 0, 1);
        const u32 ringStart = static_cast<u32>(mesh.vertices.Size());
        for (u32 i = 0; i <= desc.segments; ++i)
        {
            const f32 u = static_cast<f32>(i) / static_cast<f32>(desc.segments);
            const f32 phi = u * kTwoPi;
            const f32 c = Cos(phi);
            const f32 s = Sin(phi);
            const f32 uvx = 0.5f + c * 0.5f;
            const f32 uvy = 0.5f + s * 0.5f;
            PushVertex(mesh.vertices, c * desc.radius, yBase, s * desc.radius, 0, -1, 0, uvx, uvy, 1, 0, 0, 1);
        }
        for (u32 i = 0; i < desc.segments; ++i)
        {
            mesh.indices.PushBack(center);
            mesh.indices.PushBack(ringStart + i);
            mesh.indices.PushBack(ringStart + i + 1);
        }
    }

    return Result<MeshPrimitiveData, MeshPrimitiveError>::Ok(static_cast<MeshPrimitiveData&&>(mesh));
}

Result<MeshPrimitiveData, MeshPrimitiveError>
CreateCapsulePrimitive(const CapsulePrimitiveDesc& desc, Core::Memory::Allocator* allocator)
{
    if (allocator == nullptr || desc.radius <= 0.0f || desc.height <= 0.0f || desc.segments < 3 || desc.hemiRings < 2)
    {
        return Result<MeshPrimitiveData, MeshPrimitiveError>::Err(MeshPrimitiveError::InvalidParameter);
    }

    MeshPrimitiveData mesh(allocator);

    const f32 halfHeight = 0.5f * desc.height;
    const f32 halfCylinder = std::max(0.0f, halfHeight - desc.radius);
    const f32 actualHeight = (halfCylinder + desc.radius) * 2.0f;
    const bool sphereLike = halfCylinder <= kEpsilon;

    const u32 topStartRing = sphereLike ? 1u : 0u;
    const u32 ringCount = (desc.hemiRings + 1u) + (desc.hemiRings + 1u - topStartRing);
    const u32 ringVerts = desc.segments + 1u;

    mesh.vertices.Reserve(static_cast<usize>(ringCount) * static_cast<usize>(ringVerts));
    mesh.indices.Reserve(static_cast<usize>(ringCount - 1u) * static_cast<usize>(desc.segments) * 6u);

    auto appendRing = [&](f32 y, f32 ringRadius)
    {
        for (u32 i = 0; i <= desc.segments; ++i)
        {
            const f32 u = static_cast<f32>(i) / static_cast<f32>(desc.segments);
            const f32 phi = u * kTwoPi;
            const f32 c = Cos(phi);
            const f32 s = Sin(phi);

            const f32 px = c * ringRadius;
            const f32 pz = s * ringRadius;

            const f32 centerY = std::clamp(y, -halfCylinder, halfCylinder);
            f32 nxRaw = px / desc.radius;
            f32 nyRaw = (y - centerY) / desc.radius;
            f32 nzRaw = pz / desc.radius;

            f32 lenSq = nxRaw * nxRaw + nyRaw * nyRaw + nzRaw * nzRaw;
            if (lenSq <= kEpsilon)
            {
                nxRaw = 0.0f;
                nyRaw = (y >= 0.0f) ? 1.0f : -1.0f;
                nzRaw = 0.0f;
                lenSq = 1.0f;
            }

            const f32 invLen = InvSqrt(lenSq);
            const f32 nx = nxRaw * invLen;
            const f32 ny = nyRaw * invLen;
            const f32 nz = nzRaw * invLen;

            const f32 v = 1.0f - ((y + 0.5f * actualHeight) / actualHeight);
            PushVertex(mesh.vertices, px, y, pz, nx, ny, nz, u, v, -s, 0.0f, c, 1.0f);
        }
    };

    // Bottom hemisphere: -90 -> 0 degrees.
    for (u32 ring = 0; ring <= desc.hemiRings; ++ring)
    {
        const f32 t = static_cast<f32>(ring) / static_cast<f32>(desc.hemiRings);
        const f32 theta = -0.5f * kPi + t * (0.5f * kPi);
        const f32 ringRadius = Cos(theta) * desc.radius;
        const f32 y = Sin(theta) * desc.radius - halfCylinder;
        appendRing(y, ringRadius);
    }

    // Top hemisphere: 0 -> +90 degrees.
    for (u32 ring = topStartRing; ring <= desc.hemiRings; ++ring)
    {
        const f32 t = static_cast<f32>(ring) / static_cast<f32>(desc.hemiRings);
        const f32 theta = t * (0.5f * kPi);
        const f32 ringRadius = Cos(theta) * desc.radius;
        const f32 y = Sin(theta) * desc.radius + halfCylinder;
        appendRing(y, ringRadius);
    }

    for (u32 ring = 0; ring + 1u < ringCount; ++ring)
    {
        const u32 row0 = ring * ringVerts;
        const u32 row1 = (ring + 1u) * ringVerts;
        for (u32 i = 0; i < desc.segments; ++i)
        {
            const u32 i0 = row0 + i;
            const u32 i1 = row0 + i + 1u;
            const u32 i2 = row1 + i + 1u;
            const u32 i3 = row1 + i;
            // Rings are emitted bottom->top; flip winding so outward faces survive backface culling.
            AddQuadIndices(mesh.indices, i0, i3, i2, i1);
        }
    }

    return Result<MeshPrimitiveData, MeshPrimitiveError>::Ok(static_cast<MeshPrimitiveData&&>(mesh));
}

Result<Array<u8>, MeshPrimitiveError>
BuildGenaMeshBytes(const MeshPrimitiveData& mesh, Core::Memory::Allocator* allocator)
{
    if (allocator == nullptr || mesh.vertices.IsEmpty() || mesh.indices.IsEmpty())
    {
        return Result<Array<u8>, MeshPrimitiveError>::Err(MeshPrimitiveError::InvalidParameter);
    }

    const usize vertexBytes = mesh.vertices.Size() * sizeof(MeshPrimitiveVertex);
    const usize indexBytes = mesh.indices.Size() * sizeof(u32);

    GenaHeader header{};
    header.magic[0] = kGenaMagic[0];
    header.magic[1] = kGenaMagic[1];
    header.magic[2] = kGenaMagic[2];
    header.magic[3] = kGenaMagic[3];
    header.version = kGenaVersion;
    header.type = static_cast<u32>(GenaAssetType::Mesh);
    header.dataSize = static_cast<u32>(vertexBytes + indexBytes);

    GenaMetadataHeader metadata{};
    metadata.dependencyCount = 0;
    metadata.typeMetadataSize = sizeof(GenaMeshMetadata);

    GenaMeshMetadata meshMetadata{};
    meshMetadata.vertexCount = static_cast<u32>(mesh.vertices.Size());
    meshMetadata.indexCount = static_cast<u32>(mesh.indices.Size());
    meshMetadata.vertexStride = sizeof(MeshPrimitiveVertex);
    meshMetadata.indexElementSize = sizeof(u32);
    meshMetadata.vertexDataOffset = 0;
    meshMetadata.vertexDataSize = static_cast<u32>(vertexBytes);
    meshMetadata.indexDataOffset = static_cast<u32>(vertexBytes);
    meshMetadata.indexDataSize = static_cast<u32>(indexBytes);

    Array<u8> fileBytes(allocator);
    AppendBytes(fileBytes, &header, sizeof(header));
    AppendBytes(fileBytes, &metadata, sizeof(metadata));
    AppendBytes(fileBytes, &meshMetadata, sizeof(meshMetadata));
    AppendBytes(fileBytes, mesh.vertices.Data(), vertexBytes);
    AppendBytes(fileBytes, mesh.indices.Data(), indexBytes);

    return Result<Array<u8>, MeshPrimitiveError>::Ok(static_cast<Array<u8>&&>(fileBytes));
}

} // namespace Genesis::Asset
