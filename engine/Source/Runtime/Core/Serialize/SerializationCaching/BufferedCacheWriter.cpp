#include "BufferedCacheWriter.h"

#include "CachedWriter.h"
#include "Runtime/Core/Base/TemporaryDirectory.h"
#include "Runtime/Core/Log/LogSystem.h"

#include <algorithm>
#include <atomic>

BufferedCacheWriter::BufferedCacheWriter(size_t cacheLimit)
    : m_LockCount(0),
      m_BlockOnDisk(0),
      m_Size(0),
      m_CacheLimit(cacheLimit)
{
}

void BufferedCacheWriter::LockCacheBlock(size_t block, uint8_t** startPos, uint8_t** endPos)
{
    if (block)
    {
        FlushToDisk();
    }

    auto cacheInitialSize = std::min<size_t>(m_CacheLimit, kCacheInitialSize);
    if (m_Memory.size() < cacheInitialSize)
        m_Memory.resize(cacheInitialSize);

    *startPos = m_Memory.data();
    *endPos = m_Memory.data() + m_Memory.size();

    m_LockCount++;
}

void BufferedCacheWriter::UnlockCacheBlock(size_t block)
{
    m_LockCount--;
}

void BufferedCacheWriter::PreallocateForWrite(size_t block, uint8_t** startPos, uint8_t** endPos, size_t sizeOfWrite)
{
    auto cacheSize = std::min<size_t>(m_CacheLimit, kCacheSize);
    size_t newCacheSize = (m_Memory.size() + sizeOfWrite + cacheSize - 1) / cacheSize * cacheSize;
    newCacheSize = std::min<size_t>(newCacheSize, m_CacheLimit);

    if (newCacheSize <= m_Memory.size())
        return;

    if (newCacheSize < m_CacheLimit / 2)
        m_Memory.resize(newCacheSize);
    else
    {
        m_Memory.resize(m_CacheLimit);
    }

    *startPos = m_Memory.data();
    *endPos = m_Memory.data() + m_Memory.size();
}

bool BufferedCacheWriter::CompleteWriting(size_t size)
{
    m_Size = size;
    return true;
}

size_t BufferedCacheWriter::GetCacheSize()
{
    return std::max<size_t>(m_Memory.size(), std::min<size_t>(m_CacheLimit, kCacheInitialSize));
}

void BufferedCacheWriter::FlushToDisk()
{
    // Unity BufferedCacheWriter::FlushToDisk (Runtime/Serialize/SerializationCaching/
    // BufferedCacheWriter.cpp): the memory buffer is reused across blocks; once it
    // overflows kCacheLimit the full block is spilled to a temporary file. The
    // temp file is opened lazily on the first flush -- this Open() was missing in
    // ZEngine, so File::Write dereferenced a null FileAccessor (see the profiler
    // save crash: FileAccessor::Write -> File::Write -> FlushToDisk).
    if (!m_BlockOnDisk)
    {
        static std::atomic<uint64_t> tempFileCounter{0};
        const uint64_t id = tempFileCounter.fetch_add(1, std::memory_order_relaxed);
        // Android/OHOS have no /tmp and TMPDIR may be set to an invalid path by the
        // host process (observed: " /tmp"). The throwing temp_directory_path() overload
        // escapes as std::terminate -> SIGABRT, so use the error_code-based helper and
        // bail out (with a log) instead of writing to an unusable location.
        const std::filesystem::path temp_dir = ZTemp::GetWritableTempDirectory();
        if (temp_dir.empty())
        {
            LOG_ERROR(ZEngine, "BufferedCacheWriter::FlushToDisk: no writable temp directory (TMPDIR may be invalid); disk spill disabled");
            return;
        }
        m_TempPath = temp_dir / ("zengine_serialize_" + std::to_string(id) + ".tmp");
        if (!m_File.Open(m_TempPath, kReadWritePermission, kNormalBehavior))
        {
            LOG_ERROR(ZEngine, "BufferedCacheWriter::FlushToDisk: cannot open '{}'; disk spill disabled", m_TempPath.generic_string());
            m_TempPath.clear();
            return;
        }
    }

    m_BlockOnDisk++;
    m_File.Write(m_Memory.data(), m_Memory.size());
}

void BufferedCacheWriter::WriteAndClose(CachedWriter& writer)
{
    if (m_BlockOnDisk)
    {
        const size_t cacheSize = GetCacheSize();
        const size_t totalOnDisk = m_BlockOnDisk * cacheSize;

        std::vector<uint8_t> buffer(kCacheSize);
        size_t remaining = totalOnDisk;
        uint64_t offset = 0;
        while (remaining)
        {
            const size_t chunk = std::min<size_t>(remaining, buffer.size());
            const size_t read = m_File.Read(FileSize(offset), buffer.data(), chunk);
            writer.Write(buffer.data(), read);
            offset += static_cast<uint64_t>(read);
            remaining -= read;
        }
    }

    // Disk spill can be disabled at runtime (invalid TMPDIR / unwritable cache dir),
    // in which case the tail must stay within the in-memory block.
    const size_t written_on_disk = m_BlockOnDisk * GetCacheSize();
    const size_t tail = m_Size > written_on_disk ? std::min(m_Size - written_on_disk, m_Memory.size()) : 0;
    writer.Write(m_Memory.data(), tail);

    Reset();
}

void BufferedCacheWriter::Reset()
{
    if (m_BlockOnDisk)
    {
        m_File.Close();
        std::error_code ec;
        std::filesystem::remove(m_TempPath, ec);
        m_BlockOnDisk = 0;
    }

    m_Memory.clear();
}