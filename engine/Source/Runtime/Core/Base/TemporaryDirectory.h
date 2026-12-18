#pragma once

#include <filesystem>
#include <string>
#include <system_error>

#if !defined(_WIN32)
    #include <unistd.h>
#endif

#include <cstdio>

namespace ZTemp
{
    // Return a writable temporary directory, or an empty path when none is available.
    // Never throws: std::filesystem::temp_directory_path() (the throwing overload) reads
    // TMPDIR/TMP/TEMP and throws filesystem_error when the value is not a directory.
    // On Android/OHOS there is no /tmp, and TMPDIR can be polluted by the host process
    // (observed: " /tmp"), which used to escape as an uncaught exception and turn into
    // std::terminate -> abort_message -> SIGABRT in libZRuntimeShared.so.
    //
    // Callers must check for an empty result and log a warning; do not fall back to the
    // throwing overload.
    inline std::filesystem::path GetWritableTempDirectory()
    {
        std::error_code ec;
        std::filesystem::path temp = std::filesystem::temp_directory_path(ec);
        if (!ec && !temp.empty())
        {
            return temp;
        }

#if defined(__ANDROID__) || defined(__OHOS__)
        // The app-private cache directory is the only reliably writable location for
        // an embedded shared library (no JNI/NativeActivity handle here). The package
        // name is the first NUL-terminated field of /proc/self/cmdline; remote
        // processes use "<package>:<suffix>", so trim at ':'.
        std::string package;
        if (FILE* cmdline = std::fopen("/proc/self/cmdline", "rb"))
        {
            char buffer[256]{};
            const size_t count = std::fread(buffer, 1, sizeof(buffer) - 1, cmdline);
            std::fclose(cmdline);
            package.assign(buffer, count);
            if (const size_t nul = package.find('\0'); nul != std::string::npos)
            {
                package.resize(nul);
            }
            if (const size_t colon = package.find(':'); colon != std::string::npos)
            {
                package.resize(colon);
            }
        }

        if (!package.empty())
        {
            const std::filesystem::path candidates[] = {
                std::filesystem::path("/data/data") / package / "cache",
                std::filesystem::path("/data/user/0") / package / "cache",
                std::filesystem::path("/sdcard/Android/data") / package / "cache",
            };
            for (const std::filesystem::path& candidate : candidates)
            {
                std::error_code dir_ec;
                if (std::filesystem::is_directory(candidate, dir_ec) && ::access(candidate.c_str(), W_OK) == 0)
                {
                    return candidate;
                }
            }
        }

        const std::filesystem::path local_tmp("/data/local/tmp");
        std::error_code local_ec;
        if (std::filesystem::is_directory(local_tmp, local_ec) && ::access(local_tmp.c_str(), W_OK) == 0)
        {
            return local_tmp;
        }
#endif

        return {};
    }
}  // namespace ZTemp
