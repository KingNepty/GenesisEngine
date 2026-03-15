#pragma once

/// @file GlmConfig.h
/// @brief Central GLM configuration for the Genesis Engine.
/// @details This header MUST be included before any GLM header. It sets all
///          required GLM defines to match Genesis Engine conventions:
///          - Column-major matrices (GLM default ✓)
///          - Vulkan clip space: depth [0, 1]
///          - Right-handed coordinate system
///          - No exceptions
///          - constexpr-safe packed types
///
/// @note NO engine file should include GLM directly. All GLM access goes
///       through the Genesis Math wrapper headers (Vec2.h, Vec3.h, etc.).

// ── GLM Configuration Defines ───────────────────────────────────────────────

/// Depth range [0, 1] instead of OpenGL's [-1, 1]. Required for Vulkan.
#define GLM_FORCE_DEPTH_ZERO_TO_ONE

/// Left-handed → OFF. We use right-handed coordinate system. 
/// GLM defaults to right-handed, so we don't define GLM_FORCE_LEFT_HANDED.

/// Column-major is GLM's default. We explicitly state it for clarity.

/// Packed (unaligned) types allow constexpr constructors, which the Genesis
/// geometric primitives require.  Explicit SIMD paths can be added later
/// via glm::aligned_highp if profiling warrants it.
// (GLM_FORCE_DEFAULT_ALIGNED_GENTYPES intentionally NOT defined)
// (GLM_FORCE_INTRINSICS intentionally NOT defined)

/// Disable CRT assertions inside GLM (we use GEN_ASSERT).
#define GLM_FORCE_SILENT_WARNINGS

/// Force radians for all angle parameters (GLM 1.0 default).
#define GLM_FORCE_RADIANS

/// Enable experimental GLM extensions (gtx).
#define GLM_ENABLE_EXPERIMENTAL

// ── GLM Core Includes ───────────────────────────────────────────────────────

#include <glm/glm.hpp>
#include <glm/ext.hpp>
#include <glm/gtx/quaternion.hpp>
#include <glm/gtx/euler_angles.hpp>
#include <glm/gtx/norm.hpp>
#include <glm/gtx/projection.hpp>
