#include "platform_support.hpp"

#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#include <psapi.h>
#elif defined(__APPLE__)
#include <CommonCrypto/CommonDigest.h>
#include <mach/mach.h>
#include <mach-o/dyld.h>
#include <sys/resource.h>
#else
#include <cerrno>
#include <cstring>
#include <fstream>
#include <linux/if_alg.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <system_error>
#include <unistd.h>
#endif

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <limits>
#include <optional>
#include <sstream>
#include <streambuf>
#include <utility>

namespace q3a {
namespace {

#ifdef _WIN32
struct AlgorithmGuard {
    BCRYPT_ALG_HANDLE value = nullptr;
    ~AlgorithmGuard() {
        if (value != nullptr) {
            BCryptCloseAlgorithmProvider(value, 0);
        }
    }
};

struct HashGuard {
    BCRYPT_HASH_HANDLE value = nullptr;
    ~HashGuard() {
        if (value != nullptr) {
            BCryptDestroyHash(value);
        }
    }
};

std::string ntstatus_hex(NTSTATUS status) {
    std::ostringstream out;
    out << "0x" << std::hex << std::uppercase
        << static_cast<unsigned long>(status);
    return out.str();
}

void require_nt_success(NTSTATUS status, const char* operation) {
    if (status < 0) {
        throw std::runtime_error(std::string(operation) +
                                 " failed with NTSTATUS " +
                                 ntstatus_hex(status));
    }
}

#endif
} // namespace

namespace {
constexpr std::uint64_t kMebibyte = 1024 * 1024;

struct AvailablePhysicalMemory {
    std::uint64_t bytes = 0;
    bool measured = false;
    std::string source = "unavailable";
};

#ifdef _WIN32
AvailablePhysicalMemory available_physical_memory() {
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    if (!GlobalMemoryStatusEx(&status)) return {};
    return {status.ullAvailPhys, true, "windows-host"};
}

bool private_commit_bytes(std::uint64_t& bytes) {
    PROCESS_MEMORY_COUNTERS_EX counters{};
    counters.cb = sizeof(counters);
    if (!K32GetProcessMemoryInfo(GetCurrentProcess(),
            reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters))) {
        return false;
    }
    bytes = counters.PrivateUsage;
    return true;
}

bool process_peak_resident_memory_bytes_impl(std::uint64_t& bytes) noexcept {
    PROCESS_MEMORY_COUNTERS_EX counters{};
    counters.cb = sizeof(counters);
    if (!K32GetProcessMemoryInfo(GetCurrentProcess(),
            reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters))) {
        return false;
    }
    bytes = counters.PeakWorkingSetSize;
    return true;
}

#elif defined(__APPLE__)
AvailablePhysicalMemory available_physical_memory() {
    const auto host = mach_host_self();
    vm_statistics64_data_t statistics{};
    mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
    vm_size_t page_size = 0;
    const auto page_status = host_page_size(host, &page_size);
    const auto status = host_statistics64(host, HOST_VM_INFO64,
        reinterpret_cast<host_info64_t>(&statistics), &count);
    mach_port_deallocate(mach_task_self(), host);
    if (page_status != KERN_SUCCESS || status != KERN_SUCCESS) return {};
    return {(static_cast<std::uint64_t>(statistics.free_count) + statistics.inactive_count) * page_size,
            true, "macos-host"};
}

bool private_commit_bytes(std::uint64_t& bytes) {
    task_vm_info_data_t info{};
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&info),
                  &count) != KERN_SUCCESS || count < TASK_VM_INFO_REV1_COUNT) return false;
    bytes = info.phys_footprint;
    return true;
}

bool process_peak_resident_memory_bytes_impl(std::uint64_t& bytes) noexcept {
    struct rusage usage {};
    if (getrusage(RUSAGE_SELF, &usage) != 0 || usage.ru_maxrss < 0) return false;
    // macOS reports ru_maxrss in bytes.
    bytes = static_cast<std::uint64_t>(usage.ru_maxrss);
    return true;
}

#else
std::string unescape_mountinfo_path(std::string value) {
    const std::pair<std::string_view, char> escapes[] = {
        {"\\040", ' '}, {"\\011", '\t'}, {"\\012", '\n'}, {"\\134", '\\'}};
    for (const auto& [escape, replacement] : escapes) {
        std::size_t position = 0;
        while ((position = value.find(escape, position)) != std::string::npos) {
            value.replace(position, escape.size(), 1, replacement);
            ++position;
        }
    }
    return value;
}

bool cgroup_relative_path(const std::string& root, const std::string& path,
                          std::filesystem::path& relative) {
    if (root == "/") {
        if (path.empty() || path.front() != '/') return false;
        relative = std::filesystem::path(path.substr(1));
    } else if (path == root) {
        relative.clear();
    } else if (path.size() > root.size() && path.compare(0, root.size(), root) == 0 &&
               path[root.size()] == '/') {
        relative = std::filesystem::path(path.substr(root.size() + 1));
    } else {
        return false;
    }
    for (const auto& component : relative) {
        if (component == "." || component == "..") return false;
    }
    return true;
}

std::optional<std::pair<std::filesystem::path, std::filesystem::path>> current_cgroup_v2_directory() {
    std::ifstream cgroup_file("/proc/self/cgroup");
    std::string cgroup_path, line;
    while (std::getline(cgroup_file, line)) {
        if (line.rfind("0::", 0) == 0) {
            cgroup_path = line.substr(3);
            break;
        }
    }
    if (cgroup_path.empty()) return std::nullopt;

    std::ifstream mountinfo("/proc/self/mountinfo");
    while (std::getline(mountinfo, line)) {
        std::istringstream fields(line);
        std::vector<std::string> before_separator;
        std::string field;
        bool separator_found = false;
        while (fields >> field) {
            if (field == "-") {
                separator_found = true;
                break;
            }
            before_separator.push_back(field);
        }
        if (!separator_found || before_separator.size() < 5) continue;
        std::string filesystem_type;
        fields >> filesystem_type;
        if (filesystem_type != "cgroup2") continue;

        const auto root = unescape_mountinfo_path(before_separator[3]);
        const auto mount = std::filesystem::path(
            unescape_mountinfo_path(before_separator[4])).lexically_normal();
        std::filesystem::path relative;
        if (!cgroup_relative_path(root, cgroup_path, relative)) continue;
        return std::make_pair(mount, (mount / relative).lexically_normal());
    }
    return std::nullopt;
}

std::optional<std::uint64_t> read_unsigned_file(const std::filesystem::path& path) {
    std::ifstream file(path);
    std::string value;
    if (!(file >> value)) return std::nullopt;
    std::uint64_t result = 0;
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
    if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size()) return std::nullopt;
    return result;
}

std::optional<std::uint64_t> cgroup_v2_available_bytes() {
    static const auto mapped = current_cgroup_v2_directory();
    if (!mapped) return std::nullopt;
    const auto& [mount, current] = *mapped;
    std::optional<std::uint64_t> available;
    auto directory = current;
    for (;;) {
        std::ifstream limit_file(directory / "memory.max");
        std::string limit_text;
        if (limit_file >> limit_text && limit_text != "max") {
            std::uint64_t limit = 0;
            const auto parsed = std::from_chars(
                limit_text.data(), limit_text.data() + limit_text.size(), limit);
            const auto usage = read_unsigned_file(directory / "memory.current");
            if (parsed.ec == std::errc{} && parsed.ptr == limit_text.data() + limit_text.size() && usage) {
                const auto remaining = *usage >= limit ? 0 : limit - *usage;
                available = available ? std::min(*available, remaining) : remaining;
            }
        }
        if (directory == mount) break;
        const auto parent = directory.parent_path();
        if (parent.empty() || parent == directory || parent.string().size() < mount.string().size()) break;
        directory = parent;
    }
    return available;
}

std::optional<std::uint64_t> host_available_physical_bytes() {
    std::ifstream data("/proc/meminfo");
    std::string key, line;
    while (data >> key) {
        if (key == "MemAvailable:") {
            std::uint64_t kib = 0;
            if (!(data >> kib)) return std::nullopt;
            return kib * 1024;
        }
        std::getline(data, line);
    }
    return std::nullopt;
}

AvailablePhysicalMemory available_physical_memory() {
    const auto host_available = host_available_physical_bytes();
    const auto cgroup_available = cgroup_v2_available_bytes();
    if (host_available && cgroup_available) {
        return {std::min(*host_available, *cgroup_available), true, "linux-host-and-cgroup-v2"};
    }
    if (host_available) return {*host_available, true, "linux-host"};
    if (cgroup_available) return {*cgroup_available, true, "linux-cgroup-v2"};
    return {};
}

bool private_commit_bytes(std::uint64_t& bytes) {
    // Linux reports data/stack mappings rather than Windows private commit.
    // VmData is a conservative budget for the solver's heap allocations.
    std::ifstream data("/proc/self/status");
    std::string key, line;
    while (data >> key) {
        if (key == "VmData:") {
            std::uint64_t kib = 0;
            if (!(data >> kib)) return false;
            bytes = kib * 1024;
            return true;
        }
        std::getline(data, line);
    }
    return false;
}

bool process_peak_resident_memory_bytes_impl(std::uint64_t& bytes) noexcept {
    struct rusage usage {};
    if (getrusage(RUSAGE_SELF, &usage) != 0 || usage.ru_maxrss < 0) return false;
    // Linux reports ru_maxrss in KiB.
    const auto kib = static_cast<std::uint64_t>(usage.ru_maxrss);
    if (kib > std::numeric_limits<std::uint64_t>::max() / 1024) return false;
    bytes = kib * 1024;
    return true;
}
#endif

bool exceeds_budget(std::uint64_t used, std::uint64_t pending, std::uint64_t limit) {
    return used > limit || pending > limit - used;
}
} // namespace

bool process_peak_resident_memory_bytes(std::uint64_t& bytes) noexcept {
    return process_peak_resident_memory_bytes_impl(bytes);
}

#ifdef _WIN32
int run_utf8_command_line(int argc, wchar_t** argv, int (*entry)(int, char**)) {
    std::vector<std::string> arguments;
    std::vector<char*> pointers;
    try {
        arguments.reserve(static_cast<std::size_t>(argc));
        pointers.reserve(static_cast<std::size_t>(argc) + 1);
        for (int index = 0; index < argc; ++index) {
            const auto size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
                argv[index], -1, nullptr, 0, nullptr, nullptr);
            if (size <= 0) throw std::runtime_error("invalid UTF-16 command-line argument");

            std::string argument(static_cast<std::size_t>(size), '\0');
            if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
                    argv[index], -1, argument.data(), size, nullptr, nullptr) != size) {
                throw std::runtime_error("could not encode command-line argument as UTF-8");
            }
            argument.pop_back();
            arguments.push_back(std::move(argument));
        }
        for (auto& argument : arguments) pointers.push_back(argument.data());
        pointers.push_back(nullptr);
    } catch (const std::exception& error) {
        std::cerr << "Q3A_COMMAND_LINE_ERROR " << error.what() << '\n';
        return 2;
    }
    return entry(argc, pointers.data());
}

#endif

#ifndef _WIN32
std::filesystem::path current_executable_path() {
#ifdef __APPLE__
    std::vector<char> path(1024);
    auto size = static_cast<std::uint32_t>(path.size());
    if (_NSGetExecutablePath(path.data(), &size) != 0) {
        path.resize(size);
        if (_NSGetExecutablePath(path.data(), &size) != 0) {
            throw std::runtime_error("cannot locate the macOS executable");
        }
    }
    return std::filesystem::canonical(path.data());
#else
    return "/proc/self/exe";
#endif
}
#endif

bool can_reserve_physical_memory(std::uint64_t reservation_bytes, std::uint64_t reserve_bytes) {
    const auto available = available_physical_memory();
    return available.measured && !exceeds_budget(reserve_bytes, reservation_bytes, available.bytes);
}

MemoryBudget::MemoryBudget(std::function<void()> checkpoint, std::uint64_t private_limit_mib)
    : checkpoint_(std::move(checkpoint)) {
    const auto availability = available_physical_memory();
    const auto available = availability.bytes;
    available_at_start_ = available;
    available_memory_source_ = availability.source;
    std::uint64_t baseline = 0;
    const bool has_private_counter = private_commit_bytes(baseline);
    if (has_private_counter) private_baseline_ = baseline;
    if (availability.measured) {
        available_reserve_ = std::min(512 * kMebibyte, available / 4);
        if (has_private_counter) {
            const auto allowance = available / 2;
            host_private_limit_ = baseline + std::min(allowance,
                std::numeric_limits<std::uint64_t>::max() - baseline);
        }
    }
    private_limit_ = host_private_limit_;
    const auto apply_configured_limit = [&](std::uint64_t limit_bytes) {
        configured_private_limit_ = configured_private_limit_ == 0
            ? limit_bytes : std::min(configured_private_limit_, limit_bytes);
        private_limit_ = private_limit_ == 0
            ? limit_bytes : std::min(private_limit_, limit_bytes);
    };
    if (const auto* configured = std::getenv("Q3A_MEMORY_LIMIT_MIB")) {
        const std::string setting(configured);
        std::uint64_t limit_mib = 0;
        const auto parsed = std::from_chars(setting.data(), setting.data() + setting.size(), limit_mib);
        if (parsed.ec != std::errc{} || parsed.ptr != setting.data() + setting.size() ||
            limit_mib == 0 || limit_mib > std::numeric_limits<std::uint64_t>::max() / kMebibyte) {
            throw std::invalid_argument("Q3A_MEMORY_LIMIT_MIB must be a positive integer in MiB");
        }
        if (!has_private_counter) {
            throw std::runtime_error("cannot monitor process private memory for Q3A_MEMORY_LIMIT_MIB");
        }
        const auto limit_bytes = limit_mib * kMebibyte;
        apply_configured_limit(limit_bytes);
    }
    if (private_limit_mib != 0) {
        if (private_limit_mib > std::numeric_limits<std::uint64_t>::max() / kMebibyte) {
            throw std::invalid_argument("invalid proof job memory limit");
        }
        if (!has_private_counter) {
            throw std::runtime_error("cannot monitor process private memory for the proof job");
        }
        const auto limit_bytes = private_limit_mib * kMebibyte;
        apply_configured_limit(limit_bytes);
    }
    if (const auto* configured = std::getenv("Q3A_MEMORY_RESERVE_MIB")) {
        const std::string setting(configured);
        std::uint64_t reserve_mib = 0;
        const auto parsed = std::from_chars(
            setting.data(), setting.data() + setting.size(), reserve_mib);
        if (parsed.ec != std::errc{} || parsed.ptr != setting.data() + setting.size() ||
            reserve_mib == 0 || reserve_mib > std::numeric_limits<std::uint64_t>::max() / kMebibyte) {
            throw std::invalid_argument(
                "Q3A_MEMORY_RESERVE_MIB must be a positive integer in MiB");
        }
        if (!availability.measured) {
            throw std::runtime_error(
                "cannot monitor available physical memory for Q3A_MEMORY_RESERVE_MIB");
        }
        available_reserve_ = reserve_mib * kMebibyte;
    }
}

void MemoryBudget::check(std::uint64_t pending_bytes) const {
    if (checkpoint_) checkpoint_();
    std::uint64_t used = 0;
    if (private_limit_ != 0) {
        if (!private_commit_bytes(used)) {
            throw MemoryBudgetExceeded("process private memory measurement unavailable");
        }
        if (exceeds_budget(used, pending_bytes, private_limit_)) {
            throw MemoryBudgetExceeded("process private memory budget reached (used=" +
                std::to_string(used) + " pending=" + std::to_string(pending_bytes) +
                " limit=" + std::to_string(private_limit_) + " bytes; configured_limit=" +
                std::to_string(configured_private_limit_) + " bytes; host_limit=" +
                std::to_string(host_private_limit_) + " bytes; baseline=" +
                std::to_string(private_baseline_) + " bytes; available_at_start=" +
                std::to_string(available_at_start_) + " bytes)");
        }
    }
    if (available_reserve_ != 0) {
        const auto availability = available_physical_memory();
        const auto available = availability.bytes;
        if (!availability.measured || exceeds_budget(available_reserve_, pending_bytes, available)) {
            throw MemoryBudgetExceeded("available physical memory reserve reached (available=" +
                std::to_string(available) + " pending=" + std::to_string(pending_bytes) +
                " reserve=" + std::to_string(available_reserve_) + " bytes; effective_private_limit=" +
                std::to_string(private_limit_) + " bytes; configured_private_limit=" +
                std::to_string(configured_private_limit_) + " bytes; host_private_limit=" +
                std::to_string(host_private_limit_) + " bytes; baseline=" +
                std::to_string(private_baseline_) + " bytes; available_at_start=" +
                std::to_string(available_at_start_) + " bytes)");
        }
    }
}

namespace {
template <typename Update>
class HashOutputBuffer final : public std::streambuf {
public:
    explicit HashOutputBuffer(const Update& update) : update_(update) {
        setp(bytes_.data(), bytes_.data() + bytes_.size());
    }

protected:
    int sync() override {
        const auto count = pptr() - pbase();
        if (count != 0) update_(pbase(), static_cast<std::uint32_t>(count));
        setp(bytes_.data(), bytes_.data() + bytes_.size());
        return 0;
    }

    int_type overflow(int_type character) override {
        sync();
        if (!traits_type::eq_int_type(character, traits_type::eof())) {
            *pptr() = traits_type::to_char_type(character);
            pbump(1);
        }
        return traits_type::not_eof(character);
    }

private:
    const Update& update_;
    std::array<char, 64 * 1024> bytes_;
};

template <typename Feed>
std::string compute_sha256(Feed feed) {
#ifdef _WIN32
    AlgorithmGuard algorithm;
    require_nt_success(
        BCryptOpenAlgorithmProvider(&algorithm.value,
                                    BCRYPT_SHA256_ALGORITHM,
                                    nullptr,
                                    0),
        "BCryptOpenAlgorithmProvider(SHA-256)");

    ULONG object_length = 0;
    ULONG result_length = 0;
    require_nt_success(
        BCryptGetProperty(algorithm.value,
                          BCRYPT_OBJECT_LENGTH,
                          reinterpret_cast<PUCHAR>(&object_length),
                          sizeof(object_length),
                          &result_length,
                          0),
        "BCryptGetProperty(BCRYPT_OBJECT_LENGTH)");

    ULONG digest_length = 0;
    require_nt_success(
        BCryptGetProperty(algorithm.value,
                          BCRYPT_HASH_LENGTH,
                          reinterpret_cast<PUCHAR>(&digest_length),
                          sizeof(digest_length),
                          &result_length,
                          0),
        "BCryptGetProperty(BCRYPT_HASH_LENGTH)");

    std::vector<UCHAR> hash_object(object_length);
    std::vector<UCHAR> digest(digest_length);
    HashGuard hash;
    require_nt_success(
        BCryptCreateHash(algorithm.value,
                         &hash.value,
                         hash_object.data(),
                         object_length,
                         nullptr,
                         0,
                         0),
        "BCryptCreateHash");

    feed([&](const char* data, ULONG count) {
        require_nt_success(
            BCryptHashData(hash.value,
                           reinterpret_cast<PUCHAR>(const_cast<char*>(data)),
                           count,
                           0),
            "BCryptHashData");
    });

    require_nt_success(
        BCryptFinishHash(hash.value, digest.data(), digest_length, 0),
        "BCryptFinishHash");

#elif defined(__APPLE__)
    CC_SHA256_CTX context{};
    if (CC_SHA256_Init(&context) != 1) {
        throw std::runtime_error("cannot initialize macOS SHA-256");
    }
    feed([&](const char* data, std::uint32_t count) {
        if (CC_SHA256_Update(&context, data, count) != 1) {
            throw std::runtime_error("cannot update macOS SHA-256");
        }
    });
    std::array<unsigned char, CC_SHA256_DIGEST_LENGTH> digest{};
    if (CC_SHA256_Final(digest.data(), &context) != 1) {
        throw std::runtime_error("cannot finalize macOS SHA-256");
    }
#else
    struct Socket {
        int fd;
        ~Socket() { if (fd >= 0) close(fd); }
    };
    const auto fail = [](const char* operation) {
        throw std::system_error(errno, std::generic_category(), operation);
    };
    const Socket algorithm{socket(AF_ALG, SOCK_SEQPACKET | SOCK_CLOEXEC, 0)};
    if (algorithm.fd < 0) fail("open Linux SHA-256 socket");
    sockaddr_alg address{};
    address.salg_family = AF_ALG;
    std::memcpy(address.salg_type, "hash", sizeof("hash"));
    std::memcpy(address.salg_name, "sha256", sizeof("sha256"));
    if (bind(algorithm.fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0) {
        fail("bind Linux SHA-256");
    }
    const Socket operation{accept4(algorithm.fd, nullptr, nullptr, SOCK_CLOEXEC)};
    if (operation.fd < 0) fail("start Linux SHA-256");
    feed([&](const char* data, std::uint32_t count) {
        while (count != 0) {
            const auto chunk = std::min<std::uint32_t>(count, 64 * 1024);
            const auto sent = send(operation.fd, data, chunk, MSG_MORE | MSG_NOSIGNAL);
            if (sent < 0 && errno == EINTR) continue;
            if (sent < 0) fail("update Linux SHA-256");
            if (sent != chunk) throw std::runtime_error("short Linux SHA-256 update");
            data += chunk;
            count -= chunk;
        }
    });
    std::array<unsigned char, 32> digest{};
    ssize_t received;
    do {
        received = recv(operation.fd, digest.data(), digest.size(), 0);
    } while (received < 0 && errno == EINTR);
    if (received < 0) fail("finish Linux SHA-256");
    if (received != static_cast<ssize_t>(digest.size())) {
        throw std::runtime_error("incomplete Linux SHA-256 digest");
    }
#endif

    std::ostringstream out;
    out << std::hex << std::setfill('0') << std::nouppercase;
    for (const auto byte : digest) {
        out << std::setw(2) << static_cast<unsigned int>(byte);
    }
    return out.str();
}
} // namespace

std::string sha256_hex(std::string_view bytes) {
    return compute_sha256([&](const auto& update) {
        constexpr auto max_chunk = std::numeric_limits<std::uint32_t>::max();
        while (!bytes.empty()) {
            const auto count = std::min<std::size_t>(bytes.size(), max_chunk);
            update(bytes.data(), static_cast<std::uint32_t>(count));
            bytes.remove_prefix(count);
        }
    });
}

std::string sha256_hex(const std::vector<std::uint8_t>& bytes) {
    return sha256_hex(bytes.empty() ? std::string_view{} : std::string_view(
        reinterpret_cast<const char*>(bytes.data()), bytes.size()));
}

std::string sha256_generated(const std::function<void(std::ostream&)>& write) {
    return compute_sha256([&](const auto& update) {
        HashOutputBuffer buffer(update);
        std::ostream output(&buffer);
        output.exceptions(std::ios::failbit | std::ios::badbit);
        write(output);
        output.flush();
    });
}

std::string sha256_stream(std::istream& input) {
    return compute_sha256([&](const auto& update) {
        std::array<char, 64 * 1024> buffer;
        do {
            input.read(buffer.data(), buffer.size());
            if (input.gcount() > 0) update(buffer.data(), static_cast<std::uint32_t>(input.gcount()));
        } while (input);
        if (input.bad() || !input.eof()) {
            throw std::runtime_error("failed while reading SHA-256 input stream");
        }
    });
}

std::string sha256_stream(std::istream& input, std::uint64_t expected_bytes) {
    return compute_sha256([&](const auto& update) {
        std::array<char, 64 * 1024> buffer;
        while (expected_bytes != 0) {
            const auto count = std::min<std::uint64_t>(expected_bytes, buffer.size());
            if (!input.read(buffer.data(), static_cast<std::streamsize>(count))) {
                throw std::runtime_error("SHA-256 input ended before the declared size");
            }
            update(buffer.data(), static_cast<std::uint32_t>(count));
            expected_bytes -= count;
        }
        if (input.peek() != std::char_traits<char>::eof() || input.bad()) {
            throw std::runtime_error("SHA-256 input does not match the declared size");
        }
    });
}

} // namespace q3a
