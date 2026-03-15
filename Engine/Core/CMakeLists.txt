# ============================================================================
# Genesis::Core — Foundation Layer
# ============================================================================
# Types, memory allocators, math, containers, logging, assertions.
# Dependency: NONE (only external libs).
# ============================================================================

genesis_add_module(
    NAME Core
    SOURCES
        Private/Memory/LinearAllocator.cpp
        Private/Memory/StackAllocator.cpp
        Private/Memory/PoolAllocator.cpp
        Private/Memory/FrameAllocator.cpp
        Private/Memory/SystemAllocator.cpp
        Private/String/StringId.cpp
        Private/String/String.cpp
        Private/Log/Log.cpp
    HEADERS
        Include/Genesis/Core/Types.h
        Include/Genesis/Core/Assert.h
        Include/Genesis/Core/Result.h
        Include/Genesis/Core/Math/GlmConfig.h
        Include/Genesis/Core/Math/MathCommon.h
        Include/Genesis/Core/Math/Vec2.h
        Include/Genesis/Core/Math/Vec3.h
        Include/Genesis/Core/Math/Vec4.h
        Include/Genesis/Core/Math/Mat4x4.h
        Include/Genesis/Core/Math/Quat.h
        Include/Genesis/Core/Math/Ray.h
        Include/Genesis/Core/Math/Plane.h
        Include/Genesis/Core/Math/AABB.h
        Include/Genesis/Core/Math/Frustum.h
        Include/Genesis/Core/Memory/Allocator.h
        Include/Genesis/Core/Memory/LinearAllocator.h
        Include/Genesis/Core/Memory/StackAllocator.h
        Include/Genesis/Core/Memory/PoolAllocator.h
        Include/Genesis/Core/Memory/FrameAllocator.h
        Include/Genesis/Core/Memory/SystemAllocator.h
        Include/Genesis/Core/Containers/Span.h
        Include/Genesis/Core/Containers/FixedArray.h
        Include/Genesis/Core/Containers/Hash.h
        Include/Genesis/Core/Containers/Array.h
        Include/Genesis/Core/Containers/HashMap.h
        Include/Genesis/Core/Containers/SparseSet.h
        Include/Genesis/Core/Containers/RingBuffer.h
        Include/Genesis/Core/String/StringView.h
        Include/Genesis/Core/String/StringId.h
        Include/Genesis/Core/String/String.h
        Include/Genesis/Core/Log/Log.h
    PUBLIC_DEPS
        glm::glm-header-only
    PRIVATE_DEPS
        # None
)
