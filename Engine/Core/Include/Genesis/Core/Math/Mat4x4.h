#pragma once

/// @file Mat4x4.h
/// @brief 4x4 column-major matrix type.
/// @details Thin wrapper over glm::mat4 providing Genesis-style API with
///          row-major user-facing constructor and (row, col) accessor.
///          All heavy math is delegated to GLM.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Math/GlmConfig.h>
#include <Genesis/Core/Math/MathCommon.h>
#include <Genesis/Core/Math/Vec3.h>
#include <Genesis/Core/Math/Vec4.h>

namespace Genesis
{

// Forward declaration — full definition in Quat.h
struct Quat;

/// @brief 4x4 floating-point matrix (column-major storage).
///
/// Inherits from glm::mat4 for full GLM interop. The user-facing
/// 16-float constructor and operator()(row, col) use row-major
/// notation for readability, while internal storage remains
/// column-major to match GPU expectations.
struct Mat4x4 : public glm::mat4
{
    // ── Constructors ────────────────────────────────────────────────────────

    /// @brief Default constructor — identity matrix.
    Mat4x4()
        : glm::mat4(1.0f)
    {
    }

    /// @brief Implicit conversion from glm::mat4.
    Mat4x4(const glm::mat4& m)
        : glm::mat4(m)
    {
    }

    /// @brief 16-float constructor in ROW-MAJOR order (Genesis convention).
    ///
    /// Parameters read left-to-right, top-to-bottom as you would write
    /// a matrix on paper. Internally stored column-major.
    Mat4x4(f32 m00, f32 m01, f32 m02, f32 m03,
           f32 m10, f32 m11, f32 m12, f32 m13,
           f32 m20, f32 m21, f32 m22, f32 m23,
           f32 m30, f32 m31, f32 m32, f32 m33)
        : glm::mat4(
            glm::vec4(m00, m10, m20, m30),   // column 0
            glm::vec4(m01, m11, m21, m31),   // column 1
            glm::vec4(m02, m12, m22, m32),   // column 2
            glm::vec4(m03, m13, m23, m33))   // column 3
    {
    }

    // ── Element Access ──────────────────────────────────────────────────────

    /// @brief Row-major element access: (row, col).
    [[nodiscard]] f32& operator()(usize row, usize col)
    {
        return (*this)[static_cast<glm::length_t>(col)][static_cast<glm::length_t>(row)];
    }

    [[nodiscard]] const f32& operator()(usize row, usize col) const
    {
        return (*this)[static_cast<glm::length_t>(col)][static_cast<glm::length_t>(row)];
    }

    // ── Static Factories ────────────────────────────────────────────────────

    [[nodiscard]] static Mat4x4 Identity() { return Mat4x4(); }

    [[nodiscard]] static Mat4x4 Translation(Vec3 t)
    {
        return Mat4x4(glm::translate(glm::mat4(1.0f), t.Glm()));
    }

    [[nodiscard]] static Mat4x4 Scale(Vec3 s)
    {
        return Mat4x4(glm::scale(glm::mat4(1.0f), s.Glm()));
    }

    [[nodiscard]] static Mat4x4 Rotation(Vec3 axis, f32 radians)
    {
        return Mat4x4(glm::rotate(glm::mat4(1.0f), radians, axis.Glm()));
    }

    [[nodiscard]] static Mat4x4 RotationX(f32 radians)
    {
        return Mat4x4(glm::rotate(glm::mat4(1.0f), radians, glm::vec3(1.0f, 0.0f, 0.0f)));
    }

    [[nodiscard]] static Mat4x4 RotationY(f32 radians)
    {
        return Mat4x4(glm::rotate(glm::mat4(1.0f), radians, glm::vec3(0.0f, 1.0f, 0.0f)));
    }

    [[nodiscard]] static Mat4x4 RotationZ(f32 radians)
    {
        return Mat4x4(glm::rotate(glm::mat4(1.0f), radians, glm::vec3(0.0f, 0.0f, 1.0f)));
    }

    // ── Transform ───────────────────────────────────────────────────────────

    /// @brief Transforms a position (w = 1, applies translation).
    [[nodiscard]] Vec3 TransformPoint(Vec3 p) const
    {
        glm::vec4 r = Glm() * glm::vec4(p.Glm(), 1.0f);
        return Vec3(r.x, r.y, r.z);
    }

    /// @brief Transforms a direction (w = 0, ignores translation).
    [[nodiscard]] Vec3 TransformDirection(Vec3 d) const
    {
        glm::vec4 r = Glm() * glm::vec4(d.Glm(), 0.0f);
        return Vec3(r.x, r.y, r.z);
    }

    // ── Matrix Operations ───────────────────────────────────────────────────

    [[nodiscard]] Mat4x4 Transposed() const { return Mat4x4(glm::transpose(Glm())); }
    [[nodiscard]] f32 Determinant() const { return glm::determinant(Glm()); }
    [[nodiscard]] Mat4x4 Inverse() const { return Mat4x4(glm::inverse(Glm())); }

    // ── Extraction ──────────────────────────────────────────────────────────

    /// @brief Extracts the translation component (column 3 xyz).
    [[nodiscard]] Vec3 GetTranslation() const
    {
        const auto& c3 = (*this)[3];
        return Vec3(c3[0], c3[1], c3[2]);
    }

    /// @brief Extracts the scale component (column lengths).
    [[nodiscard]] Vec3 GetScale() const
    {
        return Vec3(
            glm::length(glm::vec3((*this)[0])),
            glm::length(glm::vec3((*this)[1])),
            glm::length(glm::vec3((*this)[2])));
    }

    // ── View / Projection (Vulkan: RH, depth [0,1], Y-flip) ────────────────

    /// @brief Creates a right-handed view matrix.
    [[nodiscard]] static Mat4x4 LookAt(Vec3 eye, Vec3 target, Vec3 up)
    {
        return Mat4x4(glm::lookAtRH(eye.Glm(), target.Glm(), up.Glm()));
    }

    /// @brief Creates a right-handed perspective projection for Vulkan.
    /// @details Uses depth range [0, 1] and flips Y for Vulkan clip space.
    [[nodiscard]] static Mat4x4 Perspective(f32 fovY, f32 aspect, f32 nearPlane, f32 farPlane)
    {
        glm::mat4 p = glm::perspectiveRH_ZO(fovY, aspect, nearPlane, farPlane);
        p[1][1] *= -1.0f;   // Vulkan Y-flip
        return Mat4x4(p);
    }

    /// @brief Creates a right-handed reversed-Z perspective projection for Vulkan.
    /// @details Maps near plane to depth 1 and far plane to depth 0.
    [[nodiscard]] static Mat4x4 PerspectiveReversedZ(f32 fovY, f32 aspect, f32 nearPlane, f32 farPlane)
    {
        glm::mat4 p = glm::perspectiveRH_ZO(fovY, aspect, farPlane, nearPlane);
        p[1][1] *= -1.0f;   // Vulkan Y-flip
        return Mat4x4(p);
    }

    /// @brief Creates a right-handed orthographic projection for Vulkan.
    /// @details Uses depth range [0, 1] and flips Y for Vulkan clip space.
    [[nodiscard]] static Mat4x4 Ortho(f32 left, f32 right, f32 bottom, f32 top,
                                       f32 nearPlane, f32 farPlane)
    {
        glm::mat4 o = glm::orthoRH_ZO(left, right, bottom, top, nearPlane, farPlane);
        o[1][1] *= -1.0f;   // Vulkan Y-flip
        return Mat4x4(o);
    }

    /// @brief Creates a right-handed reversed-Z orthographic projection for Vulkan.
    /// @details Maps near plane to depth 1 and far plane to depth 0.
    [[nodiscard]] static Mat4x4 OrthoReversedZ(f32 left, f32 right, f32 bottom, f32 top,
                                               f32 nearPlane, f32 farPlane)
    {
        glm::mat4 o = glm::orthoRH_ZO(left, right, bottom, top, farPlane, nearPlane);
        o[1][1] *= -1.0f;   // Vulkan Y-flip
        return Mat4x4(o);
    }

    /// @brief Composes a Translation * Rotation * Scale matrix.
    /// @details Implemented in Quat.h after Quat is fully defined.
    [[nodiscard]] static Mat4x4 TRS(Vec3 translation, Quat rotation, Vec3 scale);

    // ── Comparison ──────────────────────────────────────────────────────────

    /// @brief Approximate equality test.
    [[nodiscard]] bool ApproxEqual(const Mat4x4& rhs, f32 epsilon = kEpsilon) const
    {
        for (glm::length_t c = 0; c < 4; ++c)
        {
            for (glm::length_t r = 0; r < 4; ++r)
            {
                if (!Genesis::ApproxEqual((*this)[c][r], rhs[c][r], epsilon))
                {
                    return false;
                }
            }
        }
        return true;
    }

    /// @brief Returns a pointer to the first element (column-major layout).
    [[nodiscard]] f32* Data() { return glm::value_ptr(Glm()); }
    [[nodiscard]] const f32* Data() const { return glm::value_ptr(Glm()); }

    /// @brief Access as base glm::mat4.
    [[nodiscard]] const glm::mat4& Glm() const { return *this; }
    [[nodiscard]] glm::mat4& Glm() { return *this; }
};

} // namespace Genesis
