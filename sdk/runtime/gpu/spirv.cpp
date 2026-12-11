// HLSL to SPIR-V for the Vulkan renderer, with DXC's libdxcompiler.so beside the exe
#include "gpu/spirv.h"

#include <dlfcn.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <vector>

#include "app/app.h"
#include "dxc/dxcapi.h"

namespace gpu {

namespace {

// bumped when the compiler's options or the register to binding mapping change, so older modules are not used
constexpr uint32_t kCacheVersion = 1;

uint64_t Fnv(const void* p, size_t n, uint64_t h = 1469598103934665603ull) {
    const auto* b = static_cast<const uint8_t*>(p);
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

std::filesystem::path CacheDir() { return app::ExeDir() / "shadercache"; }

// DXC takes a whole second for a title's shaders on a small laptop: the modules saved by earlier runs are loaded
// before the compiler is asked, which is what keeps a fresh level smooth
std::filesystem::path CachePath(uint64_t hash) {
    char name[40];
    std::snprintf(name, sizeof(name), "%016llx_%u.spv", (unsigned long long)hash, kCacheVersion);
    return CacheDir() / name;
}

std::mutex cache_lock;

bool LoadCached(uint64_t hash, std::vector<uint8_t>& bytes) {
    std::lock_guard lock(cache_lock);
    std::ifstream f(CachePath(hash), std::ios::binary | std::ios::ate);
    if (!f) return false;
    auto size = std::streamsize(f.tellg());
    if (size <= 0 || size % 4) return false;
    f.seekg(0);
    bytes.resize(size_t(size));
    return bool(f.read(reinterpret_cast<char*>(bytes.data()), size));
}

void StoreCached(uint64_t hash, const std::vector<uint8_t>& bytes) {
    std::lock_guard lock(cache_lock);
    std::error_code ec;
    std::filesystem::create_directories(CacheDir(), ec);
    if (ec) return;
    std::filesystem::path p = CachePath(hash), tmp = p;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return;
        f.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
        if (!f) return;
    }
    std::filesystem::rename(tmp, p, ec);
    if (ec) std::filesystem::remove(tmp, ec);
}

DxcCreateInstanceProc Dxc() {
    static DxcCreateInstanceProc create = [] {
        // the release ships the compiler beside the exe; a system wide one is the fallback
        std::string beside = (app::ExeDir() / "libdxcompiler.so").string();
        void* lib = dlopen(beside.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!lib) lib = dlopen("libdxcompiler.so", RTLD_NOW | RTLD_LOCAL);
        auto proc = lib ? reinterpret_cast<void*>(dlsym(lib, "DxcCreateInstance")) : nullptr;
        return reinterpret_cast<DxcCreateInstanceProc>(proc);
    }();
    return create;
}

std::wstring Wide(const std::string& s) { return std::wstring(s.begin(), s.end()); }

}  // namespace

BlobPtr CompileSpirv(const std::string& src, const std::string& entry, const std::string& profile,
                     std::string& errors) {
    uint64_t hash = Fnv(src.data(), src.size());
    hash = Fnv(entry.data(), entry.size(), hash);
    hash = Fnv(profile.data(), profile.size(), hash);
    if (auto code = std::make_shared<ID3DBlob>(); LoadCached(hash, code->bytes)) return code;
    // a compiler is not to be shared between threads: one per build thread
    thread_local IDxcCompiler3* compiler = nullptr;
    if (!compiler) {
        if (!Dxc() || FAILED(Dxc()(CLSID_DxcCompiler, __uuidof(IDxcCompiler3), reinterpret_cast<void**>(&compiler)))) {
            errors = "libdxcompiler.so not found";
            return nullptr;
        }
    }
    std::wstring target = Wide(profile);
    std::wstring main = Wide(entry);
    std::wstring textures = std::to_wstring(kSpirvTextureBinding);
    std::wstring samplers = std::to_wstring(kSpirvSamplerBinding);
    // HLSL 2018 reads vectors in && and ?: as the Direct3D compiler does; SV_Position.w in pixel shaders as 1 / w;
    // every module's entry point is main, whatever the HLSL calls it
    const wchar_t* args[] = {L"-spirv", L"-T", target.c_str(), L"-E", main.c_str(), L"-HV", L"2018",
                             L"-fspv-target-env=vulkan1.1", L"-fspv-entrypoint-name=main", L"-fvk-use-dx-position-w",
                             L"-fvk-b-shift", L"0", L"0", L"-fvk-t-shift", textures.c_str(), L"0",
                             L"-fvk-s-shift", samplers.c_str(), L"0"};
    DxcBuffer buf{src.data(), src.size(), DXC_CP_UTF8};
    IDxcResult* result = nullptr;
    HRESULT status = E_FAIL;
    HRESULT hr = compiler->Compile(&buf, args, UINT32(std::size(args)), nullptr, __uuidof(IDxcResult),
                                   reinterpret_cast<void**>(&result));
    if (SUCCEEDED(hr) && result) result->GetStatus(&status);
    if (FAILED(status)) {
        IDxcBlobUtf8* err = nullptr;
        if (result) result->GetOutput(DXC_OUT_ERRORS, __uuidof(IDxcBlobUtf8), reinterpret_cast<void**>(&err), nullptr);
        errors = err && err->GetStringLength() ? err->GetStringPointer() : "no compiler output";
        if (result) result->Release();
        return nullptr;
    }
    IDxcBlob* spirv = nullptr;
    result->GetOutput(DXC_OUT_OBJECT, __uuidof(IDxcBlob), reinterpret_cast<void**>(&spirv), nullptr);
    result->Release();
    if (!spirv || !spirv->GetBufferSize()) {
        errors = "no SPIR-V out";
        if (spirv) spirv->Release();
        return nullptr;
    }
    auto code = std::make_shared<ID3DBlob>();
    const auto* bytes = static_cast<const uint8_t*>(spirv->GetBufferPointer());
    code->bytes.assign(bytes, bytes + spirv->GetBufferSize());
    spirv->Release();
    StoreCached(hash, code->bytes);
    return code;
}

}  // namespace gpu
