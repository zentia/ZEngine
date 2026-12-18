#pragma once

#include <filesystem>

// =====================================================================================
// WriteFaultInjection -- TEST SEAM for the serialization write path.
// -------------------------------------------------------------------------------------
// A write failure is otherwise only reproducible with a full disk, a revoked handle
// or a read-only directory -- none of which a unit test can conjure. This hook lets a
// test fail ONE chosen file operation and assert both that the failure is REPORTED
// and that the reason is the right one (the reason strings are the whole point: a
// bare `false` tells the user nothing).
//
// Contract:
//   * Default is no hook, i.e. no injection -- production behaviour is bit-for-bit
//     unchanged, at the cost of one null check per file operation.
//   * A hook returns "should this operation fail". When it says yes, the real
//     operation is SKIPPED (short-circuit), so a test never has to actually break a
//     file handle.
//   * Production code never installs a hook. If you find yourself calling SetHook
//     outside a *_SmokeTest, you are in the wrong file.
//
// Only the operations that can hand a reason to a caller are covered; the destructor's
// cleanup Close() is deliberately NOT injectable.
// =====================================================================================
struct WriteFaultInjection
{
    enum class Point
    {
        Open,                 // FileCacherWrite::InitWriteFile
        BlockWrite,           // write-back of a cache block in LockCacheBlock
        DirectWriteCache,     // DirectWrite: flushing the pending cache block
        DirectWriteData,      // DirectWrite: the payload written straight through
        Flush,                // CompleteWriting: final block flush
        Close                 // CompleteWriting: closing the file
    };

    using Hook = bool (*)(Point point, const std::filesystem::path& path);

    static void SetHook(Hook hook) { HookSlot() = hook; }

    static bool ShouldFail(Point point, const std::filesystem::path& path)
    {
        const Hook hook = HookSlot();
        return hook != nullptr && hook(point, path);
    }

private:
    // Function-local static inside an inline function: one instance across all TUs,
    // so this header stays header-only and needs no translation unit of its own.
    static Hook& HookSlot()
    {
        static Hook slot = nullptr;
        return slot;
    }
};
