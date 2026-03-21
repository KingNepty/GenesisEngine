/// @file EditorAssets.cpp
/// @brief Static editor-owned reusable asset descriptors.

#include <Genesis/Editor/EditorAssets.h>

#include <cmath>
#include <vector>

namespace Genesis::Editor::EditorAssets
{

namespace
{
static constexpr Vec3 kWireCubeVertices[] = {
    Vec3(-0.5f, -0.5f, -0.5f),
    Vec3( 0.5f, -0.5f, -0.5f),
    Vec3(-0.5f,  0.5f, -0.5f),
    Vec3( 0.5f,  0.5f, -0.5f),
    Vec3(-0.5f, -0.5f,  0.5f),
    Vec3( 0.5f, -0.5f,  0.5f),
    Vec3(-0.5f,  0.5f,  0.5f),
    Vec3( 0.5f,  0.5f,  0.5f),
};

static constexpr u16 kWireCubeIndices[] = {
    0, 1, 1, 3, 3, 2, 2, 0,
    4, 5, 5, 7, 7, 6, 6, 4,
    0, 4, 1, 5, 2, 6, 3, 7,
};

struct WireMeshStorage
{
    std::vector<Vec3> vertices{};
    std::vector<u16> indices{};
};

[[nodiscard]] static Vec3 CirclePointXZ(f32 angle, f32 radius, f32 y)
{
    return Vec3(std::cos(angle) * radius, y, std::sin(angle) * radius);
}

[[nodiscard]] static Vec3 CirclePointXY(f32 angle, f32 radius, f32 z)
{
    return Vec3(std::cos(angle) * radius, std::sin(angle) * radius, z);
}

[[nodiscard]] static Vec3 CirclePointYZ(f32 angle, f32 radius, f32 x)
{
    return Vec3(x, std::cos(angle) * radius, std::sin(angle) * radius);
}

static void AddLine(WireMeshStorage& storage, const Vec3& a, const Vec3& b)
{
    const usize baseIndex = storage.vertices.size();
    storage.vertices.push_back(a);
    storage.vertices.push_back(b);
    storage.indices.push_back(static_cast<u16>(baseIndex + 0));
    storage.indices.push_back(static_cast<u16>(baseIndex + 1));
}

[[nodiscard]] static WireMeshStorage BuildSphereWireMesh()
{
    WireMeshStorage storage{};
    static constexpr i32 kSegments = 24;
    static constexpr f32 kRadius = 0.5f;
    static constexpr f32 kTau = 6.28318530718f;

    for (i32 i = 0; i < kSegments; ++i)
    {
        const f32 a0 = (static_cast<f32>(i) / static_cast<f32>(kSegments)) * kTau;
        const f32 a1 = (static_cast<f32>(i + 1) / static_cast<f32>(kSegments)) * kTau;

        AddLine(storage, CirclePointXZ(a0, kRadius, 0.0f), CirclePointXZ(a1, kRadius, 0.0f));
        AddLine(storage, CirclePointXY(a0, kRadius, 0.0f), CirclePointXY(a1, kRadius, 0.0f));
        AddLine(storage, CirclePointYZ(a0, kRadius, 0.0f), CirclePointYZ(a1, kRadius, 0.0f));
    }

    return storage;
}

[[nodiscard]] static WireMeshStorage BuildCapsuleWireMesh()
{
    WireMeshStorage storage{};
    static constexpr i32 kSegments = 24;
    static constexpr i32 kArcSegments = 12;
    static constexpr f32 kRadius = 0.5f;
    static constexpr f32 kHalfCylinder = 0.5f;
    static constexpr f32 kTau = 6.28318530718f;
    static constexpr f32 kHalfPiLocal = 1.57079632679f;

    // Cylinder rings.
    for (i32 i = 0; i < kSegments; ++i)
    {
        const f32 a0 = (static_cast<f32>(i) / static_cast<f32>(kSegments)) * kTau;
        const f32 a1 = (static_cast<f32>(i + 1) / static_cast<f32>(kSegments)) * kTau;
        AddLine(storage, CirclePointXZ(a0, kRadius, kHalfCylinder), CirclePointXZ(a1, kRadius, kHalfCylinder));
        AddLine(storage, CirclePointXZ(a0, kRadius, -kHalfCylinder), CirclePointXZ(a1, kRadius, -kHalfCylinder));
    }

    // Vertical seam lines.
    for (i32 i = 0; i < 4; ++i)
    {
        const f32 angle = (static_cast<f32>(i) / 4.0f) * kTau;
        const Vec3 top = CirclePointXZ(angle, kRadius, kHalfCylinder);
        const Vec3 bottom = CirclePointXZ(angle, kRadius, -kHalfCylinder);
        AddLine(storage, top, bottom);
    }

    // Hemispheres in X-Y plane (z=0), mirrored for top and bottom.
    for (i32 i = 0; i < kArcSegments; ++i)
    {
        const f32 t0 = (static_cast<f32>(i) / static_cast<f32>(kArcSegments)) * kHalfPiLocal;
        const f32 t1 = (static_cast<f32>(i + 1) / static_cast<f32>(kArcSegments)) * kHalfPiLocal;

        const Vec3 topA(std::cos(t0) * kRadius, kHalfCylinder + std::sin(t0) * kRadius, 0.0f);
        const Vec3 topB(std::cos(t1) * kRadius, kHalfCylinder + std::sin(t1) * kRadius, 0.0f);
        const Vec3 topC(-std::cos(t0) * kRadius, kHalfCylinder + std::sin(t0) * kRadius, 0.0f);
        const Vec3 topD(-std::cos(t1) * kRadius, kHalfCylinder + std::sin(t1) * kRadius, 0.0f);
        AddLine(storage, topA, topB);
        AddLine(storage, topC, topD);

        const Vec3 botA(std::cos(t0) * kRadius, -kHalfCylinder - std::sin(t0) * kRadius, 0.0f);
        const Vec3 botB(std::cos(t1) * kRadius, -kHalfCylinder - std::sin(t1) * kRadius, 0.0f);
        const Vec3 botC(-std::cos(t0) * kRadius, -kHalfCylinder - std::sin(t0) * kRadius, 0.0f);
        const Vec3 botD(-std::cos(t1) * kRadius, -kHalfCylinder - std::sin(t1) * kRadius, 0.0f);
        AddLine(storage, botA, botB);
        AddLine(storage, botC, botD);
    }

    // Hemispheres in Z-Y plane (x=0).
    for (i32 i = 0; i < kArcSegments; ++i)
    {
        const f32 t0 = (static_cast<f32>(i) / static_cast<f32>(kArcSegments)) * kHalfPiLocal;
        const f32 t1 = (static_cast<f32>(i + 1) / static_cast<f32>(kArcSegments)) * kHalfPiLocal;

        const Vec3 topA(0.0f, kHalfCylinder + std::sin(t0) * kRadius, std::cos(t0) * kRadius);
        const Vec3 topB(0.0f, kHalfCylinder + std::sin(t1) * kRadius, std::cos(t1) * kRadius);
        const Vec3 topC(0.0f, kHalfCylinder + std::sin(t0) * kRadius, -std::cos(t0) * kRadius);
        const Vec3 topD(0.0f, kHalfCylinder + std::sin(t1) * kRadius, -std::cos(t1) * kRadius);
        AddLine(storage, topA, topB);
        AddLine(storage, topC, topD);

        const Vec3 botA(0.0f, -kHalfCylinder - std::sin(t0) * kRadius, std::cos(t0) * kRadius);
        const Vec3 botB(0.0f, -kHalfCylinder - std::sin(t1) * kRadius, std::cos(t1) * kRadius);
        const Vec3 botC(0.0f, -kHalfCylinder - std::sin(t0) * kRadius, -std::cos(t0) * kRadius);
        const Vec3 botD(0.0f, -kHalfCylinder - std::sin(t1) * kRadius, -std::cos(t1) * kRadius);
        AddLine(storage, botA, botB);
        AddLine(storage, botC, botD);
    }

    return storage;
}

[[nodiscard]] static WireMeshStorage BuildCylinderWireMesh()
{
    WireMeshStorage storage{};
    static constexpr i32 kSegments = 24;
    static constexpr f32 kRadius = 0.5f;
    static constexpr f32 kHalfHeight = 0.5f;
    static constexpr f32 kTau = 6.28318530718f;

    for (i32 i = 0; i < kSegments; ++i)
    {
        const f32 a0 = (static_cast<f32>(i) / static_cast<f32>(kSegments)) * kTau;
        const f32 a1 = (static_cast<f32>(i + 1) / static_cast<f32>(kSegments)) * kTau;

        AddLine(storage, CirclePointXZ(a0, kRadius, kHalfHeight), CirclePointXZ(a1, kRadius, kHalfHeight));
        AddLine(storage, CirclePointXZ(a0, kRadius, -kHalfHeight), CirclePointXZ(a1, kRadius, -kHalfHeight));
    }

    for (i32 i = 0; i < 8; ++i)
    {
        const f32 angle = (static_cast<f32>(i) / 8.0f) * kTau;
        const Vec3 top = CirclePointXZ(angle, kRadius, kHalfHeight);
        const Vec3 bottom = CirclePointXZ(angle, kRadius, -kHalfHeight);
        AddLine(storage, top, bottom);
    }

    return storage;
}
} // namespace

WireMeshData WireCubeMesh()
{
    return WireMeshData{
        .vertices = Span<const Vec3>(kWireCubeVertices),
        .indices = Span<const u16>(kWireCubeIndices),
    };
}

WireMeshData WireSphereMesh()
{
    static const WireMeshStorage sphereStorage = BuildSphereWireMesh();
    return WireMeshData{
        .vertices = Span<const Vec3>(sphereStorage.vertices.data(), sphereStorage.vertices.size()),
        .indices = Span<const u16>(sphereStorage.indices.data(), sphereStorage.indices.size()),
    };
}

WireMeshData WireCapsuleMesh()
{
    static const WireMeshStorage capsuleStorage = BuildCapsuleWireMesh();
    return WireMeshData{
        .vertices = Span<const Vec3>(capsuleStorage.vertices.data(), capsuleStorage.vertices.size()),
        .indices = Span<const u16>(capsuleStorage.indices.data(), capsuleStorage.indices.size()),
    };
}

WireMeshData WireCylinderMesh()
{
    static const WireMeshStorage cylinderStorage = BuildCylinderWireMesh();
    return WireMeshData{
        .vertices = Span<const Vec3>(cylinderStorage.vertices.data(), cylinderStorage.vertices.size()),
        .indices = Span<const u16>(cylinderStorage.indices.data(), cylinderStorage.indices.size()),
    };
}

} // namespace Genesis::Editor::EditorAssets
