#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace qwen_asr {

struct TensorInfo {
    std::string dtype;
    std::vector<int64_t> shape;
    const void* data = nullptr;
    size_t nbytes = 0;

    int64_t numel() const {
        int64_t n = 1;
        for (int64_t d : shape) n *= d;
        return n;
    }
};

class SafetensorsLoader {
public:
    SafetensorsLoader() = default;
    ~SafetensorsLoader();

    SafetensorsLoader(const SafetensorsLoader&) = delete;
    SafetensorsLoader& operator=(const SafetensorsLoader&) = delete;

    // Load from a HuggingFace model directory (supports model.safetensors.index.json or model.safetensors)
    bool loadDir(const std::string& model_dir, std::string& err);

    const TensorInfo* find(const std::string& name) const;
    const TensorInfo& require(const std::string& name) const;
    bool has(const std::string& name) const { return find(name) != nullptr; }

private:
    struct MappedFile {
        int fd = -1;
        void* addr = nullptr;
        size_t size = 0;
    };

    bool mapFile(const std::string& path, std::string& err);

    std::vector<MappedFile> files_;
    std::unordered_map<std::string, TensorInfo> tensors_;
};

}  // namespace qwen_asr
