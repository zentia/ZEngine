#include "CommandSystem.h"

#include "Runtime/Platform/Encoding/EncodingUtils.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>
#ifdef __APPLE__
extern "C"
{
    int* _NSGetArgc(void);
    char*** _NSGetArgv(void);
}
#endif

namespace
{
    // Working directory captured during static initialisation, i.e. before main()
    // gets a chance to chdir. Main.cpp's runEditorUnix() switches to the project
    // directory BEFORE START_SYSTEM(), so by the time CommandSystem parses argv a
    // relative `-p engine/ZGameSmoke.zproject` no longer means what the user meant
    // by it: parent_path() is then resolved against the project directory, the
    // chdir becomes `<project>/engine` (missing), and ProjectInfo::LoadFromFile()
    // gets a path that does not exist - the only visible symptom being an
    // unexplained "[F] Failed to initialize system 'ProjectInfo', rolling back".
    const std::filesystem::path& LaunchWorkingDirectory()
    {
        static const std::filesystem::path captured = [] {
            std::error_code ec;
            std::filesystem::path p = std::filesystem::current_path(ec);
            return ec ? std::filesystem::path{} : p;
        }();
        // Function-local statics initialise on first call. Force that call during
        // static init of this TU so the value is the launch directory, not
        // whatever the cwd happens to be when a system first asks.
        return captured;
    }

    const std::filesystem::path kLaunchWorkingDirectory = LaunchWorkingDirectory();

#if !defined(_WIN32) && !defined(__APPLE__)
    // Linux / other POSIX: there is no _NSGetArgc() equivalent, so read the
    // real command line out of /proc instead of inventing one.
    //
    // The previous behaviour synthesised argc=1 / "ZRuntime" and derived the
    // executable path from the CWD. That silently discarded every argument
    // (-c, -p, --log-level) and -- worse -- made ConfigManager look for
    // ZEditor.ini next to "<cwd>/ZRuntime", so a launched build could not find
    // its own configuration file: exactly the situation a packaged player is
    // in, since it is started from an arbitrary working directory.
    std::vector<std::string> ReadProcCommandLine()
    {
        std::ifstream cmdline("/proc/self/cmdline", std::ios::binary);
        if (!cmdline.is_open())
        {
            return {};
        }

        // NUL-separated, trailing NUL.
        const std::string raw((std::istreambuf_iterator<char>(cmdline)), std::istreambuf_iterator<char>());
        std::vector<std::string> arguments;
        std::size_t pos = 0;
        while (pos < raw.size())
        {
            const std::size_t nul = raw.find('\0', pos);
            if (nul == std::string::npos)
            {
                arguments.emplace_back(raw, pos, raw.size() - pos);
                break;
            }
            arguments.emplace_back(raw, pos, nul - pos);
            pos = nul + 1;
        }
        return arguments;
    }
#endif

#if defined(__APPLE__)
    // ZEditor.app 里 Contents/MacOS/ZEditor 只是指向真身（bin/<Config>/ZEditor）的
    // 相对 symlink，而 ZEditor.ini / asset / resource 全在真身旁边。argv[0] 落在
    // bundle 内部，不解链的话配置会去 Contents/MacOS 底下找 —— 找不到，
    // ConfigManager 初始化失败，进程抛异常退出。双击 .app 时还多一层：CWD 是 /，
    // 连"碰巧相对路径能命中"这回事都没有。
    //
    // Linux 分支读 /proc/self/exe，内核给的就是解链后的真身；这里是 macOS 的对等物。
    std::filesystem::path DereferenceExecutablePath(const std::filesystem::path& path)
    {
        // 用带 error_code 的重载：canonical() 的另一份重载在路径不存在时抛异常，
        // 而启动早期抛异常等于直接崩（没有终端可看）。
        std::error_code ec;
        std::filesystem::path resolved = std::filesystem::canonical(path, ec);
        if (ec)
        {
            return path;
        }
        return resolved;
    }
#endif
}  // namespace

bool CommandSystem::Initialize()
{
    int argc = 0;
    std::vector<std::string> argv_strings;
    std::vector<char*> argv_ptrs;
    std::filesystem::path executable_path;

#ifdef _WIN32
    wargv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!wargv)
    {
        return false;
    }

    argv_strings.reserve(argc);
    for (int i = 0; i < argc; ++i)
    {
        int utf8_size = WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, nullptr, 0, nullptr, nullptr);
        if (utf8_size > 0)
        {
            std::string utf8_str(utf8_size - 1, '\0');
            WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, utf8_str.data(), utf8_size, nullptr, nullptr);
            argv_strings.push_back(std::move(utf8_str));
        }
    }

    char editor_path[MAX_PATH];
    DWORD path_length = GetModuleFileNameA(nullptr, editor_path, MAX_PATH);
    if (path_length == 0 || path_length >= MAX_PATH)
    {
        LocalFree(wargv);
        return false;
    }
    executable_path = std::filesystem::path(editor_path);
#elif defined(__APPLE__)
    int* apple_argc = _NSGetArgc();
    char*** apple_argv = _NSGetArgv();
    argc = (apple_argc != nullptr) ? *apple_argc : 0;
    char** raw_argv = (apple_argv != nullptr) ? *apple_argv : nullptr;

    argv_strings.reserve(argc > 0 ? argc : 1);
    if (raw_argv != nullptr && argc > 0)
    {
        for (int i = 0; i < argc; ++i)
        {
            argv_strings.emplace_back(raw_argv[i] != nullptr ? raw_argv[i] : "");
        }
    }
    else
    {
        argv_strings.emplace_back("ZEditor");
        argc = 1;
    }

    // 先解链再取父目录：bundle 里 argv[0] 是 Contents/MacOS/ZEditor 这个 symlink，
    // 直接用它的父目录拼 ZEditor.ini 必然落空。
    executable_path = DereferenceExecutablePath(std::filesystem::path(argv_strings.front()));
    if (executable_path.is_relative())
    {
        executable_path = std::filesystem::absolute(executable_path);
    }
#else
    argv_strings = ReadProcCommandLine();
    if (argv_strings.empty())
    {
        // No /proc (or it is not mounted): fall back to the old synthesised
        // argv rather than failing to start, so this stays a degraded mode
        // instead of a hard requirement on procfs.
        argv_strings.emplace_back("ZRuntime");
    }
    argc = static_cast<int>(argv_strings.size());

    std::error_code self_ec;
    const std::filesystem::path self_path = std::filesystem::read_symlink("/proc/self/exe", self_ec);
    executable_path = self_ec ? std::filesystem::absolute(std::filesystem::path(argv_strings.front())) : self_path;
    if (executable_path.is_relative())
    {
        executable_path = std::filesystem::absolute(executable_path);
    }
#endif

    // NOTE: every argv_ptrs entry must be taken AFTER argv_strings has stopped
    // growing -- reallocation would invalidate the earlier data() pointers.
    argv_ptrs.reserve(argv_strings.size() + 1);
    for (std::string& argument : argv_strings)
    {
        argv_ptrs.push_back(argument.data());
    }

    argv_ptrs.push_back(nullptr);
    char** argv = argv_ptrs.data();

    // 创建 CommandParser 实例
    parser = std::make_unique<CommandParser>("ZEditor - ZEngine Editor", "ZEditor");

    // 处理延迟注册的选项和标志
    std::vector<std::function<void()>> post_parse_callbacks;
    for (auto& reg : pending_registrations)
    {
        Option* opt = nullptr;
        if (reg.type == PendingRegistration::Type::Option)
        {
            opt = parser->AddOption(reg.names, reg.description);
            if (!reg.default_value.empty() && opt)
            {
                opt->DefaultStr(reg.default_value);
            }
        }
        else
        {
            opt = parser->AddFlag(reg.names, reg.description);
        }
        // 保存回调以便解析后调用
        if (opt && reg.callback)
        {
            post_parse_callbacks.push_back([opt, callback = reg.callback]() { callback(opt); });
        }
    }
    pending_registrations.clear();

    // 执行所有注册的回调函数
    for (auto& callback : init_callbacks)
    {
        callback(parser.get());
    }

    // 注册内置的命令行参数
    std::string config_file_path_str;
    parser->AddOption("-c,--config", config_file_path_str, "Path to configuration file (ZEditor.ini)")
        ->DefaultStr("");

    std::string project_path_str;
    parser->AddOption("-p,--project", project_path_str, "Path to project directory")->DefaultStr("");

    std::string log_level = "info";
    Option* log_level_opt =
        parser->AddOption("-l,--log-level", log_level, "Log level (verbose, debug, info, warning, error, fatal)");
    log_level_opt->DefaultStr("info");
    log_level_opt->Check([](const std::string& value) {
        return value == "verbose" || value == "debug" || value == "info" || value == "warning" || value == "error" ||
               value == "fatal";
    });

    bool show_version = false;
    parser->AddFlag("--version", show_version, "Show version information");

    bool no_load_renderdoc = false;
    parser->AddFlag("--no-load-renderdoc", no_load_renderdoc,
                    "Skip loading RenderDoc in-application API (loaded by default on Windows editor)");

    std::string renderdoc_dll_path;
    parser->AddOption("--renderdoc-dll", renderdoc_dll_path, "Path to renderdoc.dll for in-app capture API")
        ->DefaultStr("");

    // Parse command line arguments
    int parse_result = parser->Parse(argc, argv);
    if (parse_result != 0)
    {
        LOG_ERROR(ZCommandSystem, "ZEditor - parse error");
#ifdef _WIN32
        LocalFree(wargv);
#endif
        return false;
    }

    // 执行延迟注册的回调（解析后）
    for (auto& callback : post_parse_callbacks)
    {
        callback();
    }

    // 变量已经通过绑定自动更新，无需手动获取

    // Handle version flag
    if (show_version)
    {
        LOG_ERROR(ZCommandSystem, "ZEditor - ZEngine Editor");
        LOG_ERROR(ZCommandSystem, "Version: 0.1.0");
#ifdef _WIN32
        LocalFree(wargv);
#endif
        return false;
    }

    // Determine configuration file path: command line > host preset > default.
    //
    // Mobile Player has no command line; ZPlayer_Boot writes the packaged
    // ZEditor.ini path into getConfigFilePath() before START_SYSTEM().  The old
    // unconditional else-branch overwrote it with <exe dir>/ZEditor.ini
    // (/system/bin/... on Android), so ConfigManager kept falling back to empty
    // defaults (no GlobalRenderingRes -> no IBL / camera config -> black screen).
    if (!config_file_path_str.empty())
    {
        config_file_path = config_file_path_str;
    }
    else if (config_file_path.empty())
    {
        config_file_path = executable_path.parent_path() / "ZEditor.ini";
    }

    LOG_INFO(ZEditor, "Configuration file: {}", config_file_path.string());
    // Set working directory to the directory containing project_path_str
    //
    // 只在命令行**真的给了** -p 时才覆盖。
    //
    // Player（移动端 / Web / 外部宿主）没有命令行：工程路径是 ZPlayer_Boot 在
    // RegisterGameRuntime() 之后、START_SYSTEM() 之前写进来的（见 PlayerShell.cpp）。
    // 这里原来是无条件 `project_path = project_path_str`，而 project_path_str 在
    // 没有 -p 时是空串 —— 于是在 iOS 上把刚写进来的值冲成空，ProjectInfo::
    // LoadFromFile("") 走 `!exists("")` 直接返回 false，日志里只剩一行没头没尾的
    //     [F] Failed to initialize system 'ProjectInfo', rolling back
    // 前面一行解释都没有（2026-10-30 实际踩到）。
    //
    // 语义：命令行 > 宿主预设 > 空。
    if (!project_path_str.empty())
    {
        // Resolve a relative -p against the directory the process was launched
        // from, not against the cwd of the moment: Main.cpp already chdir'd into
        // the project directory before systems come up (see LaunchWorkingDirectory).
        std::filesystem::path parsed(project_path_str);
        if (parsed.is_relative() && !kLaunchWorkingDirectory.empty())
        {
            parsed = kLaunchWorkingDirectory / parsed;
        }

        std::error_code canon_ec;
        const std::filesystem::path canon = std::filesystem::weakly_canonical(parsed, canon_ec);
        project_path = (canon_ec || canon.empty()) ? parsed.lexically_normal() : canon;
    }
    if (!project_path.empty())
    {
        if (std::filesystem::is_directory(project_path))
        {
            working_dir = project_path;
        }
        else
        {
            working_dir = project_path.parent_path();
        }

        try
        {
            std::filesystem::current_path(working_dir);
            LOG_INFO(ZCommandSystem, "Working directory set to: {}", working_dir.generic_string());
        }
        catch (const std::filesystem::filesystem_error& e)
        {
            LOG_ERROR(ZCommandSystem,
                      "Failed to set working directory to {}: {}",
                      working_dir.generic_string(),
                      Encoding::GetFilesystemErrorMessage(e));
        }
    }

    LOG_INFO(ZCommandSystem, "Log level: {}", log_level);
    return true;
}

void CommandSystem::Shutdown()
{
    parser.reset();
    pending_registrations.clear();
#ifdef _WIN32
    if (wargv)
    {
        LocalFree(wargv);
        wargv = nullptr;
    }
#endif
}

Option* CommandSystem::RegisterOption(const std::string& option_names,
                                      const std::string& default_value,
                                      const std::string& description)
{
    if (parser)
    {
        // 如果解析器已创建，直接注册
        Option* opt = parser->AddOption(option_names, description);
        if (opt && !default_value.empty())
        {
            opt->DefaultStr(default_value);
        }
        return opt;
    }
    else
    {
        // 延迟注册
        PendingRegistration reg;
        reg.type = PendingRegistration::Type::Option;
        reg.names = option_names;
        reg.default_value = default_value;
        reg.description = description;
        pending_registrations.push_back(reg);
        return nullptr;  // 延迟注册时返回nullptr，解析后会创建
    }
}

Option* CommandSystem::RegisterFlag(const std::string& flag_names, const std::string& description)
{
    if (parser)
    {
        // 如果解析器已创建，直接注册
        return parser->AddFlag(flag_names, description);
    }
    else
    {
        // 延迟注册
        PendingRegistration reg;
        reg.type = PendingRegistration::Type::Flag;
        reg.names = flag_names;
        reg.description = description;
        pending_registrations.push_back(reg);
        return nullptr;  // 延迟注册时返回nullptr，解析后会创建
    }
}

void CommandSystem::RegisterInitCallback(std::function<void(CommandParser*)> callback)
{
    if (parser)
    {
        // 如果 CommandParser 已经创建，立即执行回调
        callback(parser.get());
    }
    else
    {
        // 否则保存回调，在 Initialize() 中执行
        init_callbacks.push_back(callback);
    }
}

bool CommandSystem::GetFlag(const std::string& flag_name) const
{
    if (!parser)
    {
        return false;
    }

    std::string normalized = NormalizeName(flag_name);

    // 尝试多种格式
    std::vector<std::string> test_names = {normalized, "--" + normalized, "-" + normalized};

    for (const auto& name : test_names)
    {
        const Option* opt = parser->GetOptionNoThrow(name);
        if (opt && opt->is_present())
        {
            return true;
        }
    }

    return false;
}

std::optional<std::string> CommandSystem::GetOption(const std::string& option_name) const
{
    if (!parser)
    {
        return std::nullopt;
    }

    std::string normalized = NormalizeName(option_name);

    // 尝试多种格式
    std::vector<std::string> test_names = {normalized, "--" + normalized, "-" + normalized};

    for (const auto& name : test_names)
    {
        const Option* opt = parser->GetOptionNoThrow(name);
        if (opt && opt->count() > 0)
        {
            // 获取选项的结果（字符串形式）
            const auto& results = opt->results();
            if (!results.empty())
            {
                return results[0];
            }
        }
    }

    return std::nullopt;
}

Option* CommandSystem::GetOptionPtr(const std::string& option_name)
{
    if (!parser)
    {
        return nullptr;
    }

    std::string normalized = NormalizeName(option_name);
    std::vector<std::string> test_names = {normalized, "--" + normalized, "-" + normalized};

    for (const auto& name : test_names)
    {
        Option* opt = parser->GetOptionNoThrow(name);
        if (opt)
        {
            return opt;
        }
    }

    return nullptr;
}

const Option* CommandSystem::GetOptionPtr(const std::string& option_name) const
{
    if (!parser)
    {
        return nullptr;
    }

    std::string normalized = NormalizeName(option_name);
    std::vector<std::string> test_names = {normalized, "--" + normalized, "-" + normalized};

    for (const auto& name : test_names)
    {
        const Option* opt = parser->GetOptionNoThrow(name);
        if (opt)
        {
            return opt;
        }
    }

    return nullptr;
}

std::string CommandSystem::NormalizeName(const std::string& name) const
{
    std::string result = name;
    // 移除前缀 "-" 或 "--"
    while (!result.empty() && result[0] == '-')
    {
        result.erase(0, 1);
    }
    return result;
}