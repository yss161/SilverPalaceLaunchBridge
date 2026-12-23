#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <UIAutomation.h>
#include <wrl/client.h>
#include <dbghelp.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <mutex>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <vector>

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using Microsoft::WRL::ComPtr;

namespace {

constexpr wchar_t ProductName[] = L"SilverPalaceLaunchBridge";
constexpr wchar_t BridgeVersion[] = L"1.1.0";
constexpr wchar_t ConfigFileName[] = L"SilverPalaceLaunchBridge.ini";
constexpr wchar_t LogDirectoryName[] = L"SilverPalaceLaunchBridge-log";
constexpr wchar_t LogFileName[] = L"SilverPalaceLaunchBridge.log";
constexpr int LogRetentionDays = 7;
constexpr int LogRetentionIntervalSeconds = 3600;

std::wstring QuoteArgument(const std::wstring& value);

class BridgeError : public std::runtime_error {
public:
    BridgeError(int code, const std::string& message) : std::runtime_error(message), code_(code) {}
    int code() const { return code_; }
private:
    int code_;
};

std::wstring Trim(std::wstring value) {
    const auto notSpace = [](wchar_t ch) { return !iswspace(ch); };
    value.erase(value.begin(), std::find_if(value.begin(), value.end(), notSpace));
    value.erase(std::find_if(value.rbegin(), value.rend(), notSpace).base(), value.end());
    return value;
}

std::wstring Widen(const std::string& value) {
    if (value.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0);
    if (size <= 0) return {};
    std::wstring result(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), result.data(), size);
    return result;
}

std::string Utf8(const std::wstring& value) {
    if (value.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (size <= 0) return {};
    std::string result(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), result.data(), size, nullptr, nullptr);
    return result;
}

std::wstring ToLower(std::wstring value) {
    for (auto& ch : value) ch = static_cast<wchar_t>(towlower(ch));
    return value;
}

std::wstring Win32Message(DWORD code = GetLastError()) {
    wchar_t* buffer = nullptr;
    const DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS;
    const DWORD length = FormatMessageW(flags, nullptr, code, 0, reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);
    std::wstring message = length && buffer ? std::wstring(buffer, length) : L"Win32 error " + std::to_wstring(code);
    if (buffer) LocalFree(buffer);
    return Trim(message);
}

fs::path ExecutablePath() {
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0) throw BridgeError(3, "Unable to resolve the bridge executable path: " + Utf8(Win32Message()));
        if (length < buffer.size() - 1) { buffer.resize(length); return fs::path(buffer); }
        buffer.resize(buffer.size() * 2);
    }
}

fs::path ExecutableDirectory() { return ExecutablePath().parent_path(); }

fs::path Canonical(const fs::path& path) {
    std::error_code ec;
    auto result = fs::weakly_canonical(path, ec);
    if (ec) result = fs::absolute(path, ec);
    return result.lexically_normal();
}

bool PathExists(const fs::path& path) {
    std::error_code ec;
    return fs::exists(path, ec);
}

bool FileExistsNonEmpty(const fs::path& path) {
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) return false;
    const auto size = fs::file_size(path, ec);
    return !ec && size > 0;
}

bool IsPathInside(const fs::path& root, const fs::path& path) {
    const auto canonicalRoot = Canonical(root);
    const auto canonicalPath = Canonical(path);
    const auto relative = canonicalPath.lexically_relative(canonicalRoot);
    if (relative.empty()) return false;
    const auto first = relative.begin();
    return first != relative.end() && *first != L"..";
}

std::wstring JoinW(const std::vector<std::wstring>& values, const wchar_t* separator = L" | ") {
    std::wstring result;
    for (size_t i = 0; i < values.size(); ++i) {
        if (i) result += separator;
        result += values[i];
    }
    return result;
}

std::wstring StackTrace() {
    void* frames[32]{};
    const USHORT count = CaptureStackBackTrace(0, static_cast<DWORD>(std::size(frames)), frames, nullptr);
    static std::once_flag symbolOnce;
    static bool symbolsReady = false;
    std::call_once(symbolOnce, [] {
        SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
        symbolsReady = SymInitialize(GetCurrentProcess(), nullptr, TRUE) != FALSE;
    });
    std::wstring result;
    for (USHORT i = 0; i < count; ++i) {
        std::wstring line;
        if (symbolsReady) {
            alignas(SYMBOL_INFO) unsigned char storage[sizeof(SYMBOL_INFO) + 256]{};
            auto* symbol = reinterpret_cast<SYMBOL_INFO*>(storage);
            symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
            symbol->MaxNameLen = 255;
            DWORD64 displacement = 0;
            if (SymFromAddr(GetCurrentProcess(), reinterpret_cast<DWORD64>(frames[i]), &displacement, symbol)) {
                line = L" at " + Widen(symbol->Name) + L"+0x" + [&] {
                    std::wostringstream hex; hex << std::hex << displacement; return hex.str();
                }();
            }
        }
        if (line.empty()) {
            std::wostringstream hex;
            hex << L" at 0x" << std::hex << reinterpret_cast<uintptr_t>(frames[i]);
            line = hex.str();
        }
        result += L"\n" + line;
    }
    if (result.empty()) result = L"\n at native stack unavailable";
    return result;
}

std::wstring MakeRunId() {
    LARGE_INTEGER counter{};
    QueryPerformanceCounter(&counter);
    uint64_t value = static_cast<uint64_t>(GetTickCount64());
    value ^= static_cast<uint64_t>(counter.QuadPart) << 17;
    value ^= static_cast<uint64_t>(GetCurrentProcessId()) << 40;
    wchar_t buffer[32]{};
    std::swprintf(buffer, std::size(buffer), L"%012llx", static_cast<unsigned long long>(value & 0xFFFFFFFFFFFFULL));
    return buffer;
}

std::wstring WindowsVersionString() {
    using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
    OSVERSIONINFOW info{};
    info.dwOSVersionInfoSize = sizeof(info);
    bool ok = false;
    if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll")) {
        const auto fn = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion"));
        if (fn && fn(&info) == 0) ok = true;
    }
    if (!ok) {
        info.dwOSVersionInfoSize = sizeof(info);
        ok = GetVersionExW(&info) != FALSE;
    }
    if (!ok) return L"unknown";
    return L"Windows " + std::to_wstring(info.dwMajorVersion) + L"." + std::to_wstring(info.dwMinorVersion) +
        L"." + std::to_wstring(info.dwBuildNumber);
}

std::wstring ArchitectureString() {
    SYSTEM_INFO info{};
    GetNativeSystemInfo(&info);
    switch (info.wProcessorArchitecture) {
    case PROCESSOR_ARCHITECTURE_AMD64: return L"x64";
    case PROCESSOR_ARCHITECTURE_ARM64: return L"arm64";
    case PROCESSOR_ARCHITECTURE_INTEL: return L"x86";
    default: return L"unknown";
    }
}

bool IsProcessElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION elevation{};
    DWORD size = sizeof(elevation);
    const BOOL ok = GetTokenInformation(token, TokenElevation, &elevation, size, &size);
    CloseHandle(token);
    return ok && elevation.TokenIsElevated != 0;
}

class Logger {
public:
    Logger() : runId_(MakeRunId()), pid_(GetCurrentProcessId()), lastRetention_(std::time(nullptr)) {
        const auto exeDir = ExecutableDirectory();
        directory_ = exeDir / LogDirectoryName;
        path_ = directory_ / LogFileName;
        std::error_code ec;
        fs::create_directories(directory_, ec);
        if (ec) throw BridgeError(21, std::string("Unable to create log directory: ") + Utf8(directory_.wstring()) + " (" + Utf8(Widen(ec.message())) + ")");
        ApplyRetention();
        std::ofstream probe(path_, std::ios::app);
        if (!probe) throw BridgeError(21, "Unable to open log file: " + Utf8(path_.wstring()));
    }

    const fs::path& path() const { return path_; }
    const std::wstring& runId() const { return runId_; }
    void Info(const std::wstring& event, const std::wstring& fields = {}) { Write(L"INFO", event, fields); }
    void Debug(const std::wstring& event, const std::wstring& fields = {}) { Write(L"DEBUG", event, fields); }
    void Error(const std::wstring& event, const std::wstring& fields = {}) { Write(L"ERROR", event, fields); }

private:
    static std::string TimestampPrefix() {
        SYSTEMTIME now{};
        GetLocalTime(&now);
        TIME_ZONE_INFORMATION zone{};
        const DWORD zoneId = GetTimeZoneInformation(&zone);
        LONG bias = zone.Bias;
        if (zoneId == TIME_ZONE_ID_DAYLIGHT) bias += zone.DaylightBias;
        else bias += zone.StandardBias;
        const LONG offsetMinutes = -bias;
        const wchar_t sign = offsetMinutes >= 0 ? L'+' : L'-';
        const LONG absoluteMinutes = offsetMinutes >= 0 ? offsetMinutes : -offsetMinutes;
        char buffer[48]{};
        std::snprintf(buffer, sizeof(buffer), "[%04u-%02u-%02uT%02u:%02u:%02u%c%02ld:%02ld]",
            now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond,
            sign, static_cast<long>(absoluteMinutes / 60), static_cast<long>(absoluteMinutes % 60));
        return buffer;
    }

    static std::optional<std::time_t> ParseTimestamp(const std::string& line) {
        int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
        if (std::sscanf(line.c_str(), "[%4d-%2d-%2dT%2d:%2d:%2d", &year, &month, &day, &hour, &minute, &second) != 6) return std::nullopt;
        std::tm value{};
        value.tm_year = year - 1900;
        value.tm_mon = month - 1;
        value.tm_mday = day;
        value.tm_hour = hour;
        value.tm_min = minute;
        value.tm_sec = second;
        value.tm_isdst = -1;
        const std::time_t timestamp = std::mktime(&value);
        if (timestamp == static_cast<std::time_t>(-1)) return std::nullopt;
        return timestamp;
    }

    void ApplyRetention() {
        std::ifstream input(path_, std::ios::binary);
        if (!input) return;
        std::vector<std::string> kept;
        const auto now = std::time(nullptr);
        std::string line;
        while (std::getline(input, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const auto timestamp = ParseTimestamp(line);
            if (timestamp && now - *timestamp > static_cast<std::time_t>(LogRetentionDays) * 86400) continue;
            kept.push_back(line);
        }
        input.close();
        std::ofstream output(path_, std::ios::binary | std::ios::trunc);
        if (!output) return;
        for (const auto& item : kept) output << item << '\n';
    }

    void Write(const std::wstring& level, const std::wstring& event, const std::wstring& fields) {
        const auto now = std::time(nullptr);
        if (lastRetention_ != 0 && now - lastRetention_ >= LogRetentionIntervalSeconds) {
            ApplyRetention();
            lastRetention_ = now;
        }
        std::ofstream output(path_, std::ios::binary | std::ios::app);
        if (!output) throw BridgeError(21, "Unable to write log file: " + Utf8(path_.wstring()));
        const std::wstring prefix = Widen(TimestampPrefix()) + L" [run=" + runId_ + L" pid=" + std::to_wstring(pid_) + L"] [" + level + L"] " + event;
        std::string line = Utf8(prefix);
        if (!fields.empty()) line += " " + Utf8(fields);
        output << line << '\n';
        if (!output) throw BridgeError(21, "Unable to write log file: " + Utf8(path_.wstring()));
    }

    fs::path directory_;
    fs::path path_;
    std::wstring runId_;
    DWORD pid_ = 0;
    std::time_t lastRetention_ = 0;
};

struct Options {
    bool noDialog = false;
    bool validate = false;
    bool help = false;
    bool noElevate = false;
    bool selfTest = false;
    bool steamCommandTailIgnored = false;
    DWORD elevationParentPid = 0;
    fs::path installRoot;
    fs::path configPath;
    std::vector<std::wstring> ignoredArguments;
};

bool IsSensitiveArgument(const std::wstring& value) {
    const auto lower = ToLower(value);
    static const wchar_t* words[] = {L"token", L"secret", L"password", L"passwd", L"session", L"auth", L"ticket", L"cookie", L"apikey", L"api-key", L"access-key", L"key="};
    for (const auto* word : words) if (lower.find(word) != std::wstring::npos) return true;
    return false;
}

std::wstring FormatIgnoredArguments(const Options& options) {
    std::vector<std::wstring> formatted;
    bool redactNext = false;
    for (const auto& arg : options.ignoredArguments) {
        if (redactNext) { formatted.push_back(L"<redacted>"); redactNext = false; continue; }
        const auto equals = arg.find(L'=');
        if (equals != std::wstring::npos && IsSensitiveArgument(arg.substr(0, equals))) {
            formatted.push_back(arg.substr(0, equals + 1) + L"<redacted>");
            continue;
        }
        if (!arg.empty() && arg[0] == L'-' && IsSensitiveArgument(arg)) {
            formatted.push_back(arg);
            redactNext = true;
            continue;
        }
        formatted.push_back(arg);
    }
    return JoinW(formatted);
}

bool LooksLikeExecutableArgument(const std::wstring& value) {
    const auto lower = ToLower(value);
    return lower.size() >= 4 && lower.ends_with(L".exe");
}

Options ParseOptions() {
    Options options;
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) throw BridgeError(2, "Unable to parse command line: " + Utf8(Win32Message()));
    auto addIgnored = [&](const std::wstring& value) { options.ignoredArguments.push_back(value); };
    for (int i = 1; i < argc; ++i) {
        const std::wstring arg = argv[i];
        if (arg == L"--") {
            options.steamCommandTailIgnored = true;
            for (int j = i + 1; j < argc; ++j) addIgnored(argv[j]);
            break;
        }
        if (arg == L"--no-dialog") { options.noDialog = true; continue; }
        if (arg == L"--validate") { options.validate = true; continue; }
        if (arg == L"--no-elevate") { options.noElevate = true; continue; }
        if (arg == L"--self-test") { options.selfTest = true; continue; }
        if (arg == L"--help" || arg == L"-h" || arg == L"/?") { options.help = true; continue; }
        if (arg == L"--elevation-parent") {
            if (i + 1 >= argc) { LocalFree(argv); throw BridgeError(2, "Missing value for --elevation-parent"); }
            wchar_t* end = nullptr;
            const unsigned long value = wcstoul(argv[++i], &end, 10);
            if (end && *end == L'\0') options.elevationParentPid = static_cast<DWORD>(value);
            continue;
        }
        if (arg.starts_with(L"--elevation-parent=")) {
            const std::wstring value = arg.substr(std::wstring(L"--elevation-parent=").size());
            wchar_t* end = nullptr;
            const unsigned long parsed = wcstoul(value.c_str(), &end, 10);
            if (end && *end == L'\0') options.elevationParentPid = static_cast<DWORD>(parsed);
            continue;
        }
        if (arg == L"--install-root" || arg == L"--config") {
            if (i + 1 >= argc) { LocalFree(argv); throw BridgeError(2, "Missing value for " + Utf8(arg)); }
            const std::wstring value = argv[++i];
            if (arg == L"--install-root") options.installRoot = fs::path(value);
            else options.configPath = fs::path(value);
            continue;
        }
        if (arg.starts_with(L"--install-root=")) { options.installRoot = fs::path(arg.substr(std::wstring(L"--install-root=").size())); continue; }
        if (arg.starts_with(L"--config=")) { options.configPath = fs::path(arg.substr(std::wstring(L"--config=").size())); continue; }
        if (!arg.empty() && arg[0] == L'-') {
            addIgnored(arg);
            if (i + 1 < argc) {
                const std::wstring next = argv[i + 1];
                if (!next.empty() && next[0] != L'-') {
                    if (!LooksLikeExecutableArgument(next)) {
                        addIgnored(next);
                        ++i;
                    }
                }
            }
            continue;
        }
        if (LooksLikeExecutableArgument(arg) || PathExists(fs::path(arg))) {
            options.steamCommandTailIgnored = true;
            for (int j = i; j < argc; ++j) addIgnored(argv[j]);
            break;
        }
        addIgnored(arg);
    }
    LocalFree(argv);
    return options;
}

std::wstring IniString(const fs::path& file, const wchar_t* section, const wchar_t* key, const std::wstring& defaultValue) {
    std::wstring buffer(32768, L'\0');
    const DWORD copied = GetPrivateProfileStringW(section, key, defaultValue.c_str(), buffer.data(), static_cast<DWORD>(buffer.size()), file.c_str());
    if (copied >= buffer.size() - 1) throw BridgeError(2, "Configuration value is too long: " + Utf8(section) + "/" + Utf8(key));
    buffer.resize(copied);
    return Trim(buffer);
}

std::vector<std::wstring> SplitList(const std::wstring& value) {
    std::vector<std::wstring> result;
    size_t start = 0;
    while (start <= value.size()) {
        const auto end = value.find(L';', start);
        const auto item = Trim(value.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start));
        if (!item.empty()) result.push_back(item);
        if (end == std::wstring::npos) break;
        start = end + 1;
    }
    return result;
}

bool ParseBoolValue(const std::wstring& value, const wchar_t* name) {
    const auto lower = ToLower(Trim(value));
    if (lower == L"1" || lower == L"true" || lower == L"yes" || lower == L"on") return true;
    if (lower == L"0" || lower == L"false" || lower == L"no" || lower == L"off") return false;
    throw BridgeError(2, "Configuration value for " + Utf8(name) + " must be 0/1/true/false");
}

int ParseIntValue(const std::wstring& value, const wchar_t* name, int minValue, int maxValue) {
    const auto trimmed = Trim(value);
    wchar_t* end = nullptr;
    errno = 0;
    const long parsed = wcstol(trimmed.c_str(), &end, 10);
    if (errno != 0 || end == trimmed.c_str() || *end != L'\0' || parsed < minValue || parsed > maxValue)
        throw BridgeError(2, "Configuration value for " + Utf8(name) + " is out of range (" + std::to_string(minValue) + ".." + std::to_string(maxValue) + ")");
    return static_cast<int>(parsed);
}

double ParseRatioValue(const std::wstring& value, const wchar_t* name) {
    const auto trimmed = Trim(value);
    wchar_t* end = nullptr;
    errno = 0;
    const double parsed = wcstod(trimmed.c_str(), &end);
    if (errno != 0 || end == trimmed.c_str() || *end != L'\0' || !std::isfinite(parsed) || parsed < 0.05 || parsed > 0.95)
        throw BridgeError(2, "Configuration value for " + Utf8(name) + " is out of range (0.05..0.95)");
    return parsed;
}

struct Configuration {
    fs::path file;
    fs::path installRoot;
    std::wstring launcherPath;
    std::wstring launcherArguments;
    std::vector<std::wstring> gameCandidates{L"Silver Palace\\SilverPalace\\Binaries\\Win64\\SilverPalaceClient-Win64-Shipping.exe"};
    std::wstring launcherFileName = L"SilverPalaceLauncherCN.exe";
    std::wstring gameProcessName = L"SilverPalaceClient-Win64-Shipping.exe";
    std::wstring monitorProcessName = L"SilverPalaceMonitorCN.exe";
    int searchDepth = 8;
    std::vector<std::wstring> excludedDirectories{L"Backup", L"Backups", L"Download", L"Downloads", L"Temp", L"Tmp", L"Cache", L"Caches", L"Patch", L"BinPatch", L"$RECYCLE.BIN", L"System Volume Information"};
    std::wstring windowClassName = L"Qt693QWindowOwnDCIcon";
    std::wstring windowTitle = L"白银之城";
    std::wstring statusButtonClassName = L"GameStatusButton";
    std::vector<std::wstring> readyTexts{L"开始游戏"};
    std::vector<std::wstring> updateKeywords{L"更新", L"下载", L"暂停", L"继续", L"修复", L"解压", L"安装", L"%"};
    std::vector<std::wstring> loginKeywords{L"请登录", L"扫码登录", L"账号登录", L"密码登录", L"登录已失效", L"登录过期", L"重新登录"};
    double fallbackClickX = 0.86;
    double fallbackClickY = 0.80;
    int fallbackOnUiUnavailableSeconds = 0;
    bool startHidden = true;
    bool suppressWindow = true;
    bool closeAfterGame = true;
    std::wstring closeMode = L"immediate";
    bool forceTerminateAfterTimeout = true;
    int gracefulCloseSeconds = 3;
    int windowTimeoutSeconds = 45;
    int readyTimeoutSeconds = 120;
    int gameStartupTimeoutSeconds = 60;
    int exitDebounceSeconds = 3;
    int pollMilliseconds = 250;
    int triggerDelayMilliseconds = 300;
    int clickRetryCount = 1;
    int clickWaitSeconds = 8;
    int updateConfirmMilliseconds = 2500;

    std::wstring Describe() const {
        auto flag = [](bool value) { return value ? L"1" : L"0"; };
        std::wostringstream out;
        out << L"installRoot=" << (installRoot.empty() ? L"<auto>" : installRoot.wstring())
            << L" launcherPath=" << (launcherPath.empty() ? L"<auto>" : launcherPath)
            << L" launcherArguments=" << (launcherArguments.empty() ? L"<empty>" : launcherArguments)
            << L" gameCandidates=" << JoinW(gameCandidates, L",")
            << L" launcherFileName=" << launcherFileName
            << L" gameProcessName=" << gameProcessName
            << L" monitorProcessName=" << monitorProcessName
            << L" searchDepth=" << searchDepth
            << L" excludedDirectories=" << JoinW(excludedDirectories, L",")
            << L" windowClassName=" << windowClassName
            << L" windowTitle=" << windowTitle
            << L" statusButtonClassName=" << statusButtonClassName
            << L" readyTexts=" << JoinW(readyTexts, L",")
            << L" updateKeywords=" << JoinW(updateKeywords, L",")
            << L" loginKeywords=" << JoinW(loginKeywords, L",")
            << L" fallbackClick=" << fallbackClickX << L"," << fallbackClickY
            << L" fallbackOnUiUnavailableSeconds=" << fallbackOnUiUnavailableSeconds
            << L" startHidden=" << flag(startHidden)
            << L" suppressWindow=" << flag(suppressWindow)
            << L" closeAfterGame=" << flag(closeAfterGame)
            << L" closeMode=" << closeMode
            << L" forceTerminateAfterTimeout=" << flag(forceTerminateAfterTimeout)
            << L" gracefulCloseSeconds=" << gracefulCloseSeconds
            << L" windowTimeoutSeconds=" << windowTimeoutSeconds
            << L" readyTimeoutSeconds=" << readyTimeoutSeconds
            << L" gameStartupTimeoutSeconds=" << gameStartupTimeoutSeconds
            << L" exitDebounceSeconds=" << exitDebounceSeconds
            << L" pollMilliseconds=" << pollMilliseconds
            << L" triggerDelayMilliseconds=" << triggerDelayMilliseconds
            << L" clickRetryCount=" << clickRetryCount
            << L" clickWaitSeconds=" << clickWaitSeconds
            << L" updateConfirmMilliseconds=" << updateConfirmMilliseconds;
        return out.str();
    }

    static Configuration Load(const Options& options) {
        Configuration config;
        fs::path file = options.configPath;
        if (!file.empty()) {
            if (file.is_relative()) file = ExecutableDirectory() / file;
            if (!PathExists(file)) throw BridgeError(2, "Configuration file was not found: " + Utf8(file.wstring()));
        } else {
            const auto candidate = ExecutableDirectory() / ConfigFileName;
            if (PathExists(candidate)) file = candidate;
        }
        if (file.empty()) return config;
        config.file = Canonical(file);
        const auto& f = config.file;

        auto getString = [&](const wchar_t* section, const wchar_t* key, const std::wstring& fallback) {
            return IniString(f, section, key, fallback);
        };
        auto getList = [&](const wchar_t* section, const wchar_t* key, const std::vector<std::wstring>& fallback) {
            const auto value = IniString(f, section, key, L"");
            if (value.empty()) return fallback;
            auto list = SplitList(value);
            return list.empty() ? fallback : list;
        };
        auto getInt = [&](const wchar_t* section, const wchar_t* key, int fallback, int minValue, int maxValue) {
            const auto value = IniString(f, section, key, L"");
            if (value.empty()) return fallback;
            std::wstring fullName = std::wstring(section) + L"." + key;
            return ParseIntValue(value, fullName.c_str(), minValue, maxValue);
        };
        auto getBool = [&](const wchar_t* section, const wchar_t* key, bool fallback) {
            const auto value = IniString(f, section, key, L"");
            if (value.empty()) return fallback;
            std::wstring fullName = std::wstring(section) + L"." + key;
            return ParseBoolValue(value, fullName.c_str());
        };

        const auto installRoot = getString(L"Paths", L"InstallRoot", L"");
        if (!installRoot.empty()) {
            fs::path root(installRoot);
            if (root.is_relative()) root = f.parent_path() / root;
            config.installRoot = root;
        }
        config.launcherPath = getString(L"Paths", L"LauncherPath", L"");
        config.launcherArguments = getString(L"Paths", L"LauncherArguments", L"");
        config.gameCandidates = getList(L"Paths", L"GameCandidates", config.gameCandidates);
        config.launcherFileName = getString(L"Paths", L"LauncherFileName", config.launcherFileName);
        config.gameProcessName = getString(L"Paths", L"GameProcessName", config.gameProcessName);
        config.monitorProcessName = getString(L"Paths", L"MonitorProcessName", config.monitorProcessName);
        if (config.launcherFileName.empty() || config.gameProcessName.empty())
            throw BridgeError(2, "Configuration file names must not be empty");

        config.searchDepth = getInt(L"Discovery", L"SearchDepth", config.searchDepth, 1, 32);
        config.excludedDirectories = getList(L"Discovery", L"ExcludedDirectories", config.excludedDirectories);

        config.windowClassName = getString(L"Launcher", L"WindowClassName", config.windowClassName);
        config.windowTitle = getString(L"Launcher", L"WindowTitle", config.windowTitle);
        config.statusButtonClassName = getString(L"Launcher", L"StatusButtonClassName", config.statusButtonClassName);
        config.readyTexts = getList(L"Launcher", L"ReadyButtonTexts", config.readyTexts);
        config.updateKeywords = getList(L"Launcher", L"UpdateKeywords", config.updateKeywords);
        config.loginKeywords = getList(L"Launcher", L"LoginKeywords", config.loginKeywords);
        const auto ratioX = getString(L"Launcher", L"FallbackClickXRatio", L"");
        if (!ratioX.empty()) config.fallbackClickX = ParseRatioValue(ratioX, L"Launcher.FallbackClickXRatio");
        const auto ratioY = getString(L"Launcher", L"FallbackClickYRatio", L"");
        if (!ratioY.empty()) config.fallbackClickY = ParseRatioValue(ratioY, L"Launcher.FallbackClickYRatio");
        config.fallbackOnUiUnavailableSeconds = getInt(L"Launcher", L"FallbackOnUiUnavailableSeconds", config.fallbackOnUiUnavailableSeconds, 0, 300);

        config.startHidden = getBool(L"Behavior", L"StartHidden", config.startHidden);
        config.suppressWindow = getBool(L"Behavior", L"SuppressWindow", config.suppressWindow);
        config.closeAfterGame = getBool(L"Behavior", L"CloseAfterGame", config.closeAfterGame);
        const auto closeMode = ToLower(getString(L"Behavior", L"CloseMode", config.closeMode));
        if (closeMode != L"immediate" && closeMode != L"graceful")
            throw BridgeError(2, "Configuration value for Behavior.CloseMode must be immediate or graceful");
        config.closeMode = closeMode;
        config.forceTerminateAfterTimeout = getBool(L"Behavior", L"ForceTerminateAfterTimeout", config.forceTerminateAfterTimeout);
        config.gracefulCloseSeconds = getInt(L"Behavior", L"GracefulCloseSeconds", config.gracefulCloseSeconds, 1, 60);

        config.windowTimeoutSeconds = getInt(L"Timing", L"WindowTimeoutSeconds", config.windowTimeoutSeconds, 5, 300);
        config.readyTimeoutSeconds = getInt(L"Timing", L"ReadyTimeoutSeconds", config.readyTimeoutSeconds, 5, 3600);
        config.gameStartupTimeoutSeconds = getInt(L"Timing", L"GameStartupTimeoutSeconds", config.gameStartupTimeoutSeconds, 5, 600);
        config.exitDebounceSeconds = getInt(L"Timing", L"ExitDebounceSeconds", config.exitDebounceSeconds, 0, 60);
        config.pollMilliseconds = getInt(L"Timing", L"PollMilliseconds", config.pollMilliseconds, 50, 5000);
        config.triggerDelayMilliseconds = getInt(L"Timing", L"TriggerDelayMilliseconds", config.triggerDelayMilliseconds, 0, 10000);
        config.clickRetryCount = getInt(L"Timing", L"ClickRetryCount", config.clickRetryCount, 1, 10);
        config.clickWaitSeconds = getInt(L"Timing", L"ClickWaitSeconds", config.clickWaitSeconds, 1, 60);
        config.updateConfirmMilliseconds = getInt(L"Timing", L"UpdateConfirmMilliseconds", config.updateConfirmMilliseconds, 0, 60000);
        return config;
    }
};

uint64_t QueryProcessCreationTime(HANDLE process) {
    if (!process) return 0;
    FILETIME creation{}, exit{}, kernel{}, user{};
    if (!GetProcessTimes(process, &creation, &exit, &kernel, &user)) return 0;
    ULARGE_INTEGER value{};
    value.LowPart = creation.dwLowDateTime;
    value.HighPart = creation.dwHighDateTime;
    return value.QuadPart;
}

struct ProcessHandle {
    HANDLE process = nullptr;
    DWORD pid = 0;
    uint64_t creationTime = 0;
    ProcessHandle() = default;
    ProcessHandle(HANDLE handle, DWORD id) : process(handle), pid(id), creationTime(QueryProcessCreationTime(handle)) {}
    ProcessHandle(const ProcessHandle&) = delete;
    ProcessHandle& operator=(const ProcessHandle&) = delete;
    ProcessHandle(ProcessHandle&& other) noexcept : process(other.process), pid(other.pid), creationTime(other.creationTime) { other.process = nullptr; other.pid = 0; other.creationTime = 0; }
    ProcessHandle& operator=(ProcessHandle&& other) noexcept {
        if (this != &other) {
            if (process) CloseHandle(process);
            process = other.process;
            pid = other.pid;
            creationTime = other.creationTime;
            other.process = nullptr;
            other.pid = 0;
            other.creationTime = 0;
        }
        return *this;
    }
    ~ProcessHandle() { if (process) CloseHandle(process); }
};

bool ProcessMatchesIdentity(const ProcessHandle& process, const fs::path& expectedPath) {
    if (!process.process) return false;
    std::wstring buffer(32768, L'\0');
    DWORD size = static_cast<DWORD>(buffer.size());
    if (!QueryFullProcessImageNameW(process.process, 0, buffer.data(), &size)) return false;
    buffer.resize(size);
    if (_wcsicmp(Canonical(fs::path(buffer)).c_str(), Canonical(expectedPath).c_str()) != 0) return false;
    return process.creationTime != 0 && QueryProcessCreationTime(process.process) == process.creationTime;
}

std::optional<fs::path> ProcessPath(DWORD pid) {
    ProcessHandle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid), pid);
    if (!process.process) return std::nullopt;
    std::wstring buffer(1024, L'\0');
    for (;;) {
        DWORD size = static_cast<DWORD>(buffer.size());
        if (QueryFullProcessImageNameW(process.process, 0, buffer.data(), &size)) {
            buffer.resize(size);
            return fs::path(buffer);
        }
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) return std::nullopt;
        buffer.resize(buffer.size() * 2);
    }
}

std::vector<DWORD> MatchingProcesses(const std::wstring& processName, const fs::path& expectedPath) {
    std::vector<DWORD> result;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return result;
    const auto expectedCanonical = Canonical(expectedPath);
    PROCESSENTRY32W entry{sizeof(entry)};
    if (Process32FirstW(snapshot, &entry)) do {
        if (_wcsicmp(entry.szExeFile, processName.c_str()) != 0) continue;
        const auto path = ProcessPath(entry.th32ProcessID);
        if (path && _wcsicmp(Canonical(*path).c_str(), expectedCanonical.c_str()) == 0)
            result.push_back(entry.th32ProcessID);
    } while (Process32NextW(snapshot, &entry));
    CloseHandle(snapshot);
    return result;
}

std::wstring QuoteArgument(const std::wstring& value) {
    if (value.find_first_of(L" \t\"") == std::wstring::npos) return value;
    std::wstring result = L"\"";
    size_t slashes = 0;
    for (const wchar_t ch : value) {
        if (ch == L'\\') { ++slashes; continue; }
        if (ch == L'\"') { result.append(slashes * 2 + 1, L'\\'); result += ch; slashes = 0; continue; }
        result.append(slashes, L'\\'); slashes = 0; result += ch;
    }
    result.append(slashes * 2, L'\\');
    return result + L"\"";
}

ProcessHandle StartProcess(const fs::path& executable, const std::wstring& arguments, const fs::path& workingDirectory, bool startHidden) {
    std::wstring command = QuoteArgument(executable.wstring()) + (arguments.empty() ? L"" : L" " + arguments);
    STARTUPINFOW startup{sizeof(startup)};
    if (startHidden) {
        startup.dwFlags |= STARTF_USESHOWWINDOW;
        startup.wShowWindow = SW_HIDE;
    }
    PROCESS_INFORMATION info{};
    if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, workingDirectory.c_str(), &startup, &info))
        throw BridgeError(7, "CreateProcessW failed for the official launcher: " + Utf8(Win32Message()));
    CloseHandle(info.hThread);
    return ProcessHandle(info.hProcess, info.dwProcessId);
}

int RunElevatedAndWait(const Options& options) {
    const fs::path executable = ExecutablePath();
    const fs::path directory = executable.parent_path();
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) {
        if (!options.noDialog) MessageBoxW(nullptr, L"无法解析命令行，无法以管理员身份重新启动。", ProductName, MB_OK | MB_ICONERROR);
        return 2;
    }
    std::wstring parameters;
    for (int i = 1; i < argc; ++i) {
        if (!parameters.empty()) parameters += L' ';
        parameters += QuoteArgument(argv[i]);
    }
    LocalFree(argv);
    if (!parameters.empty()) parameters += L' ';
    parameters += L"--elevation-parent=" + std::to_wstring(GetCurrentProcessId());

    SHELLEXECUTEINFOW info{sizeof(info)};
    info.fMask = SEE_MASK_NOCLOSEPROCESS;
    info.lpVerb = L"runas";
    info.lpFile = executable.c_str();
    info.lpParameters = parameters.c_str();
    info.lpDirectory = directory.c_str();
    info.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&info)) {
        const DWORD error = GetLastError();
        if (!options.noDialog) {
            const std::wstring message = error == ERROR_CANCELLED
                ? L"需要管理员权限才能操作官方启动器。已取消提权，桥接器未启动。"
                : L"无法以管理员身份重新启动桥接器：" + Win32Message(error);
            MessageBoxW(nullptr, message.c_str(), ProductName, MB_OK | MB_ICONERROR);
        }
        return 5;
    }
    if (!info.hProcess) return 5;
    WaitForSingleObject(info.hProcess, INFINITE);
    DWORD exitCode = 1;
    GetExitCodeProcess(info.hProcess, &exitCode);
    CloseHandle(info.hProcess);
    return static_cast<int>(exitCode);
}

bool ParseVersionFolder(const std::wstring& name, std::vector<long long>& parts) {
    parts.clear();
    if (name.empty()) return false;
    size_t start = 0;
    while (start <= name.size()) {
        const auto end = name.find(L'.', start);
        const auto piece = name.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start);
        if (piece.empty()) return false;
        for (wchar_t ch : piece) if (!iswdigit(ch)) return false;
        try { parts.push_back(std::stoll(piece)); } catch (...) { return false; }
        if (end == std::wstring::npos) break;
        start = end + 1;
    }
    return !parts.empty();
}

int CompareVersionParts(const std::vector<long long>& a, const std::vector<long long>& b) {
    const size_t count = std::max(a.size(), b.size());
    for (size_t i = 0; i < count; ++i) {
        const long long av = i < a.size() ? a[i] : 0;
        const long long bv = i < b.size() ? b[i] : 0;
        if (av != bv) return av < bv ? -1 : 1;
    }
    return 0;
}

bool VersionFolderGreater(const std::wstring& left, const std::wstring& right) {
    std::vector<long long> a, b;
    const bool aOk = ParseVersionFolder(left, a);
    const bool bOk = ParseVersionFolder(right, b);
    if (aOk && bOk) {
        const int compared = CompareVersionParts(a, b);
        if (compared != 0) return compared > 0;
        return _wcsicmp(left.c_str(), right.c_str()) > 0;
    }
    if (aOk != bOk) return aOk;
    return _wcsicmp(left.c_str(), right.c_str()) > 0;
}

bool IsExcludedDirectory(const std::wstring& name, const Configuration& config) {
    for (const auto& excluded : config.excludedDirectories)
        if (_wcsicmp(name.c_str(), excluded.c_str()) == 0) return true;
    return false;
}

std::optional<fs::path> FindLauncher(const fs::path& root, const Configuration& config) {
    if (!config.launcherPath.empty()) {
        fs::path candidate(config.launcherPath);
        if (candidate.is_relative()) candidate = root / candidate;
        candidate = Canonical(candidate);
        if (!IsPathInside(root, candidate) || !FileExistsNonEmpty(candidate))
            throw BridgeError(5, "Configured launcher path is invalid: " + Utf8(candidate.wstring()));
        return candidate;
    }
    struct Candidate { std::wstring folder; fs::path path; std::vector<long long> version; };
    std::vector<Candidate> candidates;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(root, fs::directory_options::skip_permission_denied, ec)) {
        if (ec) break;
        std::error_code typeEc;
        if (!entry.is_directory(typeEc) || typeEc) continue;
        const auto folderName = entry.path().filename().wstring();
        if (IsExcludedDirectory(folderName, config)) continue;
        const auto candidate = entry.path() / config.launcherFileName;
        if (!FileExistsNonEmpty(candidate)) continue;
        Candidate item{folderName, Canonical(candidate), {}};
        if (IsPathInside(root, item.path)) candidates.push_back(std::move(item));
    }
    if (candidates.empty()) return std::nullopt;
    if (candidates.size() == 1) return candidates.front().path;
    for (auto& item : candidates) {
        if (!ParseVersionFolder(item.folder, item.version)) {
            std::vector<std::wstring> paths;
            for (const auto& candidate : candidates) paths.push_back(candidate.path.wstring());
            throw BridgeError(5, "Multiple official launcher candidates found under installation root: " + Utf8(JoinW(paths)));
        }
    }
    size_t best = 0;
    for (size_t i = 1; i < candidates.size(); ++i) {
        if (CompareVersionParts(candidates[i].version, candidates[best].version) > 0) best = i;
    }
    size_t equalBest = 0;
    for (const auto& item : candidates) {
        if (CompareVersionParts(item.version, candidates[best].version) == 0) ++equalBest;
    }
    if (equalBest != 1) {
        std::vector<std::wstring> paths;
        for (const auto& candidate : candidates) paths.push_back(candidate.path.wstring());
        throw BridgeError(5, "Multiple official launcher candidates found under installation root: " + Utf8(JoinW(paths)));
    }
    return candidates[best].path;
}

std::optional<fs::path> FindGameBounded(const fs::path& root, const Configuration& config) {
    struct QueueItem { fs::path path; int depth; };
    std::vector<QueueItem> queue{{root, 0}};
    std::vector<fs::path> matches;
    size_t examined = 0;
    while (!queue.empty() && examined < 4096) {
        QueueItem item = queue.front();
        queue.erase(queue.begin());
        std::error_code ec;
        for (const auto& entry : fs::directory_iterator(item.path, fs::directory_options::skip_permission_denied, ec)) {
            if (ec) break;
            ++examined;
            std::error_code typeEc;
            const auto name = entry.path().filename().wstring();
            if (entry.is_directory(typeEc) && !typeEc) {
                if (item.depth >= config.searchDepth || IsExcludedDirectory(name, config)) continue;
                const auto status = entry.symlink_status(typeEc);
                if (!typeEc && fs::is_symlink(status)) continue;
                queue.push_back({entry.path(), item.depth + 1});
            } else if (_wcsicmp(name.c_str(), config.gameProcessName.c_str()) == 0) {
                if (FileExistsNonEmpty(entry.path())) matches.push_back(Canonical(entry.path()));
            }
        }
    }
    std::sort(matches.begin(), matches.end());
    matches.erase(std::unique(matches.begin(), matches.end()), matches.end());
    std::vector<fs::path> inside;
    for (const auto& match : matches) if (IsPathInside(root, match)) inside.push_back(match);
    if (inside.size() > 1) {
        std::vector<std::wstring> paths;
        for (const auto& match : inside) paths.push_back(match.wstring());
        throw BridgeError(5, "Multiple game executable candidates found under installation root: " + Utf8(JoinW(paths)));
    }
    if (inside.size() == 1) return inside.front();
    return std::nullopt;
}

std::optional<fs::path> FindGame(const fs::path& root, const Configuration& config) {
    for (const auto& candidateValue : config.gameCandidates) {
        fs::path candidate(candidateValue);
        if (candidate.is_relative()) candidate = root / candidate;
        candidate = Canonical(candidate);
        if (IsPathInside(root, candidate) && FileExistsNonEmpty(candidate)) return candidate;
    }
    return FindGameBounded(root, config);
}

bool LooksLikeInstallRoot(const fs::path& root, const Configuration& config) {
    std::optional<fs::path> launcher;
    try { launcher = FindLauncher(root, config); } catch (...) { return false; }
    if (!launcher) return false;
    if (config.launcherPath.empty() && !config.gameCandidates.empty()) {
        for (const auto& candidateValue : config.gameCandidates) {
            fs::path candidate(candidateValue);
            if (candidate.is_relative()) candidate = root / candidate;
            if (FileExistsNonEmpty(candidate)) return true;
        }
    }
    return fs::is_directory(root / L"Silver Palace");
}

struct Installation {
    fs::path root;
    fs::path launcher;
    fs::path game;
};

Installation ResolveInstallation(const Options& options, const Configuration& config) {
    Installation installation;
    std::optional<fs::path> root;
    if (!options.installRoot.empty()) {
        root = Canonical(options.installRoot);
    } else if (!config.installRoot.empty()) {
        root = Canonical(config.installRoot);
    } else {
        fs::path current = ExecutableDirectory();
        for (int depth = 0; depth <= 10; ++depth) {
            if (LooksLikeInstallRoot(current, config)) { root = current; break; }
            const auto parent = current.parent_path();
            if (parent == current || parent.empty()) break;
            current = parent;
        }
    }
    if (!root || !fs::is_directory(*root))
        throw BridgeError(5, "Unable to find a valid Silver Palace installation; place the bridge inside the launcher installation directory or pass --install-root");
    installation.root = Canonical(*root);
    const auto launcher = FindLauncher(installation.root, config);
    const auto game = FindGame(installation.root, config);
    if (!launcher) throw BridgeError(5, "Official launcher executable was not found under installation root: " + Utf8(installation.root.wstring()));
    if (!game) throw BridgeError(5, "Game executable was not found under installation root: " + Utf8(installation.root.wstring()));
    installation.launcher = *launcher;
    installation.game = *game;
    return installation;
}

struct UiState {
    bool uiAvailable = false;
    bool buttonFound = false;
    bool buttonEnabled = false;
    std::wstring text;
    RECT buttonRect{};
};

class LauncherUi {
public:
    LauncherUi() {
        const HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        comInitialized_ = SUCCEEDED(init);
        const HRESULT hr = CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, __uuidof(IUIAutomation),
            reinterpret_cast<void**>(ui_.ReleaseAndGetAddressOf()));
        if (FAILED(hr) || !ui_) {
            initError_ = L"CoCreateInstance(CUIAutomation) failed: 0x" + HexCode(static_cast<unsigned long>(hr));
        }
    }
    ~LauncherUi() {
        ui_.Reset();
        if (comInitialized_) CoUninitialize();
    }
    LauncherUi(const LauncherUi&) = delete;
    LauncherUi& operator=(const LauncherUi&) = delete;

    const std::wstring& initError() const { return initError_; }

    UiState Query(HWND hwnd, const std::wstring& buttonClassName, std::wstring& error) const {
        UiState state;
        if (!ui_) { error = initError_.empty() ? L"UIAutomation unavailable" : initError_; return state; }
        ComPtr<IUIAutomationElement> root;
        HRESULT hr = ui_->ElementFromHandle(hwnd, root.ReleaseAndGetAddressOf());
        if (FAILED(hr) || !root) { error = L"ElementFromHandle failed: 0x" + HexCode(static_cast<unsigned long>(hr)); return state; }
        ComPtr<IUIAutomationCondition> trueCondition;
        hr = ui_->CreateTrueCondition(trueCondition.ReleaseAndGetAddressOf());
        if (FAILED(hr) || !trueCondition) { error = L"CreateTrueCondition failed: 0x" + HexCode(static_cast<unsigned long>(hr)); return state; }
        ComPtr<IUIAutomationElementArray> all;
        hr = root->FindAll(TreeScope_Descendants, trueCondition.Get(), all.ReleaseAndGetAddressOf());
        if (FAILED(hr) || !all) { error = L"FindAll failed: 0x" + HexCode(static_cast<unsigned long>(hr)); return state; }
        state.uiAvailable = true;
        int count = 0;
        if (FAILED(all->get_Length(&count))) return state;
        for (int i = 0; i < count; ++i) {
            ComPtr<IUIAutomationElement> element;
            if (FAILED(all->GetElement(i, element.ReleaseAndGetAddressOf())) || !element) continue;
            BSTR className = nullptr;
            if (FAILED(element->get_CurrentClassName(&className)) || !className) continue;
            const bool isButton = _wcsicmp(className, buttonClassName.c_str()) == 0;
            SysFreeString(className);
            if (!isButton) continue;
            state.buttonFound = true;
            BOOL enabled = FALSE;
            if (SUCCEEDED(element->get_CurrentIsEnabled(&enabled))) state.buttonEnabled = enabled != FALSE;
            RECT rect{};
            if (SUCCEEDED(element->get_CurrentBoundingRectangle(&rect))) state.buttonRect = rect;
            std::vector<std::wstring> names;
            auto appendName = [&](IUIAutomationElement* node) {
                BSTR name = nullptr;
                if (SUCCEEDED(node->get_CurrentName(&name)) && name) {
                    std::wstring value = Trim(name);
                    SysFreeString(name);
                    if (!value.empty() && std::find(names.begin(), names.end(), value) == names.end()) names.push_back(std::move(value));
                }
            };
            appendName(element.Get());
            ComPtr<IUIAutomationElementArray> subtree;
            if (SUCCEEDED(element->FindAll(TreeScope_Subtree, trueCondition.Get(), subtree.ReleaseAndGetAddressOf())) && subtree) {
                int subCount = 0;
                if (SUCCEEDED(subtree->get_Length(&subCount))) {
                    for (int j = 0; j < subCount; ++j) {
                        ComPtr<IUIAutomationElement> child;
                        if (SUCCEEDED(subtree->GetElement(j, child.ReleaseAndGetAddressOf())) && child) appendName(child.Get());
                    }
                }
            }
            state.text = JoinW(names, L" ");
            error.clear();
            return state;
        }
        error.clear();
        return state;
    }

private:
    static std::wstring HexCode(unsigned long value) {
        wchar_t buffer[16]{};
        std::swprintf(buffer, std::size(buffer), L"%08lX", value);
        return buffer;
    }
    ComPtr<IUIAutomation> ui_;
    bool comInitialized_ = false;
    std::wstring initError_;
};

bool IsReadyText(const std::wstring& text, const Configuration& config, std::wstring& matched) {
    for (const auto& ready : config.readyTexts) {
        if (!ready.empty() && text.find(ready) != std::wstring::npos) { matched = ready; return true; }
    }
    return false;
}

bool ContainsUpdateKeyword(const std::wstring& text, const Configuration& config, std::wstring& matched) {
    for (const auto& keyword : config.updateKeywords) {
        if (!keyword.empty() && text.find(keyword) != std::wstring::npos) { matched = keyword; return true; }
    }
    return false;
}

bool ContainsAnyKeyword(const std::wstring& text, const std::vector<std::wstring>& keywords, std::wstring& matched) {
    for (const auto& keyword : keywords) {
        if (!keyword.empty() && text.find(keyword) != std::wstring::npos) { matched = keyword; return true; }
    }
    return false;
}

enum class LauncherDecision { Wait, Ready, UpdateRequired, LoginRequired, UiUnavailableFallback };

struct LauncherDecisionResult {
    LauncherDecision decision = LauncherDecision::Wait;
    std::wstring detail;
};

class LauncherStateMachine {
public:
    explicit LauncherStateMachine(const Configuration& config) : config_(config) {}

    LauncherDecisionResult Evaluate(const UiState& state, std::chrono::steady_clock::time_point now) {
        if (state.buttonFound) {
            uiUnavailableSince_.reset();
            std::wstring matched;
            if (IsReadyText(state.text, config_, matched)) {
                updateSince_.reset();
                loginSince_.reset();
                if (state.buttonEnabled) return {LauncherDecision::Ready, matched};
                return {LauncherDecision::Wait, L"ready_disabled"};
            }
            if (ContainsUpdateKeyword(state.text, config_, matched)) {
                loginSince_.reset();
                if (!updateSince_) updateSince_ = now;
                if (now - *updateSince_ >= std::chrono::milliseconds(config_.updateConfirmMilliseconds))
                    return {LauncherDecision::UpdateRequired, matched};
                return {LauncherDecision::Wait, L"update_pending"};
            }
            if (ContainsAnyKeyword(state.text, config_.loginKeywords, matched)) {
                updateSince_.reset();
                if (!loginSince_) loginSince_ = now;
                if (now - *loginSince_ >= std::chrono::milliseconds(config_.updateConfirmMilliseconds))
                    return {LauncherDecision::LoginRequired, matched};
                return {LauncherDecision::Wait, L"login_pending"};
            }
            updateSince_.reset();
            loginSince_.reset();
            return {LauncherDecision::Wait, L"status_wait"};
        }
        updateSince_.reset();
        loginSince_.reset();
        if (!uiUnavailableSince_) uiUnavailableSince_ = now;
        if (config_.fallbackOnUiUnavailableSeconds > 0 &&
            now - *uiUnavailableSince_ >= std::chrono::seconds(config_.fallbackOnUiUnavailableSeconds))
            return {LauncherDecision::UiUnavailableFallback, L"ui_unavailable"};
        return {LauncherDecision::Wait, L"ui_unavailable_wait"};
    }

private:
    const Configuration& config_;
    std::optional<std::chrono::steady_clock::time_point> updateSince_;
    std::optional<std::chrono::steady_clock::time_point> loginSince_;
    std::optional<std::chrono::steady_clock::time_point> uiUnavailableSince_;
};

bool UpdateExitDebounce(bool gameRunning, std::optional<std::chrono::steady_clock::time_point>& absentSince,
    std::chrono::steady_clock::time_point now, int debounceSeconds) {
    if (gameRunning) {
        absentSince.reset();
        return false;
    }
    if (!absentSince) absentSince = now;
    return now - *absentSince >= std::chrono::seconds(debounceSeconds);
}

std::vector<DWORD> ExcludeBaseline(std::vector<DWORD> ids, const std::unordered_set<DWORD>& baseline) {
    std::erase_if(ids, [&](DWORD id) { return baseline.contains(id); });
    return ids;
}

struct WindowInfo { HWND handle = nullptr; DWORD pid = 0; std::wstring className; int width = 0; int height = 0; };

bool DescribeLauncherWindow(HWND window, const Configuration& config, std::wstring* classNameOut, int* widthOut, int* heightOut) {
    wchar_t className[256]{};
    GetClassNameW(window, className, 256);
    wchar_t title[512]{};
    GetWindowTextW(window, title, 512);
    RECT rect{};
    if (!GetClientRect(window, &rect)) return false;
    int width = rect.right - rect.left;
    int height = rect.bottom - rect.top;
    if (width <= 0 || height <= 0) {
        if (!GetWindowRect(window, &rect)) return false;
        width = rect.right - rect.left;
        height = rect.bottom - rect.top;
    }
    const bool classMatch = _wcsicmp(className, config.windowClassName.c_str()) == 0 ||
        (_wcsnicmp(className, L"Qt", 2) == 0 && wcsstr(className, L"QWindowOwnDC") != nullptr);
    const bool titleMatch = !config.windowTitle.empty() && wcsstr(title, config.windowTitle.c_str()) != nullptr;
    const bool bigEnough = width >= 500 && height >= 300;
    if (!classMatch && !(titleMatch && bigEnough)) return false;
    if (classNameOut) *classNameOut = className;
    if (widthOut) *widthOut = width;
    if (heightOut) *heightOut = height;
    return true;
}

BOOL CALLBACK CollectWindowsCallback(HWND window, LPARAM parameter) {
    struct Context { const std::unordered_set<DWORD>* pids; const Configuration* config; std::vector<WindowInfo>* windows; };
    auto* context = reinterpret_cast<Context*>(parameter);
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (!context->pids->contains(pid)) return TRUE;
    std::wstring className;
    int width = 0;
    int height = 0;
    if (!DescribeLauncherWindow(window, *context->config, &className, &width, &height)) return TRUE;
    context->windows->push_back({window, pid, std::move(className), width, height});
    return TRUE;
}

std::vector<WindowInfo> FindLauncherWindows(const std::unordered_set<DWORD>& pids, const Configuration& config) {
    std::vector<WindowInfo> windows;
    struct Context { const std::unordered_set<DWORD>* pids; const Configuration* config; std::vector<WindowInfo>* windows; } context{&pids, &config, &windows};
    EnumWindows(CollectWindowsCallback, reinterpret_cast<LPARAM>(&context));
    return windows;
}

WindowInfo WaitForWindow(const std::unordered_set<DWORD>& pids, ProcessHandle* ownedProcess, const Configuration& config) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(config.windowTimeoutSeconds);
    while (std::chrono::steady_clock::now() < deadline) {
        if (ownedProcess && ownedProcess->process && WaitForSingleObject(ownedProcess->process, 0) == WAIT_OBJECT_0)
            throw BridgeError(7, "The official launcher exited before its window appeared");
        auto windows = FindLauncherWindows(pids, config);
        if (!windows.empty()) {
            return *std::max_element(windows.begin(), windows.end(), [](const WindowInfo& a, const WindowInfo& b) {
                return a.width * a.height < b.width * b.height;
            });
        }
        Sleep(config.pollMilliseconds);
    }
    throw BridgeError(8, "Unable to find the official launcher window (class=" + Utf8(config.windowClassName) + ")");
}

class LauncherFailureRecovery {
public:
    LauncherFailureRecovery(std::unordered_set<DWORD> pids, const fs::path& launcherPath, const Configuration& config, Logger& log)
        : pids_(std::move(pids)), launcherPath_(launcherPath), config_(config), log_(log), exceptions_(std::uncaught_exceptions()) {}
    ~LauncherFailureRecovery() noexcept {
        if (std::uncaught_exceptions() <= exceptions_) return;
        try {
            pids_.clear();
            for (DWORD pid : MatchingProcesses(launcherPath_.filename().wstring(), launcherPath_)) pids_.insert(pid);
            auto windows = FindLauncherWindows(pids_, config_);
            for (const auto& window : windows) {
                ShowWindowAsync(window.handle, SW_RESTORE);
                ShowWindowAsync(window.handle, SW_SHOW);
            }
            log_.Info(L"launcher.failure_recovery", L"restoreRequested=" + std::to_wstring(windows.size()) +
                L" suppressionStopped=true; launcher retained for manual update/retry");
        } catch (...) {}
    }
private:
    std::unordered_set<DWORD> pids_;
    fs::path launcherPath_;
    Configuration config_;
    Logger& log_;
    int exceptions_;
};

class WindowSuppressor {
public:
    WindowSuppressor(HWND initialWindow, std::unordered_set<DWORD> pids, const Configuration& config, bool enabled)
        : pids_(std::move(pids)), config_(config), enabled_(enabled) {
        if (!enabled_) return;
        active_.store(this, std::memory_order_release);
        readyEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!readyEvent_) {
            active_.store(nullptr, std::memory_order_release);
            throw BridgeError(21, "Unable to initialize launcher window suppression");
        }
        if (initialWindow) HideWindow(initialWindow);
        hookThread_ = std::jthread([this](std::stop_token) { RunHookThread(); });
        WaitForSingleObject(readyEvent_, 10000);
        pollThread_ = std::jthread([this](std::stop_token stop) {
            while (!stop.stop_requested()) {
                HideMatchingWindows();
                std::this_thread::sleep_for(5ms);
            }
        });
    }
    ~WindowSuppressor() { Stop(); }
    void Stop() {
        if (!enabled_ || stopped_.exchange(true)) return;
        if (pollThread_.joinable()) { pollThread_.request_stop(); pollThread_.join(); }
        if (hookThread_.joinable()) {
            const DWORD threadId = hookThreadId_.load();
            if (threadId) PostThreadMessageW(threadId, WM_QUIT, 0, 0);
            hookThread_.request_stop();
            hookThread_.join();
        }
        active_.store(nullptr, std::memory_order_release);
        if (readyEvent_) { CloseHandle(readyEvent_); readyEvent_ = nullptr; }
        enabled_ = false;
    }
private:
    static void HideWindow(HWND window) {
        if (!window || !IsWindow(window) || !IsWindowVisible(window)) return;
        ShowWindowAsync(window, SW_HIDE);
        SetWindowPos(window, nullptr, 0, 0, 0, 0,
            SWP_HIDEWINDOW | SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_ASYNCWINDOWPOS);
    }
    void HideMatchingWindows() {
        for (const auto& window : FindLauncherWindows(pids_, config_)) HideWindow(window.handle);
    }
    void OnWindowShown(HWND window) {
        if (!enabled_ || !window) return;
        DWORD pid = 0;
        GetWindowThreadProcessId(window, &pid);
        if (!pids_.contains(pid)) return;
        if (!DescribeLauncherWindow(window, config_, nullptr, nullptr, nullptr)) return;
        HideWindow(window);
    }
    static void CALLBACK WinEventCallback(HWINEVENTHOOK, DWORD event, HWND window, LONG idObject, LONG idChild, DWORD, DWORD) {
        if (event != EVENT_OBJECT_SHOW || idObject != OBJID_WINDOW || idChild != CHILDID_SELF) return;
        if (auto* self = active_.load(std::memory_order_acquire)) self->OnWindowShown(window);
    }
    void RunHookThread() {
        MSG message{};
        PeekMessageW(&message, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
        hookThreadId_.store(GetCurrentThreadId());
        HWINEVENTHOOK hook = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, nullptr, &WindowSuppressor::WinEventCallback,
            0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        if (readyEvent_) SetEvent(readyEvent_);
        while (GetMessageW(&message, nullptr, 0, 0) > 0) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (hook) UnhookWinEvent(hook);
    }

    static inline std::atomic<WindowSuppressor*> active_{nullptr};
    std::unordered_set<DWORD> pids_;
    Configuration config_;
    bool enabled_ = false;
    std::atomic<bool> stopped_{false};
    std::atomic<DWORD> hookThreadId_{0};
    HANDLE readyEvent_ = nullptr;
    std::jthread hookThread_;
    std::jthread pollThread_;
};

bool PostMouseClick(HWND hwnd, int clientX, int clientY) {
    RECT rect{};
    if (GetClientRect(hwnd, &rect)) {
        const int maxX = std::max(0, static_cast<int>(rect.right - rect.left) - 1);
        const int maxY = std::max(0, static_cast<int>(rect.bottom - rect.top) - 1);
        clientX = std::clamp(clientX, 0, maxX);
        clientY = std::clamp(clientY, 0, maxY);
    }
    const LPARAM point = MAKELPARAM(clientX, clientY);
    if (!PostMessageW(hwnd, WM_MOUSEMOVE, 0, point)) return false;
    Sleep(80);
    if (!PostMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, point)) return false;
    Sleep(60);
    if (!PostMessageW(hwnd, WM_LBUTTONUP, 0, point)) return false;
    return true;
}

bool ClickScreenPoint(HWND hwnd, int screenX, int screenY) {
    POINT point{screenX, screenY};
    if (!ScreenToClient(hwnd, &point)) return false;
    return PostMouseClick(hwnd, point.x, point.y);
}

bool ClickRelative(HWND hwnd, double xRatio, double yRatio) {
    RECT rect{};
    if (!GetClientRect(hwnd, &rect)) return false;
    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;
    if (width <= 0 || height <= 0) return false;
    const int x = std::clamp(static_cast<int>(std::lround(width * xRatio)), 0, width - 1);
    const int y = std::clamp(static_cast<int>(std::lround(height * yRatio)), 0, height - 1);
    return PostMouseClick(hwnd, x, y);
}

std::vector<DWORD> WaitForGame(const Installation& installation, const Configuration& config, const std::unordered_set<DWORD>& baseline, int timeoutSeconds) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeoutSeconds);
    while (std::chrono::steady_clock::now() < deadline) {
        auto ids = ExcludeBaseline(MatchingProcesses(config.gameProcessName, installation.game), baseline);
        if (!ids.empty()) return ids;
        Sleep(config.pollMilliseconds);
    }
    return {};
}

bool LauncherAlive(const Installation& installation) {
    return !MatchingProcesses(installation.launcher.filename().wstring(), installation.launcher).empty();
}

void TerminateChildMonitors(const Configuration& config, DWORD launcherPid, Logger& log) {
    if (config.monitorProcessName.empty()) return;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return;
    std::vector<DWORD> children;
    PROCESSENTRY32W entry{sizeof(entry)};
    if (Process32FirstW(snapshot, &entry)) do {
        if (entry.th32ParentProcessID == launcherPid && _wcsicmp(entry.szExeFile, config.monitorProcessName.c_str()) == 0)
            children.push_back(entry.th32ProcessID);
    } while (Process32NextW(snapshot, &entry));
    CloseHandle(snapshot);
    for (DWORD pid : children) {
        const auto path = ProcessPath(pid);
        if (!path || _wcsicmp(path->filename().c_str(), config.monitorProcessName.c_str()) != 0) continue;
        ProcessHandle process(OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid), pid);
        if (!process.process) continue;
        TerminateProcess(process.process, 0);
        WaitForSingleObject(process.process, 2000);
        log.Info(L"launcher.monitor_closed", L"pid=" + std::to_wstring(pid) + L" path=" + path->wstring());
    }
}

bool CloseStartedLauncher(const Configuration& config, const Installation& installation,
    const std::unordered_set<DWORD>& launcherPids, ProcessHandle& launcher, Logger& log,
    bool immediate, const std::unordered_set<DWORD>& baseline) {
    if (!config.closeAfterGame || !launcher.process) return true;
    if (WaitForSingleObject(launcher.process, 0) == WAIT_OBJECT_0) {
        DWORD exitCode = 0;
        GetExitCodeProcess(launcher.process, &exitCode);
        log.Info(L"launcher.closed", L"mode=already_exited pid=" + std::to_wstring(launcher.pid) + L" exitCode=" + std::to_wstring(exitCode));
        TerminateChildMonitors(config, launcher.pid, log);
        return true;
    }
    if (!ProcessMatchesIdentity(launcher, installation.launcher)) {
        log.Info(L"launcher.close_skipped", L"reason=identity_mismatch pid=" + std::to_wstring(launcher.pid));
        return true;
    }
    const auto runningGames = ExcludeBaseline(MatchingProcesses(config.gameProcessName, installation.game), baseline);
    if (!runningGames.empty()) {
        log.Info(L"launcher.close_skipped", L"reason=game_still_running pid=" + std::to_wstring(launcher.pid) +
            L" gamePid=" + std::to_wstring(runningGames.front()));
        return false;
    }
    if (immediate) {
        log.Info(L"launcher.close_requested", L"pid=" + std::to_wstring(launcher.pid) + L" immediate=true mode=hidden_immediate");
        // The official launcher restores its main window as soon as the game exits.
        // Re-check identity and running games, then terminate it while hidden so that window never flashes.
        if (!ProcessMatchesIdentity(launcher, installation.launcher) ||
            !ExcludeBaseline(MatchingProcesses(config.gameProcessName, installation.game), baseline).empty()) {
            log.Info(L"launcher.close_skipped", L"reason=state_changed_before_terminate pid=" + std::to_wstring(launcher.pid));
            return false;
        }
        if (!TerminateProcess(launcher.process, 0)) throw BridgeError(20, "Unable to terminate the bridge-started launcher: " + Utf8(Win32Message()));
        WaitForSingleObject(launcher.process, 5000);
        log.Info(L"launcher.closed", L"mode=forced_immediate pid=" + std::to_wstring(launcher.pid));
        TerminateChildMonitors(config, launcher.pid, log);
        return true;
    }
    log.Info(L"launcher.close_requested", L"pid=" + std::to_wstring(launcher.pid) + L" gracefulTimeoutSeconds=" + std::to_wstring(config.gracefulCloseSeconds));
    auto windows = FindLauncherWindows(launcherPids, config);
    HWND target = nullptr;
    if (!windows.empty()) {
        target = std::max_element(windows.begin(), windows.end(), [](const WindowInfo& a, const WindowInfo& b) {
            return a.width * a.height < b.width * b.height;
        })->handle;
    }
    if (!target && !config.forceTerminateAfterTimeout) {
        log.Info(L"launcher.close_timeout", L"official launcher window not found; force termination disabled");
        return true;
    }
    if (target) PostMessageW(target, WM_CLOSE, 0, 0);
    const DWORD result = target ? WaitForSingleObject(launcher.process, static_cast<DWORD>(config.gracefulCloseSeconds * 1000)) : WAIT_TIMEOUT;
    if (result == WAIT_OBJECT_0) {
        DWORD exitCode = 0;
        GetExitCodeProcess(launcher.process, &exitCode);
        log.Info(L"launcher.closed", L"mode=graceful pid=" + std::to_wstring(launcher.pid) + L" exitCode=" + std::to_wstring(exitCode));
        TerminateChildMonitors(config, launcher.pid, log);
        return true;
    }
    if (!config.forceTerminateAfterTimeout) {
        log.Info(L"launcher.close_timeout", L"official launcher remained in tray; force termination disabled");
        return true;
    }
    if (!ProcessMatchesIdentity(launcher, installation.launcher) ||
        !ExcludeBaseline(MatchingProcesses(config.gameProcessName, installation.game), baseline).empty()) {
        log.Info(L"launcher.close_skipped", L"reason=state_changed_before_terminate pid=" + std::to_wstring(launcher.pid));
        return false;
    }
    if (!TerminateProcess(launcher.process, 0)) throw BridgeError(20, "Unable to terminate the bridge-started launcher: " + Utf8(Win32Message()));
    WaitForSingleObject(launcher.process, 5000);
    log.Info(L"launcher.closed", L"mode=forced pid=" + std::to_wstring(launcher.pid));
    TerminateChildMonitors(config, launcher.pid, log);
    return true;
}

class InstanceLock {
public:
    explicit InstanceLock(const fs::path& root, Logger* log = nullptr, DWORD skipPid = 0) {
        std::hash<std::wstring> hasher;
        const std::wstring name = L"Local\\SilverPalaceLaunchBridge-" + std::to_wstring(hasher(Canonical(root).wstring()));
        HANDLE gate = CreateMutexW(nullptr, FALSE, (name + L"-restart").c_str());
        if (!gate) throw BridgeError(4, "Unable to restart the previous bridge instance");
        const DWORD gateWait = WaitForSingleObject(gate, 10000);
        if (gateWait != WAIT_OBJECT_0 && gateWait != WAIT_ABANDONED) {
            CloseHandle(gate);
            throw BridgeError(4, "Unable to restart the previous bridge instance");
        }
        try {
            if (log) RestartOthers(root, *log, skipPid);
            mutex_ = CreateMutexW(nullptr, TRUE, name.c_str());
            acquired_ = mutex_ && GetLastError() != ERROR_ALREADY_EXISTS;
            if (mutex_ && !acquired_) {
                const DWORD result = WaitForSingleObject(mutex_, 5000);
                acquired_ = result == WAIT_OBJECT_0 || result == WAIT_ABANDONED;
            }
        } catch (...) { ReleaseMutex(gate); CloseHandle(gate); throw; }
        ReleaseMutex(gate);
        CloseHandle(gate);
    }
    ~InstanceLock() { if (mutex_) { if (acquired_) ReleaseMutex(mutex_); CloseHandle(mutex_); } }
    bool acquired() const { return acquired_; }
    static bool IsBridge(const fs::path& path) {
        DWORD ignored = 0;
        const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &ignored);
        if (!size) return false;
        std::vector<BYTE> data(size);
        if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data())) return false;
        wchar_t* product = nullptr;
        UINT length = 0;
        return VerQueryValueW(data.data(), L"\\StringFileInfo\\080404B0\\ProductName", reinterpret_cast<void**>(&product), &length)
            && length && wcscmp(product, ProductName) == 0;
    }
    static void RestartOthers(const fs::path& root, Logger& log, DWORD skipPid) {
        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snapshot == INVALID_HANDLE_VALUE) throw BridgeError(4, "Unable to restart the previous bridge instance");
        std::vector<DWORD> candidates;
        PROCESSENTRY32W entry{sizeof(entry)};
        if (Process32FirstW(snapshot, &entry)) do {
            if (entry.th32ProcessID != GetCurrentProcessId() && entry.th32ProcessID != skipPid) candidates.push_back(entry.th32ProcessID);
        } while (Process32NextW(snapshot, &entry));
        CloseHandle(snapshot);
        for (DWORD pid : candidates) {
            ProcessHandle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pid), pid);
            if (!process.process) continue;
            wchar_t buffer[32768]{};
            DWORD length = 32768;
            if (!QueryFullProcessImageNameW(process.process, 0, buffer, &length)) continue;
            const auto path = Canonical(fs::path(buffer));
            if (!IsPathInside(root, path) || !IsBridge(path)) continue;
            log.Info(L"bridge.restart_previous", L"pid=" + std::to_wstring(pid) + L" path=" + path.wstring());
            if (!TerminateProcess(process.process, 0) || WaitForSingleObject(process.process, 5000) != WAIT_OBJECT_0)
                throw BridgeError(4, "Unable to restart the previous bridge instance");
        }
    }
private:
    HANDLE mutex_ = nullptr;
    bool acquired_ = false;
};

int Run(const Options& options, const Configuration& config, const Installation& installation, Logger& log) {
    const auto bridgeStarted = std::chrono::steady_clock::now();
    log.Info(L"bridge.start", L"version=" + std::wstring(BridgeVersion) + L" bridgePid=" + std::to_wstring(GetCurrentProcessId()) +
        L" runId=" + log.runId() + L" os=" + WindowsVersionString() + L" arch=" + ArchitectureString() +
        L" elevated=" + (IsProcessElevated() ? L"true" : L"false") +
        L" elevationParentPid=" + std::to_wstring(options.elevationParentPid) +
        L" root=" + installation.root.wstring() +
        L" launcher=" + installation.launcher.wstring() + L" game=" + installation.game.wstring() +
        (config.file.empty() ? L" config=default" : L" config=" + config.file.wstring()) +
        (options.validate ? L" validate=true" : L" validate=false") +
        (options.steamCommandTailIgnored ? L" steamCommandTailIgnored=true" : L" steamCommandTailIgnored=false"));
    log.Info(L"bridge.config", config.Describe());
    if (options.validate) {
        const auto existing = MatchingProcesses(config.gameProcessName, installation.game);
        log.Info(L"process.check", L"gameProcessName=" + config.gameProcessName +
            L" existingGameCount=" + std::to_wstring(existing.size()) +
            L" expectedGamePath=" + installation.game.wstring());
        log.Info(L"bridge.validate_success", L"paths, configuration and logging validated");
        return 0;
    }

    InstanceLock lock(installation.root, &log, options.elevationParentPid);
    if (!lock.acquired()) throw BridgeError(4, "Another bridge instance is already running for this installation");

    const auto existingGames = MatchingProcesses(config.gameProcessName, installation.game);
    if (!existingGames.empty()) {
        log.Info(L"game.reattached", L"pid=" + std::to_wstring(existingGames.front()) + L" tracking existing game path=" + installation.game.wstring());
        std::optional<std::chrono::steady_clock::time_point> absent;
        while (true) {
            const bool running = !MatchingProcesses(config.gameProcessName, installation.game).empty();
            if (UpdateExitDebounce(running, absent, std::chrono::steady_clock::now(), config.exitDebounceSeconds)) break;
            Sleep(config.pollMilliseconds);
        }
        const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - bridgeStarted).count();
        log.Info(L"bridge.complete", L"reattached game exited; exitCode=unavailable elapsedSeconds=" + std::to_wstring(elapsed) +
            L" debounceSeconds=" + std::to_wstring(config.exitDebounceSeconds));
        return 0;
    }

    std::unordered_set<DWORD> launcherPids;
    for (DWORD pid : MatchingProcesses(installation.launcher.filename().wstring(), installation.launcher)) launcherPids.insert(pid);
    ProcessHandle startedLauncher;
    DWORD expectedPid = 0;
    if (launcherPids.empty()) {
        startedLauncher = StartProcess(installation.launcher, config.launcherArguments, installation.root, config.startHidden);
        expectedPid = startedLauncher.pid;
        launcherPids.insert(expectedPid);
        const std::wstring commandLine = QuoteArgument(installation.launcher.wstring()) +
            (config.launcherArguments.empty() ? L"" : L" " + config.launcherArguments);
        log.Info(L"launcher.started", L"pid=" + std::to_wstring(expectedPid) + L" hidden=" + (config.startHidden ? L"true" : L"false") +
            L" command=" + commandLine + L" workingDirectory=" + installation.root.wstring());
    } else {
        expectedPid = *launcherPids.begin();
        log.Info(L"launcher.attached", L"pid=" + std::to_wstring(expectedPid));
    }

    LauncherFailureRecovery recovery(launcherPids, installation.launcher, config, log);
    const WindowInfo window = WaitForWindow(launcherPids, startedLauncher.process ? &startedLauncher : nullptr, config);
    launcherPids.insert(window.pid);
    WindowSuppressor suppressor(window.handle, launcherPids, config, config.suppressWindow);
    log.Info(L"launcher.window", L"pid=" + std::to_wstring(window.pid) + L" class=" + window.className +
        L" client=" + std::to_wstring(window.width) + L"x" + std::to_wstring(window.height) +
        L" hidden=" + (config.suppressWindow ? L"true" : L"false"));

    LauncherUi ui;
    if (!ui.initError().empty()) log.Info(L"launcher.ui_init_failed", ui.initError());

    const auto readyDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(config.readyTimeoutSeconds);
    auto nextUiErrorLog = std::chrono::steady_clock::time_point{};
    std::wstring lastStatusText;
    bool lastStatusEnabled = false;
    bool ready = false;
    bool fallbackUiUnavailable = false;
    std::wstring lastKnownText;
    LauncherStateMachine stateMachine(config);

    while (std::chrono::steady_clock::now() < readyDeadline) {
        if (!LauncherAlive(installation)) throw BridgeError(7, "The official launcher exited while waiting for the start button");
        std::wstring uiError;
        const UiState state = ui.Query(window.handle, config.statusButtonClassName, uiError);
        if (!uiError.empty() && std::chrono::steady_clock::now() >= nextUiErrorLog) {
            log.Debug(L"launcher.ui_query_error", uiError);
            nextUiErrorLog = std::chrono::steady_clock::now() + 10s;
        }
        if (state.buttonFound) {
            if (state.text != lastStatusText || state.buttonEnabled != lastStatusEnabled) {
                log.Info(L"launcher.status", L"text=" + state.text + L" enabled=" + (state.buttonEnabled ? L"true" : L"false"));
                lastStatusText = state.text;
                lastStatusEnabled = state.buttonEnabled;
            }
            if (!state.text.empty()) lastKnownText = state.text;
        }
        const auto decision = stateMachine.Evaluate(state, std::chrono::steady_clock::now());
        if (decision.decision == LauncherDecision::Ready) {
            ready = true;
            log.Info(L"resource.ready", L"pid=" + std::to_wstring(expectedPid) + L" text=" + decision.detail);
            break;
        }
        if (decision.decision == LauncherDecision::UpdateRequired) {
            log.Info(L"launcher.update_required", L"pid=" + std::to_wstring(expectedPid) + L" text=" + state.text + L" keyword=" + decision.detail);
            throw BridgeError(8, "Game update is pending or in progress in the official launcher: " + Utf8(state.text));
        }
        if (decision.decision == LauncherDecision::LoginRequired) {
            log.Info(L"launcher.login_required", L"pid=" + std::to_wstring(expectedPid) + L" text=" + state.text + L" keyword=" + decision.detail);
            throw BridgeError(8, "Login is required in the official launcher: " + Utf8(state.text));
        }
        if (decision.decision == LauncherDecision::UiUnavailableFallback) {
            ready = true;
            fallbackUiUnavailable = true;
            log.Info(L"launcher.ui_unavailable_fallback", L"waitedSeconds=" + std::to_wstring(config.fallbackOnUiUnavailableSeconds) +
                L" error=" + uiError);
            break;
        }
        Sleep(config.pollMilliseconds);
    }
    if (!ready) {
        std::string message = "Timed out waiting for the official launcher to become ready";
        if (!lastKnownText.empty()) message += " (last status: " + Utf8(lastKnownText) + ")";
        throw BridgeError(8, message);
    }
    if (config.triggerDelayMilliseconds > 0) Sleep(config.triggerDelayMilliseconds);

    const auto baselineVector = MatchingProcesses(config.gameProcessName, installation.game);
    const std::unordered_set<DWORD> baseline(baselineVector.begin(), baselineVector.end());
    std::vector<DWORD> games;
    const auto gameDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(config.gameStartupTimeoutSeconds);
    for (int attempt = 1; attempt <= config.clickRetryCount && games.empty(); ++attempt) {
        if (std::chrono::steady_clock::now() >= gameDeadline) break;
        if (!LauncherAlive(installation)) throw BridgeError(7, "The official launcher exited before the game started");
        if (!IsWindow(window.handle)) throw BridgeError(8, "The official launcher window disappeared before trigger");
        DWORD windowPid = 0;
        GetWindowThreadProcessId(window.handle, &windowPid);
        if (!launcherPids.contains(windowPid)) throw BridgeError(8, "The official launcher window identity changed before trigger");
        bool clicked = false;
        std::wstring mode;
        if (!fallbackUiUnavailable) {
            std::wstring uiError;
            const UiState current = ui.Query(window.handle, config.statusButtonClassName, uiError);
            if (!current.buttonFound) {
                throw BridgeError(8, "The official launcher start button is unavailable before trigger");
            }
            if (current.text != lastStatusText || current.buttonEnabled != lastStatusEnabled) {
                log.Info(L"launcher.status", L"text=" + current.text + L" enabled=" + (current.buttonEnabled ? L"true" : L"false"));
                lastStatusText = current.text;
                lastStatusEnabled = current.buttonEnabled;
            }
            std::wstring matched;
            if (ContainsUpdateKeyword(current.text, config, matched)) {
                log.Info(L"launcher.update_required", L"pid=" + std::to_wstring(expectedPid) + L" text=" + current.text + L" keyword=" + matched);
                throw BridgeError(8, "Game update is pending or in progress in the official launcher: " + Utf8(current.text));
            }
            if (ContainsAnyKeyword(current.text, config.loginKeywords, matched)) {
                log.Info(L"launcher.login_required", L"pid=" + std::to_wstring(expectedPid) + L" text=" + current.text + L" keyword=" + matched);
                throw BridgeError(8, "Login is required in the official launcher: " + Utf8(current.text));
            }
            if (!current.buttonEnabled || !IsReadyText(current.text, config, matched)) {
                log.Info(L"launcher.not_ready_before_trigger", L"pid=" + std::to_wstring(expectedPid) + L" text=" + current.text +
                    L" enabled=" + (current.buttonEnabled ? L"true" : L"false"));
                throw BridgeError(8, "The official launcher is no longer ready before trigger: " + Utf8(current.text));
            }
            if (current.buttonRect.right > current.buttonRect.left && current.buttonRect.bottom > current.buttonRect.top) {
                const int screenX = current.buttonRect.left + (current.buttonRect.right - current.buttonRect.left) / 2;
                const int screenY = current.buttonRect.top + (current.buttonRect.bottom - current.buttonRect.top) / 2;
                if (ClickScreenPoint(window.handle, screenX, screenY)) { clicked = true; mode = L"ui_click"; }
            } else {
                log.Info(L"launcher.button_bounds_unavailable", L"fallback=relative_click");
            }
        }
        if (!clicked) {
            clicked = ClickRelative(window.handle, config.fallbackClickX, config.fallbackClickY);
            mode = L"relative_click";
        }
        if (!clicked) throw BridgeError(8, "Unable to send mouse messages to the launcher window");
        log.Info(L"launcher.triggered", L"mode=" + mode + L" attempt=" + std::to_wstring(attempt) +
            L" text=" + (fallbackUiUnavailable ? L"<ui_unavailable>" : lastStatusText));
        const auto remaining = std::chrono::duration_cast<std::chrono::seconds>(gameDeadline - std::chrono::steady_clock::now()).count();
        const long long waitLimit = attempt >= config.clickRetryCount ? remaining : std::min<long long>(config.clickWaitSeconds, remaining);
        const int waitSeconds = std::max(1, static_cast<int>(waitLimit));
        games = WaitForGame(installation, config, baseline, waitSeconds);
        if (games.empty() && attempt < config.clickRetryCount) log.Debug(L"launcher.trigger_retry", L"attempt=" + std::to_wstring(attempt));
    }
    if (games.empty()) throw BridgeError(8, "The game process did not appear after triggering the official launcher");
    log.Info(L"game.detected", L"pid=" + std::to_wstring(games.front()) + L" path=" + installation.game.wstring());

    ProcessHandle gameHandle(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, games.front()), games.front());
    std::optional<std::chrono::steady_clock::time_point> absentSince;
    auto nextHeartbeat = std::chrono::steady_clock::time_point{};
    bool launcherCloseDone = false;
    const bool immediateClose = config.closeMode == L"immediate";
    while (true) {
        DWORD waitResult = WAIT_TIMEOUT;
        if (gameHandle.process) waitResult = WaitForSingleObject(gameHandle.process, static_cast<DWORD>(config.pollMilliseconds));
        else Sleep(config.pollMilliseconds);
        auto current = ExcludeBaseline(MatchingProcesses(config.gameProcessName, installation.game), baseline);
        if (waitResult == WAIT_OBJECT_0) {
            if (current.empty()) {
                if (!launcherCloseDone) {
                    const bool closed = CloseStartedLauncher(config, installation, launcherPids, startedLauncher, log,
                        immediateClose, baseline);
                    if (closed) launcherCloseDone = true;
                }
            } else if (current.front() != gameHandle.pid) {
                log.Info(L"game.reattached", L"pid=" + std::to_wstring(current.front()) + L" tracking restarted game path=" + installation.game.wstring());
                gameHandle = ProcessHandle(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, current.front()), current.front());
            }
        }
        const bool gameRunning = !current.empty();
        if (UpdateExitDebounce(gameRunning, absentSince, std::chrono::steady_clock::now(), config.exitDebounceSeconds)) break;
        if (std::chrono::steady_clock::now() >= nextHeartbeat) {
            log.Debug(L"game.heartbeat", current.empty() ? L"game temporarily absent" : L"pid=" + std::to_wstring(current.front()));
            nextHeartbeat = std::chrono::steady_clock::now() + 60s;
        }
    }
    DWORD gameExitCode = STILL_ACTIVE;
    if (gameHandle.process) { GetExitCodeProcess(gameHandle.process, &gameExitCode); }
    if (!launcherCloseDone) {
        CloseStartedLauncher(config, installation, launcherPids, startedLauncher, log, immediateClose, baseline);
    }
    suppressor.Stop();
    const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - bridgeStarted).count();
    log.Info(L"bridge.complete", L"game exited; gameExitCode=" + (gameExitCode == STILL_ACTIVE ? L"unavailable" : std::to_wstring(gameExitCode)) +
        L" elapsedSeconds=" + std::to_wstring(elapsed) + L" debounceSeconds=" + std::to_wstring(config.exitDebounceSeconds) +
        L" closeMode=" + config.closeMode);
    return 0;
}

#ifdef SPLB_TEST_BUILD
int RunSelfTests(Logger& log) {
    int checks = 0;
    auto expect = [&](bool condition, const char* name) {
        if (!condition) throw BridgeError(30, std::string("Self-test failed: ") + name);
        ++checks;
    };
    Configuration config;
    expect(config.clickRetryCount == 1, "default single trigger");
    expect(config.closeMode == L"immediate", "default immediate close mode");
    config.updateConfirmMilliseconds = 1000;
    config.fallbackOnUiUnavailableSeconds = 2;
    const auto base = std::chrono::steady_clock::now();

    LauncherStateMachine machine(config);
    UiState ready;
    ready.uiAvailable = true;
    ready.buttonFound = true;
    ready.buttonEnabled = true;
    ready.text = L"开始游戏";
    expect(machine.Evaluate(ready, base).decision == LauncherDecision::Ready, "ready state");
    UiState disabled = ready;
    disabled.buttonEnabled = false;
    expect(machine.Evaluate(disabled, base).decision == LauncherDecision::Wait, "disabled ready waits");
    UiState update;
    update.uiAvailable = true;
    update.buttonFound = true;
    update.buttonEnabled = false;
    update.text = L"正在更新";
    expect(machine.Evaluate(update, base).decision == LauncherDecision::Wait, "update debounce starts");
    expect(machine.Evaluate(update, base + 500ms).decision == LauncherDecision::Wait, "update debounce mid");
    expect(machine.Evaluate(update, base + 1000ms).decision == LauncherDecision::UpdateRequired, "update required after confirm");
    expect(machine.Evaluate(ready, base + 1100ms).decision == LauncherDecision::Ready, "ready resets update state");
    expect(machine.Evaluate(update, base + 1200ms).decision == LauncherDecision::Wait, "update timer reset after ready");
    expect(machine.Evaluate(update, base + 2300ms).decision == LauncherDecision::UpdateRequired, "update confirm repeats");

    UiState login;
    login.uiAvailable = true;
    login.buttonFound = true;
    login.buttonEnabled = true;
    login.text = L"请登录";
    expect(machine.Evaluate(login, base + 2400ms).decision == LauncherDecision::Wait, "login debounce starts");
    expect(machine.Evaluate(login, base + 3400ms).decision == LauncherDecision::LoginRequired, "login required after confirm");
    expect(machine.Evaluate(ready, base + 3500ms).decision == LauncherDecision::Ready, "ready resets login state");

    LauncherStateMachine fallbackMachine(config);
    UiState absent;
    expect(fallbackMachine.Evaluate(absent, base).decision == LauncherDecision::Wait, "ui fallback starts");
    expect(fallbackMachine.Evaluate(absent, base + 1500ms).decision == LauncherDecision::Wait, "ui fallback mid");
    expect(fallbackMachine.Evaluate(absent, base + 2000ms).decision == LauncherDecision::UiUnavailableFallback, "ui fallback reached");
    expect(fallbackMachine.Evaluate(ready, base + 2100ms).decision == LauncherDecision::Ready, "ui returns ready");
    expect(fallbackMachine.Evaluate(absent, base + 2200ms).decision == LauncherDecision::Wait, "ui fallback timer reset");

    std::optional<std::chrono::steady_clock::time_point> absentSince;
    expect(!UpdateExitDebounce(false, absentSince, base, 3), "debounce starts");
    expect(!UpdateExitDebounce(true, absentSince, base + 1s, 3), "game running resets debounce");
    expect(!absentSince.has_value(), "absent timer cleared");
    expect(!UpdateExitDebounce(false, absentSince, base + 2s, 3), "debounce restarts");
    expect(UpdateExitDebounce(false, absentSince, base + 5s, 3), "debounce elapsed");

    const std::unordered_set<DWORD> baseline{10, 20};
    const auto filtered = ExcludeBaseline({20, 30}, baseline);
    expect(filtered.size() == 1 && filtered[0] == 30, "baseline process excluded");
    const auto root = fs::temp_directory_path() / L"splb-selftest-root";
    expect(IsPathInside(root, root / L"child" / L"game.exe"), "path inside root");
    expect(!IsPathInside(root, fs::path(root.wstring() + L"2") / L"game.exe"), "similar path prefix rejected");
    std::vector<long long> v1, v2;
    expect(ParseVersionFolder(L"1.2.10.0", v1) && ParseVersionFolder(L"1.2.8.2416", v2), "version parsing");
    expect(CompareVersionParts(v1, v2) > 0, "version ordering");

    log.Info(L"selftest.passed", L"checks=" + std::to_wstring(checks));
    return 0;
}
#endif

std::wstring ChineseErrorHint(const std::string& message) {
    auto has = [&](const char* needle) { return message.find(needle) != std::string::npos; };
    if (has("Unable to restart the previous bridge instance"))
        return L"无法退出旧桥接器，请在任务管理器中结束旧桥接器后重试，并检查权限是否一致。";
    if (has("update is pending or in progress"))
        return L"检测到游戏需要更新或官方启动器正在更新，已恢复官方启动器窗口；请在其中完成更新后重新运行桥接器。";
    if (has("Login is required"))
        return L"检测到官方启动器需要登录，已恢复官方启动器窗口；请在其中完成登录后重新运行桥接器。";
    if (has("Multiple official launcher candidates") || has("Multiple game executable candidates"))
        return L"安装目录中发现多个候选启动器或游戏本体，无法确定使用哪一个；请删除多余副本或用 INI 明确指定路径。";
    if (has("no longer ready before trigger") || has("unavailable before trigger") || has("window disappeared before trigger") || has("window identity changed before trigger"))
        return L"点击开始前官方启动器状态或窗口发生变化，已恢复启动器窗口；请确认已登录且未在更新后重试。";
    if (has("Timed out waiting for the official launcher to become ready"))
        return L"等待官方启动器就绪超时，已恢复启动器窗口。请检查启动器是否在更新、校验资源或弹出提示；处理完成后重试。";
    if (has("Another bridge instance"))
        return L"此游戏已有桥接器正在运行，请等待启动完成或退出已有桥接器后重试，避免重复双击。";
    if (has("exited before its window appeared"))
        return L"官方启动器在显示窗口前退出，请手动打开官方启动器检查更新或错误提示后重试。";
    if (has("exited while waiting for the start button") || has("exited before the game started"))
        return L"等待期间官方启动器已退出，请手动打开官方启动器检查更新及错误提示后重试。";
    if (has("Unable to find the official launcher window") || has("mouse messages"))
        return L"无法找到或操作官方启动器窗口，请退出已有启动器后重试，并检查权限或启动器弹窗。";
    if (has("game process did not appear"))
        return L"已尝试点击开始游戏，但未检测到游戏进程；请在官方启动器中检查更新、登录或错误提示后重试。";
    if (has("log directory") || has("log file"))
        return L"日志写入失败，具体原因见上方信息。请检查所在目录的写入权限、磁盘空间及安全软件拦截。";
    if (has("Configuration") || has("Configured path") || has("Missing value") || has("Configuration file"))
        return L"配置或启动参数无效，请检查 INI 文件、参数值和路径范围。";
    if (has("installation") || has("executable was not found"))
        return L"未找到有效的白银之城启动器安装，请将桥接器放在启动器安装目录或启动器版本子目录内，或用 --install-root 指定目录。";
    if (has("CreateProcessW"))
        return L"无法启动官方启动器，请根据系统错误检查文件权限、安全软件拦截及游戏文件完整性。";
    if (has("terminate"))
        return L"无法关闭本次启动的官方启动器，请从系统托盘正常退出后重试。";
    return L"桥接器运行失败，请根据上方信息和日志排查，也可先手动打开官方启动器检查更新与错误提示。";
}

void ShowHelp(bool noDialog) {
    const wchar_t* text =
        L"SilverPalaceLaunchBridge 1.1.0\n\n"
        L"用法：\n"
        L"  SilverPalaceLaunchBridge.exe [--install-root <目录>] [--config <ini>] [--no-dialog]\n"
        L"  SilverPalaceLaunchBridge.exe --validate [--install-root <目录>] [--config <ini>] [--no-dialog]\n\n"
        L"将 EXE 放在官方启动器安装根目录（或任意子目录）后直接双击即可；需要管理员权限时会自动请求 UAC。\n"
        L"启动器会短暂隐藏，等待官方界面显示“开始游戏”后自动点击，并跟踪游戏进程直至退出。\n"
        L"若检测到官方启动器需要更新或登录，会恢复窗口并提示。";
    if (noDialog) return;
    MessageBoxW(nullptr, text, ProductName, MB_OK | MB_ICONINFORMATION);
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    std::optional<Logger> logger;
    Options options;
    try {
        options = ParseOptions();
        if (options.help) { ShowHelp(options.noDialog); return 0; }
#ifdef SPLB_TEST_BUILD
        if (options.selfTest) {
            logger.emplace();
            return RunSelfTests(*logger);
        }
#else
        if (!options.noElevate && !IsProcessElevated()) {
            return RunElevatedAndWait(options);
        }
#endif
        logger.emplace();
        if (!options.ignoredArguments.empty())
            logger->Info(L"arguments.ignored", L"count=" + std::to_wstring(options.ignoredArguments.size()) + L" values=" + FormatIgnoredArguments(options));
        const Configuration config = Configuration::Load(options);
        const Installation installation = ResolveInstallation(options, config);
        return Run(options, config, installation, *logger);
    } catch (const BridgeError& error) {
        const std::wstring summary = L"SilverPalaceLaunchBridge failed: " + Widen(error.what());
        try { if (logger) logger->Error(L"bridge.failure", summary + StackTrace()); } catch (...) {}
        const std::wstring dialog = summary + L"\n\n" + ChineseErrorHint(error.what()) + (logger ? L"\n\n日志：" + logger->path().wstring() : L"");
        if (!options.noDialog) MessageBoxW(nullptr, dialog.c_str(), ProductName, MB_OK | MB_ICONERROR);
        return error.code();
    } catch (const std::exception& error) {
        const std::wstring summary = L"SilverPalaceLaunchBridge failed: " + Widen(error.what());
        try { if (logger) logger->Error(L"bridge.failure", summary + StackTrace()); } catch (...) {}
        const std::wstring dialog = summary + L"\n\n" + ChineseErrorHint(error.what()) + (logger ? L"\n\n日志：" + logger->path().wstring() : L"");
        if (!options.noDialog) MessageBoxW(nullptr, dialog.c_str(), ProductName, MB_OK | MB_ICONERROR);
        return 20;
    } catch (...) {
        const std::wstring summary = L"SilverPalaceLaunchBridge failed: unknown native exception";
        try { if (logger) logger->Error(L"bridge.failure", summary + StackTrace()); } catch (...) {}
        const std::wstring dialog = summary + L"\n\n" + ChineseErrorHint("") + (logger ? L"\n\n日志：" + logger->path().wstring() : L"");
        if (!options.noDialog) MessageBoxW(nullptr, dialog.c_str(), ProductName, MB_OK | MB_ICONERROR);
        return 20;
    }
}