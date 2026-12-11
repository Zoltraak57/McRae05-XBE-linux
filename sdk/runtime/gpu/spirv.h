#pragma once
// HLSL to SPIR-V for the Vulkan renderer, with DXC's libdxcompiler.so beside the exe
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace gpu {

// b registers bind from 0, t registers from kSpirvTextureBinding and s registers from kSpirvSamplerBinding
constexpr uint32_t kSpirvTextureBinding = 4;
constexpr uint32_t kSpirvSamplerBinding = 8;

// the compiled shader's bytes, held as a shared blob so a stage compiled once is kept by the cache
struct ID3DBlob {
    std::vector<uint8_t> bytes;
    void* GetBufferPointer() { return bytes.data(); }
    size_t GetBufferSize() const { return bytes.size(); }
};
using BlobPtr = std::shared_ptr<ID3DBlob>;

// profile as vs_6_0; null with the compiler's errors when it fails
BlobPtr CompileSpirv(const std::string& src, const std::string& entry, const std::string& profile, std::string& errors);

}  // namespace gpu
