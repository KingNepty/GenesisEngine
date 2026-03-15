#pragma once

/// @file FileSystem.h
/// @brief Synchronous file I/O and path utilities.
/// @details Provides file read/write/exists operations with Result-based
///          error handling. All filesystem access goes through this module —
///          no direct fopen/ifstream elsewhere in engine code.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Result.h>
#include <Genesis/Core/String/StringView.h>
#include <Genesis/Core/Containers/Array.h>

namespace Genesis::Core::Memory { class Allocator; }

namespace Genesis::Platform
{

// ── Error Types ─────────────────────────────────────────────────────────────

/// @brief File operation error codes.
enum class FileError : u8
{
    NotFound,       ///< File or directory does not exist.
    AccessDenied,   ///< Permission denied.
    ReadFailed,     ///< Read operation failed.
    WriteFailed,    ///< Write operation failed.
    AlreadyExists,  ///< File already exists (when exclusive create is requested).
    InvalidPath,    ///< Path is malformed or empty.
    OutOfMemory,    ///< Failed to allocate buffer for file contents.
};

// ── File System Functions ───────────────────────────────────────────────────

/// @brief Checks if a file or directory exists at the given path.
/// @param path File or directory path.
/// @return true if the path exists.
[[nodiscard]] bool FileExists(StringView path);

/// @brief Checks if the given path is a directory.
/// @param path Path to check.
/// @return true if the path exists and is a directory.
[[nodiscard]] bool IsDirectory(StringView path);

/// @brief Returns the size of a file in bytes.
/// @param path Path to the file.
/// @return File size on success, or FileError on failure.
[[nodiscard]] Result<usize, FileError> GetFileSize(StringView path);

/// @brief Reads the entire contents of a file into a byte array.
/// @param path Path to the file.
/// @param allocator Allocator for the output buffer.
/// @return Array of bytes on success, or FileError on failure.
[[nodiscard]] Result<Array<u8>, FileError>
ReadFileBytes(StringView path, Core::Memory::Allocator* allocator);

/// @brief Reads the entire contents of a file as a string.
/// @param path Path to the file.
/// @param allocator Allocator for the output string buffer.
/// @return Array of chars (null-terminated) on success, or FileError on failure.
[[nodiscard]] Result<Array<char>, FileError>
ReadFileText(StringView path, Core::Memory::Allocator* allocator);

/// @brief Writes raw bytes to a file, creating or overwriting it.
/// @param path Path to the file.
/// @param data Pointer to the data to write.
/// @param size Number of bytes to write.
/// @return Ok on success, or FileError on failure.
[[nodiscard]] Result<bool, FileError>
WriteFileBytes(StringView path, const void* data, usize size);

/// @brief Writes a string to a file, creating or overwriting it.
/// @param path Path to the file.
/// @param text Text to write (not required to be null-terminated).
/// @return Ok on success, or FileError on failure.
[[nodiscard]] Result<bool, FileError>
WriteFileText(StringView path, StringView text);

/// @brief Creates a directory (and intermediate directories if needed).
/// @param path Directory path to create.
/// @return Ok on success, or FileError on failure.
[[nodiscard]] Result<bool, FileError> CreateDirectory(StringView path);

/// @brief Returns the absolute path for a relative path.
/// @param relativePath The relative path to resolve.
/// @param allocator Allocator for the output buffer.
/// @return Absolute path on success, or FileError on failure.
[[nodiscard]] Result<Array<char>, FileError>
GetAbsolutePath(StringView relativePath, Core::Memory::Allocator* allocator);

} // namespace Genesis::Platform
