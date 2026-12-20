#include "safetensors.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cctype>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>

namespace qwen_asr {

namespace {

// Minimal recursive-descent JSON parser sufficient for safetensors headers & index.json
struct JsonVal {
    enum Type { Null, Bool, Number, String, Array, Object } type = Null;
    double num = 0.0;
    int64_t integer = 0;
    bool boolean = false;
    std::string str;
    std::vector<JsonVal> arr;
    std::map<std::string, JsonVal> obj;
};

class JsonParser {
public:
    JsonParser(const char* data, size_t len) : p_(data), end_(data + len) {}

    bool parse(JsonVal& out) {
        skipWs();
        return parseValue(out);
    }

private:
    void skipWs() {
        while (p_ < end_ && (*p_ == ' ' || *p_ == '\t' || *p_ == '\n' || *p_ == '\r')) ++p_;
    }

    bool parseValue(JsonVal& out) {
        skipWs();
        if (p_ >= end_) return false;
        char c = *p_;
        if (c == '{') return parseObject(out);
        if (c == '[') return parseArray(out);
        if (c == '"') {
            out.type = JsonVal::String;
            return parseString(out.str);
        }
        if (c == 't' && end_ - p_ >= 4 && std::memcmp(p_, "true", 4) == 0) {
            out.type = JsonVal::Bool;
            out.boolean = true;
            p_ += 4;
            return true;
        }
        if (c == 'f' && end_ - p_ >= 5 && std::memcmp(p_, "false", 5) == 0) {
            out.type = JsonVal::Bool;
            out.boolean = false;
            p_ += 5;
            return true;
        }
        if (c == 'n' && end_ - p_ >= 4 && std::memcmp(p_, "null", 4) == 0) {
            out.type = JsonVal::Null;
            p_ += 4;
            return true;
        }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) {
            return parseNumber(out);
        }
        return false;
    }

    bool parseString(std::string& out) {
        if (p_ >= end_ || *p_ != '"') return false;
        ++p_;
        out.clear();
        while (p_ < end_) {
            char c = *p_++;
            if (c == '"') return true;
            if (c == '\\') {
                if (p_ >= end_) return false;
                char e = *p_++;
                switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        if (end_ - p_ < 4) return false;
                        unsigned code = 0;
                        for (int i = 0; i < 4; ++i) {
                            char h = *p_++;
                            code <<= 4;
                            if (h >= '0' && h <= '9') code |= (h - '0');
                            else if (h >= 'a' && h <= 'f') code |= (h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') code |= (h - 'A' + 10);
                            else return false;
                        }
                        if (code < 0x80) {
                            out.push_back(static_cast<char>(code));
                        } else if (code < 0x800) {
                            out.push_back(static_cast<char>(0xC0 | (code >> 6)));
                            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                        } else {
                            out.push_back(static_cast<char>(0xE0 | (code >> 12)));
                            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
                            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                        }
                        break;
                    }
                    default: out.push_back(e); break;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool parseNumber(JsonVal& out) {
        const char* start = p_;
        if (*p_ == '-') ++p_;
        bool is_float = false;
        while (p_ < end_ && std::isdigit(static_cast<unsigned char>(*p_))) ++p_;
        if (p_ < end_ && *p_ == '.') {
            is_float = true;
            ++p_;
            while (p_ < end_ && std::isdigit(static_cast<unsigned char>(*p_))) ++p_;
        }
        if (p_ < end_ && (*p_ == 'e' || *p_ == 'E')) {
            is_float = true;
            ++p_;
            if (p_ < end_ && (*p_ == '+' || *p_ == '-')) ++p_;
            while (p_ < end_ && std::isdigit(static_cast<unsigned char>(*p_))) ++p_;
        }
        std::string s(start, static_cast<size_t>(p_ - start));
        out.type = JsonVal::Number;
        if (is_float) {
            out.num = std::stod(s);
            out.integer = static_cast<int64_t>(out.num);
        } else {
            out.integer = std::stoll(s);
            out.num = static_cast<double>(out.integer);
        }
        return true;
    }

    bool parseArray(JsonVal& out) {
        if (*p_ != '[') return false;
        ++p_;
        out.type = JsonVal::Array;
        out.arr.clear();
        skipWs();
        if (p_ < end_ && *p_ == ']') {
            ++p_;
            return true;
        }
        while (p_ < end_) {
            JsonVal elem;
            if (!parseValue(elem)) return false;
            out.arr.push_back(std::move(elem));
            skipWs();
            if (p_ < end_ && *p_ == ',') {
                ++p_;
                continue;
            }
            if (p_ < end_ && *p_ == ']') {
                ++p_;
                return true;
            }
            return false;
        }
        return false;
    }

    bool parseObject(JsonVal& out) {
        if (*p_ != '{') return false;
        ++p_;
        out.type = JsonVal::Object;
        out.obj.clear();
        skipWs();
        if (p_ < end_ && *p_ == '}') {
            ++p_;
            return true;
        }
        while (p_ < end_) {
            skipWs();
            std::string key;
            if (!parseString(key)) return false;
            skipWs();
            if (p_ >= end_ || *p_ != ':') return false;
            ++p_;
            JsonVal val;
            if (!parseValue(val)) return false;
            out.obj.emplace(std::move(key), std::move(val));
            skipWs();
            if (p_ < end_ && *p_ == ',') {
                ++p_;
                continue;
            }
            if (p_ < end_ && *p_ == '}') {
                ++p_;
                return true;
            }
            return false;
        }
        return false;
    }

    const char* p_;
    const char* end_;
};

bool fileExists(const std::string& path) {
    struct stat st {};
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

}  // namespace

SafetensorsLoader::~SafetensorsLoader() {
    for (auto& f : files_) {
        if (f.addr && f.addr != MAP_FAILED) {
            munmap(f.addr, f.size);
        }
        if (f.fd >= 0) {
            close(f.fd);
        }
    }
}

bool SafetensorsLoader::mapFile(const std::string& path, std::string& err) {
    int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0) {
        err = "Failed to open safetensors file: " + path;
        return false;
    }
    struct stat st {};
    if (fstat(fd, &st) != 0 || st.st_size < 8) {
        close(fd);
        err = "Invalid safetensors file size: " + path;
        return false;
    }
    size_t fsize = static_cast<size_t>(st.st_size);
    void* addr = mmap(nullptr, fsize, PROT_READ, MAP_PRIVATE, fd, 0);
    if (addr == MAP_FAILED) {
        close(fd);
        err = "mmap failed for: " + path;
        return false;
    }
    files_.push_back(MappedFile{fd, addr, fsize});

    uint64_t hdr_len = 0;
    std::memcpy(&hdr_len, addr, sizeof(uint64_t));
    if (8 + hdr_len > fsize) {
        err = "Corrupted safetensors header length in: " + path;
        return false;
    }

    const char* hdr_ptr = static_cast<const char*>(addr) + 8;
    const uint8_t* data_base = static_cast<const uint8_t*>(addr) + 8 + hdr_len;

    JsonVal root;
    JsonParser parser(hdr_ptr, static_cast<size_t>(hdr_len));
    if (!parser.parse(root) || root.type != JsonVal::Object) {
        err = "Failed to parse safetensors JSON header in: " + path;
        return false;
    }

    for (const auto& kv : root.obj) {
        if (kv.first == "__metadata__") continue;
        const JsonVal& meta = kv.second;
        if (meta.type != JsonVal::Object) continue;

        TensorInfo info;
        auto it_dt = meta.obj.find("dtype");
        auto it_sh = meta.obj.find("shape");
        auto it_off = meta.obj.find("data_offsets");
        if (it_dt == meta.obj.end() || it_sh == meta.obj.end() || it_off == meta.obj.end()) {
            continue;
        }
        info.dtype = it_dt->second.str;
        for (const auto& d : it_sh->second.arr) {
            info.shape.push_back(d.integer);
        }
        if (it_off->second.arr.size() != 2) continue;
        size_t start_off = static_cast<size_t>(it_off->second.arr[0].integer);
        size_t end_off = static_cast<size_t>(it_off->second.arr[1].integer);
        if (8 + hdr_len + end_off > fsize || end_off < start_off) {
            err = "Tensor data offset out of range for: " + kv.first;
            return false;
        }
        info.data = data_base + start_off;
        info.nbytes = end_off - start_off;
        tensors_[kv.first] = std::move(info);
    }

    return true;
}

bool SafetensorsLoader::loadDir(const std::string& model_dir, std::string& err) {
    const std::string index_path = model_dir + "/model.safetensors.index.json";
    const std::string single_path = model_dir + "/model.safetensors";

    if (fileExists(index_path)) {
        std::ifstream f(index_path);
        if (!f) {
            err = "Cannot open " + index_path;
            return false;
        }
        std::ostringstream ss;
        ss << f.rdbuf();
        std::string content = ss.str();

        JsonVal root;
        JsonParser parser(content.data(), content.size());
        if (!parser.parse(root) || root.type != JsonVal::Object) {
            err = "Failed to parse " + index_path;
            return false;
        }
        auto it = root.obj.find("weight_map");
        if (it == root.obj.end() || it->second.type != JsonVal::Object) {
            err = "Missing weight_map in " + index_path;
            return false;
        }
        std::set<std::string> shard_files;
        for (const auto& kv : it->second.obj) {
            shard_files.insert(kv.second.str);
        }
        for (const auto& fn : shard_files) {
            if (!mapFile(model_dir + "/" + fn, err)) return false;
        }
        return true;
    }

    if (fileExists(single_path)) {
        return mapFile(single_path, err);
    }

    err = "No model.safetensors or model.safetensors.index.json found in " + model_dir;
    return false;
}

const TensorInfo* SafetensorsLoader::find(const std::string& name) const {
    auto it = tensors_.find(name);
    return it == tensors_.end() ? nullptr : &it->second;
}

const TensorInfo& SafetensorsLoader::require(const std::string& name) const {
    const TensorInfo* t = find(name);
    if (!t) {
        throw std::runtime_error("Missing required tensor: " + name);
    }
    return *t;
}

}  // namespace qwen_asr
