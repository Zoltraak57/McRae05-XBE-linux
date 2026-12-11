// The recompiled game code is built on the player's PC, so a release carries none of it: xbe_recomp translates the
// xbe of GameInfo::images to C++, clang compiles that and links it into <exe>.so beside the executable, all from the
// compiler folder. The first start does this with progress on the terminal. Finished objects are kept, so a closed
// window or a crash loses only the files in progress and the next start carries on.
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include <toml++/toml.hpp>

#include "app/app.h"
#include "core/log.h"
#include "image_symbols.h"
#include "kernel/disc.h"

namespace dispatch {
bool Load(const std::filesystem::path& so);  // cpu/dispatch.cpp
}

namespace app {

namespace {

namespace fs = std::filesystem;

// an executable and the xbe recompiled into it, from GameInfo::images, with the config that names that xbe
struct Image {
    std::string exe;
    std::string xbe;
    fs::path config;
};

// the flags the runtime compiles the generated code with; the shared object imports the executable's runtime, so it is
// position independent and has no C runtime of its own
constexpr const char* kClangFlags[] = {"-std=c++20",    "-march=x86-64-v2", "-fno-strict-aliasing", "-fPIC",
                                       "-O2",           "-fvisibility=default", "-DX86_GAME_CODE", "-w"};
constexpr uint64_t kJobMemory = 512ull << 20;  // a compiler's peak on the biggest file, as the Windows build
constexpr uint64_t kDiskNeeded = 1ull << 30;   // sources, objects and the shared object, with room to spare

bool g_interactive = false;  // stderr is a terminal: progress redraws in place

fs::path CompilerDir() { return ExeDir() / "compiler"; }
fs::path WorkDir(const Image& image) { return CompilerDir() / "work" / image.exe; }
fs::path CodeSo(const Image& image) { return ExeDir() / (image.exe + ".so"); }
fs::path StampFile(const Image& image) { return WorkDir(image) / "built.txt"; }
fs::path CompileLog() { return ExeDir() / "logs" / "compile.log"; }

// a tool in the compiler folder, else the one on the PATH
std::string Tool(const char* name, const char* fallback) {
    std::error_code ec;
    if (fs::is_regular_file(CompilerDir() / name, ec)) return (CompilerDir() / name).string();
    return fallback ? fallback : "";
}

// the PATH's copy of a tool, empty when it is not there
std::string Which(const char* name) {
    const char* path = std::getenv("PATH");
    if (!path) return {};
    std::string dirs(path);
    size_t at = 0;
    while (at <= dirs.size()) {
        size_t end = dirs.find(':', at);
        if (end == std::string::npos) end = dirs.size();
        if (end > at) {
            fs::path p = fs::path(dirs.substr(at, end - at)) / name;
            std::error_code ec;
            if (fs::is_regular_file(p, ec) && access(p.c_str(), X_OK) == 0) return p.string();
        }
        at = end + 1;
    }
    return {};
}

// the config in compiler/config whose [xbe] path is this xbe; an included one has no path
fs::path ConfigFor(const std::string& xbe) {
    std::error_code ec;
    for (auto& e : fs::directory_iterator(CompilerDir() / "config", ec)) {
        try {
            toml::table t = toml::parse_file(e.path().string());
            if (fs::path(t["xbe"]["path"].value_or(std::string())).filename() == xbe) return e.path();
        } catch (const toml::parse_error&) {
        }
    }
    return {};
}

std::vector<Image> Images() {
    std::vector<Image> images;
    for (auto& [xbe, exe] : kGame.images) images.push_back({exe, xbe, ConfigFor(xbe)});
    return images;
}

// the running executable: the image's exe name is the Windows one, the Linux build may name it anything
fs::path Self() {
    std::error_code ec;
    fs::path p = fs::read_symlink("/proc/self/exe", ec);
    return ec ? ExeDir() / kGame.images.front().second : p;
}

// what a finished shared object is stamped with: the executable it imports and the xbe it was translated from
bool StampFor(const std::vector<uint8_t>& xbe, std::string& stamp) {
    std::error_code ec;
    uint64_t size = fs::file_size(Self(), ec);
    if (ec) return false;
    stamp = std::to_string(size) + " " + Sha1(xbe);
    return true;
}

// build.bat's shared object has no stamp: it is current when newer than the executable it was linked against
bool Current(const Image& image, const std::string& stamp) {
    std::error_code ec;
    fs::path so = CodeSo(image);
    if (!fs::is_regular_file(so, ec)) return false;
    std::ifstream f(StampFile(image));
    std::string line;
    if (!std::getline(f, line) || line != stamp) return false;
    return fs::last_write_time(so, ec) > fs::last_write_time(Self(), ec);
}

// an image's xbe from the game in assets: the extracted file, else the mounted disc image
bool ReadXbe(const GameFiles& game, const char* name, std::vector<uint8_t>& out) {
    if (std::string(name) == IMAGE_XBE) {
        out = game.xbe;
        return true;
    }
    std::ifstream f(game.dir / name, std::ios::binary);
    if (f) {
        out.assign(std::istreambuf_iterator<char>(f), {});
        return true;
    }
    const kernel::Disc* disc = kernel::MountedDisc();
    return disc && disc->Load(name, out);
}

// a source to compile and the object it makes
struct Job {
    fs::path source;
    fs::path object;
    uint64_t bytes = 0;
};

// starts and waits on the build's processes; ending this process ends them all
class Processes {
public:
    Processes() {
        log_ = open(CompileLog().c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    }
    ~Processes() {
        if (log_ >= 0) close(log_);
    }

    // null (0) when it did not start; its output goes to logs/compile.log
    pid_t Start(const std::vector<std::string>& argv, const fs::path& dir) {
        pid_t pid = fork();
        if (pid < 0) return 0;
        if (pid == 0) {
            if (chdir(dir.c_str()) != 0) _exit(127);
            int null = open("/dev/null", O_RDONLY);
            if (null >= 0) dup2(null, STDIN_FILENO);
            if (log_ >= 0) dup2(log_, STDOUT_FILENO), dup2(log_, STDERR_FILENO);
            std::vector<char*> args;
            for (const std::string& a : argv) args.push_back(const_cast<char*>(a.c_str()));
            args.push_back(nullptr);
            execvp(args[0], args.data());
            _exit(127);
        }
        return pid;
    }

    static bool Succeeded(pid_t pid) {
        int status = 0;
        return waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    }
    // ends the compilers still running when one fails
    static void Stop(std::vector<pid_t>& processes) {
        for (pid_t pid : processes) kill(pid, SIGTERM);
        for (pid_t pid : processes) waitpid(pid, nullptr, 0);
    }

    static bool Reap(pid_t pid, bool& ok) {  // non-blocking; true once it exited
        int status = 0;
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r != pid) return false;
        ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
        return true;
    }

private:
    int log_ = -1;
};

uint32_t PartitionCount(const Image& image) {
    try {
        toml::table t = toml::parse_file(image.config.string());
        return uint32_t(t["xbe"]["partitions"].value_or(int64_t(0)));
    } catch (const toml::parse_error&) {
        return 0;
    }
}

// the newest of what every object of an image is built from besides its own source
fs::file_time_type SharedInputsTime(const Image& image) {
    std::error_code ec;
    fs::file_time_type newest = fs::last_write_time(WorkDir(image) / "x86_recomp_shared.h", ec);
    for (auto& e : fs::recursive_directory_iterator(CompilerDir() / "include", ec))
        newest = std::max(newest, e.last_write_time(ec));
    return newest;
}

// the image's sources whose object is missing or older than what it is built from
void AddJobs(const Image& image, std::vector<Job>& jobs) {
    fs::path work = WorkDir(image);
    std::vector<std::string> names{"x86_func_mapping"};
    for (uint32_t i = 0; i < PartitionCount(image); i++) names.push_back("x86_recomp." + std::to_string(i));
    fs::file_time_type shared = SharedInputsTime(image);
    for (const std::string& name : names) {
        Job job{work / (name + ".cpp"), work / (name + ".o")};
        std::error_code ec;
        job.bytes = fs::file_size(job.source, ec);
        fs::file_time_type built = fs::last_write_time(job.object, ec);
        if (!ec && built > shared && built > fs::last_write_time(job.source, ec)) continue;
        jobs.push_back(std::move(job));
    }
}

// how many compilers to run at once: one per CPU, while each has kJobMemory (free memory counts caches the kernel
// would drop, as a compiler's allocations push them out)
size_t Slots() {
    long cpus = sysconf(_SC_NPROCESSORS_ONLN);
    uint64_t available = 0;
    FILE* f = std::fopen("/proc/meminfo", "r");
    if (f) {
        char line[128];
        while (std::fgets(line, sizeof(line), f))
            if (std::sscanf(line, "MemAvailable: %lu kB", &available) == 1) {
                available *= 1024;
                break;
            }
        std::fclose(f);
    }
    if (!available) {
        long pages = sysconf(_SC_AVPHYS_PAGES), size = sysconf(_SC_PAGESIZE);
        if (pages > 0 && size > 0) available = uint64_t(pages) * uint64_t(size);
    }
    size_t by_memory = size_t(available / kJobMemory);
    return std::clamp<size_t>(std::min<size_t>(by_memory, size_t(std::max(cpus, 1L))), 1, 8);
}

void Progress(const char* stage, uint32_t done, uint32_t total) {
    if (total)
        std::fprintf(stderr, "\r%s: %u/%u files (%u%%)%s", stage, done, total, done * 100 / total,
                     g_interactive ? "\x1b[K" : "\n");
    else
        std::fprintf(stderr, "\r%s%s", stage, g_interactive ? "\x1b[K" : "\n");
    std::fflush(stderr);
}

// xbe_recomp writes each image's C++ into its work folder, the images side by side
bool Translate(std::vector<Image>& images, const std::vector<std::vector<uint8_t>>& xbes, Processes& run) {
    std::vector<pid_t> processes;
    for (size_t i = 0; i < images.size(); i++) {
        Image& image = images[i];
        fs::path work = WorkDir(image);
        std::error_code ec;
        fs::create_directories(work, ec);
        if (ec) {
            LOGE("game code: cannot write %s", work.string().c_str());
            return false;
        }
        fs::path xbe = work / image.xbe;
        std::ofstream(xbe, std::ios::binary).write(reinterpret_cast<const char*>(xbes[i].data()), xbes[i].size());
        std::vector<std::string> argv{Tool("xbe_recomp", "xbe_recomp"), image.config.string(), xbe.string(),
                                      work.string(), "--xdk", (CompilerDir() / "xdk").string()};
        LOGI("game code: translating %s", image.xbe.c_str());
        pid_t pid = run.Start(argv, work);
        if (!pid) {
            LOGE("game code: xbe_recomp could not be started");
            return false;
        }
        processes.push_back(pid);
    }
    bool ok = true;
    for (pid_t pid : processes) ok = Processes::Succeeded(pid) && ok;
    if (!ok) LOGE("game code: translating failed, see %s", CompileLog().string().c_str());
    return ok;
}

bool Compile(std::vector<Job>& jobs, Processes& run) {
    std::sort(jobs.begin(), jobs.end(), [](const Job& a, const Job& b) { return a.bytes > b.bytes; });
    size_t slots = Slots();
    LOGR("game code: compiling %zu files, %zu at a time", jobs.size(), slots);
    std::string clang = Tool("clang++", "clang++");
    std::vector<pid_t> running;
    std::vector<const Job*> running_jobs;
    size_t next = 0;
    uint32_t done = 0;
    while (next < jobs.size() || !running.empty()) {
        for (; running.size() < slots && next < jobs.size(); next++) {
            const Job& job = jobs[next];
            std::vector<std::string> argv{clang};
            for (const char* flag : kClangFlags) argv.push_back(flag);
            argv.push_back("-I" + (CompilerDir() / "include").string());
            argv.push_back("-I" + job.source.parent_path().string());
            argv.push_back("-c");
            argv.push_back(job.source.filename().string());
            argv.push_back("-o");
            argv.push_back(job.object.filename().string() + ".tmp");
            pid_t pid = run.Start(argv, job.source.parent_path());
            if (!pid) {
                LOGE("game code: %s could not be started", clang.c_str());
                Processes::Stop(running);
                return false;
            }
            running.push_back(pid);
            running_jobs.push_back(&job);
        }
        bool any = false;
        for (size_t i = 0; i < running.size();) {
            bool ok = false;
            if (!Processes::Reap(running[i], ok)) {
                i++;
                continue;
            }
            any = true;
            const Job& job = *running_jobs[i];
            if (!ok) {
                LOGE("game code: compiling %s failed, see %s", job.source.filename().string().c_str(),
                     CompileLog().string().c_str());
                Processes::Stop(running);
                return false;
            }
            std::error_code ec;
            fs::rename(job.object.string() + ".tmp", job.object, ec);
            if (ec) {
                LOGE("game code: saving %s failed", job.object.filename().string().c_str());
                return false;
            }
            running.erase(running.begin() + i);
            running_jobs.erase(running_jobs.begin() + i);
            Progress("Compiling the game's code", ++done, uint32_t(jobs.size()));
        }
        if (!any && !running.empty()) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return true;
}

// clang links the objects into the shared object; the executable's exports satisfy its runtime calls at load time
bool Link(const Image& image, Processes& run) {
    std::string clang = Tool("clang++", "clang++");
    std::vector<std::string> argv{clang, "-shared", "-o", CodeSo(image).string()};
    argv.push_back((WorkDir(image) / "x86_func_mapping.o").string());
    for (uint32_t i = 0; i < PartitionCount(image); i++)
        argv.push_back((WorkDir(image) / ("x86_recomp." + std::to_string(i) + ".o")).string());
    pid_t pid = run.Start(argv, WorkDir(image));
    if (!pid) {
        LOGE("game code: %s could not be started", clang.c_str());
        return false;
    }
    if (!Processes::Succeeded(pid)) {
        LOGE("game code: linking %s failed, see %s", CodeSo(image).filename().string().c_str(),
             CompileLog().string().c_str());
        return false;
    }
    return true;
}

bool Build(const std::vector<Image>& images, const std::vector<std::vector<uint8_t>>& xbes, Processes& run) {
    std::vector<Image> copy = images;
    if (!Translate(copy, xbes, run)) return false;
    std::vector<Job> jobs;
    for (const Image& image : copy) AddJobs(image, jobs);
    if (!jobs.empty() && !Compile(jobs, run)) return false;
    for (const Image& image : copy)
        if (!Link(image, run)) return false;
    return true;
}

// what stops a build before it starts, for the player to fix; empty when nothing does
std::string Blocker(const std::vector<Image>& images) {
    std::error_code ec;
    if (!fs::is_regular_file(CompilerDir() / "xbe_recomp", ec))
        return "The compiler folder is missing files. Extract the whole release again, then start the game.";
    struct statvfs fs_info {};
    if (statvfs(CompilerDir().c_str(), &fs_info) == 0) {
        uint64_t free_bytes = uint64_t(fs_info.f_bavail) * uint64_t(fs_info.f_frsize);
        if (free_bytes < kDiskNeeded)
            return "The game's folder needs about 1 GB of free disk space for the first start's build.";
    }
    for (const Image& image : images) {
        if (image.config.empty())
            return "The compiler folder is missing files. Extract the whole release again, then start the game.";
        if (Tool("clang++", nullptr).empty() && Which("clang++").empty())
            return "clang++ is not installed: install clang (for example sudo apt install clang), then start the game "
                   "again.";
        fs::create_directories(WorkDir(image), ec);
        if (ec) return "The game's folder cannot be written to. Move it somewhere you can write to, such as Documents.";
    }
    return {};
}

}  // namespace

bool PrepareGameCode(const GameFiles& game) {
    // one build at a time: a second copy of the game started meanwhile waits for it, then finds the .so current
    std::error_code ec;
    fs::create_directories(CompilerDir() / "work", ec);
    int lock = open((CompilerDir() / "work" / ".lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if (lock >= 0) flock(lock, LOCK_EX);
    g_interactive = isatty(STDERR_FILENO);

    std::vector<Image> images = Images();
    std::vector<std::vector<uint8_t>> xbes;
    std::vector<Image> stale;
    std::vector<std::vector<uint8_t>> stale_xbes;
    for (const Image& image : images) {
        std::vector<uint8_t> xbe;
        if (!ReadXbe(game, image.xbe.c_str(), xbe)) {
            LOGR("game code: no %s in the game files, %s is not built", image.xbe.c_str(), image.exe.c_str());
            continue;
        }
        std::string stamp;
        if (StampFor(xbe, stamp) && Current(image, stamp)) continue;
        LOGR("game code: building %s.so", image.exe.c_str());
        stale.push_back(image);
        stale_xbes.push_back(std::move(xbe));
    }

    bool built = true;
    if (!stale.empty()) {
        std::string blocker = Blocker(stale);
        if (!blocker.empty()) {
            LOGE("game code: %s", blocker.c_str());
            std::fprintf(stderr, "%s\n", blocker.c_str());
            built = false;
        } else {
            std::fprintf(stderr, "Preparing the game's code, this takes a while the first time.\n");
            Processes run;
            built = Build(stale, stale_xbes, run);
            if (built) {
                for (size_t i = 0; i < stale.size(); i++) {
                    std::string stamp;
                    StampFor(stale_xbes[i], stamp);
                    std::ofstream(StampFile(stale[i])) << stamp << "\n";
                }
                std::fprintf(stderr, "\n");
            } else {
                std::fprintf(stderr, "\n");
            }
        }
    }
    if (lock >= 0) {
        flock(lock, LOCK_UN);
        close(lock);
    }
    if (!built) {
        std::fprintf(stderr, "The game's code could not be built, see %s.\n", CompileLog().string().c_str());
        return false;
    }
    for (const Image& image : images)
        if (image.xbe == IMAGE_XBE)
            if (dispatch::Load(CodeSo(image))) return true;
    LOGE("game code: the game's code could not be loaded, see the log in the logs folder");
    std::fprintf(stderr, "The game's code could not be loaded, see the log in the logs folder.\n");
    return false;
}

}  // namespace app
