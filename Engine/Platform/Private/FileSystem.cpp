/// @file FileSystem.cpp
/// @brief Implementation of synchronous file I/O operations.

#include <Genesis/Platform/FileSystem.h>
#include <Genesis/Core/Assert.h>

#include <cstdio>

#if defined(GEN_PLATFORM_WINDOWS)
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <Windows.h>
    #undef CreateDirectory   // Win32 macro collides with our function name
    #undef DeleteFile
    #undef CopyFile
#else
    #include <sys/stat.h>
    #include <unistd.h>
#endif

namespace Genesis::Platform
{

// ── Internal Helpers ────────────────────────────────────────────────────────

namespace
{

/// @brief Copies a StringView into a null-terminated stack buffer.
/// @return true if the path fit in the buffer, false if truncated.
bool CopyPathToBuffer(StringView path, char* buffer, usize bufferSize)
{
    if (path.Length() >= bufferSize)
    {
        return false;
    }
    for (usize i = 0; i < path.Length(); ++i)
    {
        buffer[i] = path[i];
    }
    buffer[path.Length()] = '\0';
    return true;
}

constexpr usize kPathBufferSize = 1024;

} // anonymous namespace

// ── File System Functions ───────────────────────────────────────────────────

[[nodiscard]] bool FileExists(StringView path)
{
    char buf[kPathBufferSize];
    if (!CopyPathToBuffer(path, buf, kPathBufferSize))
    {
        return false;
    }

#if defined(GEN_PLATFORM_WINDOWS)
    DWORD attrs = GetFileAttributesA(buf);
    return attrs != INVALID_FILE_ATTRIBUTES;
#else
    struct stat st;
    return stat(buf, &st) == 0;
#endif
}

[[nodiscard]] bool IsDirectory(StringView path)
{
    char buf[kPathBufferSize];
    if (!CopyPathToBuffer(path, buf, kPathBufferSize))
    {
        return false;
    }

#if defined(GEN_PLATFORM_WINDOWS)
    DWORD attrs = GetFileAttributesA(buf);
    return (attrs != INVALID_FILE_ATTRIBUTES) && (attrs & FILE_ATTRIBUTE_DIRECTORY);
#else
    struct stat st;
    if (stat(buf, &st) != 0)
    {
        return false;
    }
    return S_ISDIR(st.st_mode);
#endif
}

[[nodiscard]] Result<usize, FileError> GetFileSize(StringView path)
{
    char buf[kPathBufferSize];
    if (!CopyPathToBuffer(path, buf, kPathBufferSize))
    {
        return Result<usize, FileError>::Err(FileError::InvalidPath);
    }

#if defined(GEN_PLATFORM_WINDOWS)
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (!GetFileAttributesExA(buf, GetFileExInfoStandard, &data))
    {
        return Result<usize, FileError>::Err(FileError::NotFound);
    }
    usize size = (static_cast<usize>(data.nFileSizeHigh) << 32)
               | static_cast<usize>(data.nFileSizeLow);
    return Result<usize, FileError>::Ok(size);
#else
    struct stat st;
    if (stat(buf, &st) != 0)
    {
        return Result<usize, FileError>::Err(FileError::NotFound);
    }
    return Result<usize, FileError>::Ok(static_cast<usize>(st.st_size));
#endif
}

[[nodiscard]] Result<Array<u8>, FileError>
ReadFileBytes(StringView path, Core::Memory::Allocator* allocator)
{
    GEN_ASSERT(allocator != nullptr, "ReadFileBytes — allocator must not be null");

    char buf[kPathBufferSize];
    if (!CopyPathToBuffer(path, buf, kPathBufferSize))
    {
        return Result<Array<u8>, FileError>::Err(FileError::InvalidPath);
    }

    std::FILE* file = std::fopen(buf, "rb");
    if (!file)
    {
        return Result<Array<u8>, FileError>::Err(FileError::NotFound);
    }

    // Get file size
    std::fseek(file, 0, SEEK_END);
    long fileSize = std::ftell(file);
    std::fseek(file, 0, SEEK_SET);

    if (fileSize < 0)
    {
        std::fclose(file);
        return Result<Array<u8>, FileError>::Err(FileError::ReadFailed);
    }

    Array<u8> result(allocator);
    result.Resize(static_cast<usize>(fileSize));

    usize bytesRead = std::fread(result.Data(), 1, static_cast<usize>(fileSize), file);
    std::fclose(file);

    if (bytesRead != static_cast<usize>(fileSize))
    {
        return Result<Array<u8>, FileError>::Err(FileError::ReadFailed);
    }

    return Result<Array<u8>, FileError>::Ok(static_cast<Array<u8>&&>(result));
}

[[nodiscard]] Result<Array<char>, FileError>
ReadFileText(StringView path, Core::Memory::Allocator* allocator)
{
    GEN_ASSERT(allocator != nullptr, "ReadFileText — allocator must not be null");

    char buf[kPathBufferSize];
    if (!CopyPathToBuffer(path, buf, kPathBufferSize))
    {
        return Result<Array<char>, FileError>::Err(FileError::InvalidPath);
    }

    std::FILE* file = std::fopen(buf, "rb");
    if (!file)
    {
        return Result<Array<char>, FileError>::Err(FileError::NotFound);
    }

    std::fseek(file, 0, SEEK_END);
    long fileSize = std::ftell(file);
    std::fseek(file, 0, SEEK_SET);

    if (fileSize < 0)
    {
        std::fclose(file);
        return Result<Array<char>, FileError>::Err(FileError::ReadFailed);
    }

    // +1 for null terminator
    Array<char> result(allocator);
    result.Resize(static_cast<usize>(fileSize) + 1);

    usize bytesRead = std::fread(result.Data(), 1, static_cast<usize>(fileSize), file);
    std::fclose(file);

    if (bytesRead != static_cast<usize>(fileSize))
    {
        return Result<Array<char>, FileError>::Err(FileError::ReadFailed);
    }

    result[static_cast<usize>(fileSize)] = '\0';
    return Result<Array<char>, FileError>::Ok(static_cast<Array<char>&&>(result));
}

[[nodiscard]] Result<bool, FileError>
WriteFileBytes(StringView path, const void* data, usize size)
{
    char buf[kPathBufferSize];
    if (!CopyPathToBuffer(path, buf, kPathBufferSize))
    {
        return Result<bool, FileError>::Err(FileError::InvalidPath);
    }

    std::FILE* file = std::fopen(buf, "wb");
    if (!file)
    {
        return Result<bool, FileError>::Err(FileError::WriteFailed);
    }

    if (size > 0)
    {
        usize bytesWritten = std::fwrite(data, 1, size, file);
        std::fclose(file);

        if (bytesWritten != size)
        {
            return Result<bool, FileError>::Err(FileError::WriteFailed);
        }
    }
    else
    {
        std::fclose(file);
    }

    return Result<bool, FileError>::Ok(true);
}

[[nodiscard]] Result<bool, FileError>
WriteFileText(StringView path, StringView text)
{
    return WriteFileBytes(path, text.Data(), text.Length());
}

[[nodiscard]] Result<bool, FileError> CreateDirectory(StringView path)
{
    char buf[kPathBufferSize];
    if (!CopyPathToBuffer(path, buf, kPathBufferSize))
    {
        return Result<bool, FileError>::Err(FileError::InvalidPath);
    }

#if defined(GEN_PLATFORM_WINDOWS)
    if (::CreateDirectoryA(buf, nullptr) || GetLastError() == ERROR_ALREADY_EXISTS)
    {
        return Result<bool, FileError>::Ok(true);
    }
    return Result<bool, FileError>::Err(FileError::WriteFailed);
#else
    if (mkdir(buf, 0755) == 0 || errno == EEXIST)
    {
        return Result<bool, FileError>::Ok(true);
    }
    return Result<bool, FileError>::Err(FileError::WriteFailed);
#endif
}

[[nodiscard]] Result<Array<char>, FileError>
GetAbsolutePath(StringView relativePath, Core::Memory::Allocator* allocator)
{
    GEN_ASSERT(allocator != nullptr, "GetAbsolutePath — allocator must not be null");

    char relBuf[kPathBufferSize];
    if (!CopyPathToBuffer(relativePath, relBuf, kPathBufferSize))
    {
        return Result<Array<char>, FileError>::Err(FileError::InvalidPath);
    }

#if defined(GEN_PLATFORM_WINDOWS)
    char absBuf[MAX_PATH];
    DWORD len = GetFullPathNameA(relBuf, MAX_PATH, absBuf, nullptr);
    if (len == 0 || len >= MAX_PATH)
    {
        return Result<Array<char>, FileError>::Err(FileError::InvalidPath);
    }

    Array<char> result(allocator);
    result.Resize(static_cast<usize>(len) + 1);
    for (DWORD i = 0; i <= len; ++i)
    {
        result[i] = absBuf[i];
    }
    return Result<Array<char>, FileError>::Ok(static_cast<Array<char>&&>(result));
#else
    char absBuf[PATH_MAX];
    if (!realpath(relBuf, absBuf))
    {
        return Result<Array<char>, FileError>::Err(FileError::NotFound);
    }

    usize len = strlen(absBuf);
    Array<char> result(allocator);
    result.Resize(len + 1);
    for (usize i = 0; i <= len; ++i)
    {
        result[i] = absBuf[i];
    }
    return Result<Array<char>, FileError>::Ok(static_cast<Array<char>&&>(result));
#endif
}

} // namespace Genesis::Platform
