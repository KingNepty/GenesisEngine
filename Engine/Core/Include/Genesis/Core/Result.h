#pragma once

/// @file Result.h
/// @brief Error-handling Result<T,E> type inspired by Rust's Result.
/// @details Provides a tagged union that holds either a success value (T) or
///          an error value (E). Used throughout the engine in place of exceptions.
///          No dynamic allocation, no RTTI, no exceptions.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Assert.h>

#include <new>
#include <type_traits>

namespace Genesis
{

/// @brief A tagged union representing either a success value (T) or an error (E).
///
/// @tparam T The success value type.
/// @tparam E The error type (typically an enum class).
///
/// Usage:
/// @code
///     Result<FileHandle, FileError> result = OpenFile("data.bin");
///     if (result.IsOk())
///     {
///         FileHandle handle = result.Value();
///     }
///     else
///     {
///         FileError err = result.Error();
///     }
/// @endcode
template<typename T, typename E>
class Result
{
public:
    /// @brief Creates a success Result containing a value.
    /// @param value The success value.
    /// @return Result in the Ok state.
    [[nodiscard]] static Result Ok(const T& value)
    {
        Result r;
        r.m_isOk = true;
        new (&r.m_storage.value) T(value);
        return r;
    }

    /// @brief Creates a success Result by moving a value.
    /// @param value The success value to move.
    /// @return Result in the Ok state.
    [[nodiscard]] static Result Ok(T&& value)
    {
        Result r;
        r.m_isOk = true;
        new (&r.m_storage.value) T(static_cast<T&&>(value));
        return r;
    }

    /// @brief Creates an error Result containing an error.
    /// @param error The error value.
    /// @return Result in the Err state.
    [[nodiscard]] static Result Err(const E& error)
    {
        Result r;
        r.m_isOk = false;
        new (&r.m_storage.error) E(error);
        return r;
    }

    /// @brief Creates an error Result by moving an error.
    /// @param error The error value to move.
    /// @return Result in the Err state.
    [[nodiscard]] static Result Err(E&& error)
    {
        Result r;
        r.m_isOk = false;
        new (&r.m_storage.error) E(static_cast<E&&>(error));
        return r;
    }

    ~Result()
    {
        Destroy();
    }

    // Copy construction
    Result(const Result& other)
        : m_isOk(other.m_isOk)
    {
        if (m_isOk)
        {
            new (&m_storage.value) T(other.m_storage.value);
        }
        else
        {
            new (&m_storage.error) E(other.m_storage.error);
        }
    }

    // Move construction
    Result(Result&& other) noexcept(
        std::is_nothrow_move_constructible_v<T> &&
        std::is_nothrow_move_constructible_v<E>)
        : m_isOk(other.m_isOk)
    {
        if (m_isOk)
        {
            new (&m_storage.value) T(static_cast<T&&>(other.m_storage.value));
        }
        else
        {
            new (&m_storage.error) E(static_cast<E&&>(other.m_storage.error));
        }
    }

    // Copy assignment
    Result& operator=(const Result& other)
    {
        if (this != &other)
        {
            Destroy();
            m_isOk = other.m_isOk;
            if (m_isOk)
            {
                new (&m_storage.value) T(other.m_storage.value);
            }
            else
            {
                new (&m_storage.error) E(other.m_storage.error);
            }
        }
        return *this;
    }

    // Move assignment
    Result& operator=(Result&& other) noexcept(
        std::is_nothrow_move_constructible_v<T> &&
        std::is_nothrow_move_constructible_v<E>)
    {
        if (this != &other)
        {
            Destroy();
            m_isOk = other.m_isOk;
            if (m_isOk)
            {
                new (&m_storage.value) T(static_cast<T&&>(other.m_storage.value));
            }
            else
            {
                new (&m_storage.error) E(static_cast<E&&>(other.m_storage.error));
            }
        }
        return *this;
    }

    /// @brief Returns true if this Result contains a success value.
    [[nodiscard]] bool IsOk() const { return m_isOk; }

    /// @brief Returns true if this Result contains an error.
    [[nodiscard]] bool IsError() const { return !m_isOk; }

    /// @brief Accesses the success value. Asserts if Result is in error state.
    [[nodiscard]] T& Value()
    {
        GEN_ASSERT(m_isOk, "Result::Value() called on error Result");
        return m_storage.value;
    }

    /// @brief Accesses the success value (const). Asserts if Result is in error state.
    [[nodiscard]] const T& Value() const
    {
        GEN_ASSERT(m_isOk, "Result::Value() called on error Result");
        return m_storage.value;
    }

    /// @brief Accesses the error value. Asserts if Result is in success state.
    [[nodiscard]] E& Error()
    {
        GEN_ASSERT(!m_isOk, "Result::Error() called on success Result");
        return m_storage.error;
    }

    /// @brief Accesses the error value (const). Asserts if Result is in success state.
    [[nodiscard]] const E& Error() const
    {
        GEN_ASSERT(!m_isOk, "Result::Error() called on success Result");
        return m_storage.error;
    }

    /// @brief Returns the value if Ok, otherwise returns the provided default.
    /// @param defaultValue The fallback value.
    [[nodiscard]] T ValueOr(const T& defaultValue) const
    {
        return m_isOk ? m_storage.value : defaultValue;
    }

    /// @brief Returns the value if Ok, otherwise returns the provided default (move).
    /// @param defaultValue The fallback value.
    [[nodiscard]] T ValueOr(T&& defaultValue) const
    {
        return m_isOk ? m_storage.value : static_cast<T&&>(defaultValue);
    }

private:
    Result() = default;

    void Destroy()
    {
        if (m_isOk)
        {
            m_storage.value.~T();
        }
        else
        {
            m_storage.error.~E();
        }
    }

    union Storage
    {
        T value;
        E error;

        // Union with non-trivial members needs explicit constructors
        Storage() {}
        ~Storage() {}
    };

    Storage m_storage{};
    bool    m_isOk = false;
};

/// @brief Specialization for void success type (Result<void, E>).
///
/// Used when a function can fail but has no return value on success.
///
/// Usage:
/// @code
///     Result<void, FileError> result = WriteFile("data.bin", data);
///     if (result.IsError()) { /* handle error */ }
/// @endcode
template<typename E>
class Result<void, E>
{
public:
    /// @brief Creates a success Result (no value).
    [[nodiscard]] static Result Ok()
    {
        Result r;
        r.m_isOk = true;
        return r;
    }

    /// @brief Creates an error Result containing an error.
    [[nodiscard]] static Result Err(const E& error)
    {
        Result r;
        r.m_isOk = false;
        r.m_error = error;
        return r;
    }

    /// @brief Creates an error Result by moving an error.
    [[nodiscard]] static Result Err(E&& error)
    {
        Result r;
        r.m_isOk = false;
        r.m_error = static_cast<E&&>(error);
        return r;
    }

    /// @brief Returns true if this Result represents success.
    [[nodiscard]] bool IsOk() const { return m_isOk; }

    /// @brief Returns true if this Result contains an error.
    [[nodiscard]] bool IsError() const { return !m_isOk; }

    /// @brief Accesses the error value. Asserts if Result is in success state.
    [[nodiscard]] E& Error()
    {
        GEN_ASSERT(!m_isOk, "Result<void,E>::Error() called on success Result");
        return m_error;
    }

    /// @brief Accesses the error value (const). Asserts if Result is in success state.
    [[nodiscard]] const E& Error() const
    {
        GEN_ASSERT(!m_isOk, "Result<void,E>::Error() called on success Result");
        return m_error;
    }

private:
    Result() = default;

    E    m_error{};
    bool m_isOk = false;
};

} // namespace Genesis
