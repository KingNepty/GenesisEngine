#pragma once

/// @file RHI.h
/// @brief Render Hardware Interface types — public enums and opaque handles.
/// @details All GPU resource types exposed to game/engine code. No Vulkan
///          types leak through this header. Handles are 64-bit generational
///          indices validated on access.

#include <Genesis/Core/Types.h>

namespace Genesis::Render
{

// ── Opaque Handles ──────────────────────────────────────────────────────────

/// @brief Opaque handle to a GPU buffer (vertex, index, uniform, storage).
struct GPUBufferHandle
{
    u32 index      = kInvalidIndex;
    u32 generation = 0;

    [[nodiscard]] bool IsValid() const { return index != kInvalidIndex; }
    bool operator==(const GPUBufferHandle&) const = default;
};

/// @brief Opaque handle to a GPU texture / image.
struct TextureHandle
{
    u32 index      = kInvalidIndex;
    u32 generation = 0;

    [[nodiscard]] bool IsValid() const { return index != kInvalidIndex; }
    bool operator==(const TextureHandle&) const = default;
};

/// @brief Opaque handle to a compiled shader module.
struct ShaderHandle
{
    u32 index      = kInvalidIndex;
    u32 generation = 0;

    [[nodiscard]] bool IsValid() const { return index != kInvalidIndex; }
    bool operator==(const ShaderHandle&) const = default;
};

/// @brief Opaque handle to a graphics / compute pipeline state object.
struct PipelineHandle
{
    u32 index      = kInvalidIndex;
    u32 generation = 0;

    [[nodiscard]] bool IsValid() const { return index != kInvalidIndex; }
    bool operator==(const PipelineHandle&) const = default;
};

// ── Enums ───────────────────────────────────────────────────────────────────

/// @brief GPU buffer usage flags (bitfield).
enum class BufferUsage : u32
{
    Vertex   = 1 << 0,
    Index    = 1 << 1,
    Uniform  = 1 << 2,
    Storage  = 1 << 3,
    Staging  = 1 << 4,
    Indirect = 1 << 5,
};

inline BufferUsage operator|(BufferUsage a, BufferUsage b)
{
    return static_cast<BufferUsage>(static_cast<u32>(a) | static_cast<u32>(b));
}

inline BufferUsage operator&(BufferUsage a, BufferUsage b)
{
    return static_cast<BufferUsage>(static_cast<u32>(a) & static_cast<u32>(b));
}

inline bool HasFlag(BufferUsage flags, BufferUsage flag)
{
    return (static_cast<u32>(flags) & static_cast<u32>(flag)) != 0;
}

/// @brief Memory location preference for GPU resources.
enum class MemoryLocation : u8
{
    DeviceLocal,    ///< GPU-only. Fastest for GPU access.
    HostVisible,    ///< CPU-writable, GPU-readable. For staging / dynamic updates.
    HostCoherent,   ///< CPU-writable, GPU-readable, no explicit flush needed.
};

/// @brief Image / texture format.
enum class Format : u32
{
    Undefined = 0,
    R8_Unorm,
    R8G8B8A8_Unorm,
    R8G8B8A8_Srgb,
    B8G8R8A8_Unorm,
    B8G8R8A8_Srgb,
    R16G16B16A16_Sfloat,
    R32G32B32A32_Sfloat,
    R32G32B32_Sfloat,
    R32G32_Sfloat,
    D32_Sfloat,
    D24_Unorm_S8_Uint,
};

/// @brief Shader stage.
enum class ShaderStage : u8
{
    Vertex   = 0,
    Fragment = 1,
    Compute  = 2,
};

/// @brief Primitive topology for draw calls.
enum class PrimitiveTopology : u8
{
    TriangleList,
    TriangleStrip,
    LineList,
    LineStrip,
    PointList,
};

/// @brief Polygon fill mode.
enum class PolygonMode : u8
{
    Fill,
    Line,
    Point,
};

/// @brief Triangle culling mode.
enum class CullMode : u8
{
    None,
    Front,
    Back,
};

/// @brief Triangle winding order for front faces.
enum class FrontFace : u8
{
    CounterClockwise,
    Clockwise,
};

/// @brief Comparison function for depth/stencil.
enum class CompareOp : u8
{
    Never,
    Less,
    Equal,
    LessOrEqual,
    Greater,
    NotEqual,
    GreaterOrEqual,
    Always,
};

/// @brief Color blend factor.
enum class BlendFactor : u8
{
    Zero,
    One,
    SrcAlpha,
    OneMinusSrcAlpha,
    DstAlpha,
    OneMinusDstAlpha,
};

/// @brief Color blend operation.
enum class BlendOp : u8
{
    Add,
    Subtract,
    ReverseSubtract,
    Min,
    Max,
};

// ── Descriptor Structs ──────────────────────────────────────────────────────

/// @brief Vertex attribute description.
struct VertexAttribute
{
    u32    location;   ///< Shader input location.
    Format format;     ///< Data format (e.g., R32G32B32_Sfloat for Vec3).
    u32    offset;     ///< Offset in bytes from start of vertex.
};

/// @brief Vertex binding description.
struct VertexBinding
{
    u32  stride;         ///< Bytes per vertex.
    bool perInstance;     ///< false = per-vertex, true = per-instance.
};

/// @brief Rasterization state.
struct RasterizationState
{
    PolygonMode polygonMode    = PolygonMode::Fill;
    CullMode    cullMode       = CullMode::Back;
    FrontFace   frontFace      = FrontFace::CounterClockwise;
    bool        depthClamp     = false;
    bool        depthBias      = false;
    f32         lineWidth      = 1.0f;
};

/// @brief Depth/stencil state.
struct DepthStencilState
{
    bool      depthTestEnable  = true;
    bool      depthWriteEnable = true;
    CompareOp depthCompareOp   = CompareOp::Less;
};

/// @brief Color blend attachment state.
struct BlendAttachment
{
    bool        blendEnable    = false;
    BlendFactor srcColorFactor = BlendFactor::One;
    BlendFactor dstColorFactor = BlendFactor::Zero;
    BlendOp     colorBlendOp   = BlendOp::Add;
    BlendFactor srcAlphaFactor = BlendFactor::One;
    BlendFactor dstAlphaFactor = BlendFactor::Zero;
    BlendOp     alphaBlendOp   = BlendOp::Add;
};

/// @brief Number of frames buffered in flight.
constexpr u32 kMaxFramesInFlight = 3;

} // namespace Genesis::Render
