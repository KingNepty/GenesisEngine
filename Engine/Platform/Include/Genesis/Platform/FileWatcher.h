#pragma once

/// @file FileWatcher.h
/// @brief Asynchronous file system change detection using OS-native APIs.
/// @details Monitors a directory tree for file creates, modifications, deletions,
///          and renames. Uses ReadDirectoryChangesW on Windows, inotify on Linux.
///          Polling-based retrieval via PollChanges() — no callbacks, no threads
///          created internally. Caller is responsible for calling PollChanges()
///          each frame from a known thread.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/String/StringView.h>

namespace Genesis::Core::Memory { class Allocator; }

namespace Genesis::Platform
{

/// @brief Kind of file system change detected.
enum class FileChangeType : u8
{
    Created,     ///< A new file was created.
    Modified,    ///< An existing file's contents changed.
    Deleted,     ///< A file was removed.
    Renamed,     ///< A file was renamed (old name in path, new name in newPath).
};

/// @brief A single detected file change event.
struct FileChangeEvent
{
    FileChangeType type = FileChangeType::Modified;
    char           path[512]    = {};   ///< Relative path from watch root.
    char           newPath[512] = {};   ///< Only valid for Renamed events.
};

/// @brief Watches a directory tree for file system changes.
///
/// Call Initialize() with the root directory, then PollChanges() each frame
/// to drain accumulated change events. Uses ReadDirectoryChangesW on Windows.
///
/// @note Not thread-safe. Call all methods from the same thread (typically main).
class FileWatcher
{
public:
    explicit FileWatcher(Core::Memory::Allocator* allocator);
    ~FileWatcher();

    FileWatcher(const FileWatcher&) = delete;
    FileWatcher& operator=(const FileWatcher&) = delete;
    FileWatcher(FileWatcher&&) = delete;
    FileWatcher& operator=(FileWatcher&&) = delete;

    /// @brief Starts watching a directory tree for changes.
    /// @param rootPath Absolute or relative root directory to watch.
    /// @return true on success, false if the directory cannot be opened.
    [[nodiscard]] bool Initialize(StringView rootPath);

    /// @brief Stops watching and releases OS handles.
    void Shutdown();

    /// @brief Polls for accumulated file changes since the last call.
    /// @param outEvents Pointer to array buffer for storing events.
    /// @param maxEvents Maximum number of events to retrieve.
    /// @return Number of events written to outEvents.
    [[nodiscard]] u32 PollChanges(FileChangeEvent* outEvents, u32 maxEvents);

    /// @brief Returns true if the watcher is initialized and watching.
    [[nodiscard]] bool IsWatching() const;

private:
    /// @brief Issues an overlapped ReadDirectoryChangesW request.
    void IssueRead();

    Core::Memory::Allocator* m_allocator = nullptr;
    void*                    m_directoryHandle = nullptr;
    void*                    m_overlapped      = nullptr;
    u8*                      m_buffer          = nullptr;
    u8*                      m_backBuffer      = nullptr;
    bool                     m_watching        = false;

    static constexpr u32 kBufferSize = 32 * 1024;

    // Ring buffer for accumulated events.
    static constexpr u32 kMaxPendingEvents = 256;
    FileChangeEvent      m_pendingEvents[kMaxPendingEvents] = {};
    u32                  m_pendingWriteIndex = 0;
    u32                  m_pendingReadIndex  = 0;
    u32                  m_pendingCount      = 0;
};

} // namespace Genesis::Platform
