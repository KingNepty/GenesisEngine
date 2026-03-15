/// @file FileWatcher.cpp
/// @brief Win32 implementation of file system change detection.
/// @details Uses ReadDirectoryChangesW with overlapped I/O to detect
///          file creates, modifications, deletions, and renames in a
///          watched directory tree.

#include <Genesis/Platform/FileWatcher.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Log/Log.h>
#include <Genesis/Core/Memory/Allocator.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#endif

#include <cstring>

namespace Genesis::Platform
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Platform;
} // anonymous namespace

FileWatcher::FileWatcher(Core::Memory::Allocator* allocator)
    : m_allocator(allocator)
{
    GEN_ASSERT(allocator != nullptr, "FileWatcher: allocator must not be null");
}

FileWatcher::~FileWatcher()
{
    Shutdown();
}

bool FileWatcher::Initialize(StringView rootPath)
{
    if (m_watching)
    {
        GEN_LOG_WARN(kLogCategory, "[FileWatcher] Already watching, shutting down first");
        Shutdown();
    }

    if (rootPath.IsEmpty())
    {
        GEN_LOG_ERROR(kLogCategory, "[FileWatcher] Root path is empty");
        return false;
    }

#ifdef _WIN32
    // Null-terminate the path on the stack.
    char pathBuf[1024] = {};
    const usize copyLen = (rootPath.Length() < sizeof(pathBuf) - 1)
                            ? rootPath.Length()
                            : sizeof(pathBuf) - 1;
    std::memcpy(pathBuf, rootPath.Data(), copyLen);
    pathBuf[copyLen] = '\0';

    HANDLE dirHandle = ::CreateFileA(
        pathBuf,
        FILE_LIST_DIRECTORY,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED,
        nullptr);

    if (dirHandle == INVALID_HANDLE_VALUE)
    {
        GEN_LOG_ERROR(kLogCategory, "[FileWatcher] Failed to open directory: %s", pathBuf);
        return false;
    }

    m_directoryHandle = dirHandle;

    // Allocate notification buffers.
    m_buffer     = static_cast<u8*>(m_allocator->Allocate(kBufferSize, 8));
    m_backBuffer = static_cast<u8*>(m_allocator->Allocate(kBufferSize, 8));

    if (m_buffer == nullptr || m_backBuffer == nullptr)
    {
        GEN_LOG_ERROR(kLogCategory, "[FileWatcher] Failed to allocate notification buffers");
        Shutdown();
        return false;
    }

    std::memset(m_buffer, 0, kBufferSize);
    std::memset(m_backBuffer, 0, kBufferSize);

    // Allocate OVERLAPPED struct.
    auto* overlapped = static_cast<OVERLAPPED*>(m_allocator->Allocate(sizeof(OVERLAPPED), 8));
    if (overlapped == nullptr)
    {
        GEN_LOG_ERROR(kLogCategory, "[FileWatcher] Failed to allocate OVERLAPPED");
        Shutdown();
        return false;
    }
    std::memset(overlapped, 0, sizeof(OVERLAPPED));
    overlapped->hEvent = ::CreateEventA(nullptr, TRUE, FALSE, nullptr);
    m_overlapped = overlapped;

    m_watching = true;
    m_pendingWriteIndex = 0;
    m_pendingReadIndex  = 0;
    m_pendingCount      = 0;

    IssueRead();

    GEN_LOG_INFO(kLogCategory, "[FileWatcher] Watching directory: %s", pathBuf);
    return true;
#else
    GEN_LOG_ERROR(kLogCategory, "[FileWatcher] Not implemented on this platform");
    return false;
#endif
}

void FileWatcher::Shutdown()
{
#ifdef _WIN32
    if (m_overlapped != nullptr)
    {
        auto* overlapped = static_cast<OVERLAPPED*>(m_overlapped);
        if (m_directoryHandle != nullptr && m_directoryHandle != INVALID_HANDLE_VALUE)
        {
            ::CancelIoEx(static_cast<HANDLE>(m_directoryHandle), overlapped);
        }
        if (overlapped->hEvent != nullptr)
        {
            ::CloseHandle(overlapped->hEvent);
        }
        m_allocator->Deallocate(overlapped);
        m_overlapped = nullptr;
    }

    if (m_directoryHandle != nullptr && m_directoryHandle != INVALID_HANDLE_VALUE)
    {
        ::CloseHandle(static_cast<HANDLE>(m_directoryHandle));
        m_directoryHandle = nullptr;
    }

    if (m_buffer != nullptr)
    {
        m_allocator->Deallocate(m_buffer);
        m_buffer = nullptr;
    }

    if (m_backBuffer != nullptr)
    {
        m_allocator->Deallocate(m_backBuffer);
        m_backBuffer = nullptr;
    }
#endif

    m_watching          = false;
    m_pendingWriteIndex = 0;
    m_pendingReadIndex  = 0;
    m_pendingCount      = 0;

    GEN_LOG_INFO(kLogCategory, "[FileWatcher] Shutdown");
}

u32 FileWatcher::PollChanges(FileChangeEvent* outEvents, u32 maxEvents)
{
    if (!m_watching || outEvents == nullptr || maxEvents == 0)
    {
        return 0;
    }

#ifdef _WIN32
    auto* overlapped = static_cast<OVERLAPPED*>(m_overlapped);
    HANDLE dirHandle = static_cast<HANDLE>(m_directoryHandle);

    // Check if the async ReadDirectoryChangesW has completed.
    DWORD bytesTransferred = 0;
    BOOL completed = ::GetOverlappedResult(dirHandle, overlapped, &bytesTransferred, FALSE);

    if (completed && bytesTransferred > 0)
    {
        // Swap buffers so we can process while issuing a new read.
        u8* temp     = m_backBuffer;
        m_backBuffer = m_buffer;
        m_buffer     = temp;

        // Issue next read immediately to minimize lost events.
        IssueRead();

        // Parse the FILE_NOTIFY_INFORMATION records.
        const u8* ptr = m_backBuffer;
        for (;;)
        {
            const auto* info = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(ptr);

            if (m_pendingCount < kMaxPendingEvents)
            {
                FileChangeEvent& evt = m_pendingEvents[m_pendingWriteIndex % kMaxPendingEvents];
                std::memset(&evt, 0, sizeof(FileChangeEvent));

                switch (info->Action)
                {
                    case FILE_ACTION_ADDED:
                        evt.type = FileChangeType::Created;
                        break;
                    case FILE_ACTION_REMOVED:
                        evt.type = FileChangeType::Deleted;
                        break;
                    case FILE_ACTION_MODIFIED:
                        evt.type = FileChangeType::Modified;
                        break;
                    case FILE_ACTION_RENAMED_OLD_NAME:
                        evt.type = FileChangeType::Renamed;
                        break;
                    case FILE_ACTION_RENAMED_NEW_NAME:
                        evt.type = FileChangeType::Modified;
                        break;
                    default:
                        evt.type = FileChangeType::Modified;
                        break;
                }

                // Convert wide-char filename to narrow char.
                const DWORD nameChars = info->FileNameLength / sizeof(WCHAR);
                const DWORD maxCopyChars = (nameChars < sizeof(evt.path) - 1)
                                             ? nameChars
                                             : static_cast<DWORD>(sizeof(evt.path) - 1);

                ::WideCharToMultiByte(
                    CP_UTF8,
                    0,
                    info->FileName,
                    static_cast<int>(nameChars),
                    evt.path,
                    static_cast<int>(maxCopyChars),
                    nullptr,
                    nullptr);

                // Normalize backslashes to forward slashes.
                for (u32 i = 0; i < maxCopyChars; ++i)
                {
                    if (evt.path[i] == '\\')
                    {
                        evt.path[i] = '/';
                    }
                }

                ++m_pendingWriteIndex;
                ++m_pendingCount;
            }

            if (info->NextEntryOffset == 0)
            {
                break;
            }
            ptr += info->NextEntryOffset;
        }
    }
    else if (!completed)
    {
        DWORD err = ::GetLastError();
        if (err != ERROR_IO_INCOMPLETE && err != ERROR_IO_PENDING)
        {
            GEN_LOG_WARN(kLogCategory, "[FileWatcher] Overlapped error: %u", err);
            // Re-issue the read to recover.
            IssueRead();
        }
    }
    else
    {
        // completed but 0 bytes — re-issue.
        IssueRead();
    }
#endif

    // Drain pending events into caller's buffer.
    u32 outputCount = 0;
    while (m_pendingCount > 0 && outputCount < maxEvents)
    {
        outEvents[outputCount] = m_pendingEvents[m_pendingReadIndex % kMaxPendingEvents];
        ++m_pendingReadIndex;
        --m_pendingCount;
        ++outputCount;
    }

    return outputCount;
}

bool FileWatcher::IsWatching() const
{
    return m_watching;
}

void FileWatcher::IssueRead()
{
#ifdef _WIN32
    if (m_directoryHandle == nullptr || m_directoryHandle == INVALID_HANDLE_VALUE)
    {
        return;
    }
    if (m_buffer == nullptr || m_overlapped == nullptr)
    {
        return;
    }

    auto* overlapped = static_cast<OVERLAPPED*>(m_overlapped);
    ::ResetEvent(overlapped->hEvent);
    std::memset(m_buffer, 0, kBufferSize);

    BOOL ok = ::ReadDirectoryChangesW(
        static_cast<HANDLE>(m_directoryHandle),
        m_buffer,
        kBufferSize,
        TRUE,  // Watch subtree.
        FILE_NOTIFY_CHANGE_FILE_NAME |
        FILE_NOTIFY_CHANGE_DIR_NAME  |
        FILE_NOTIFY_CHANGE_LAST_WRITE |
        FILE_NOTIFY_CHANGE_SIZE |
        FILE_NOTIFY_CHANGE_CREATION,
        nullptr,
        overlapped,
        nullptr);

    if (!ok)
    {
        DWORD err = ::GetLastError();
        if (err != ERROR_IO_PENDING)
        {
            GEN_LOG_ERROR(kLogCategory, "[FileWatcher] ReadDirectoryChangesW failed: %u", err);
        }
    }
#endif
}

} // namespace Genesis::Platform
