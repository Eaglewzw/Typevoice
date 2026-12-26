#include "resource_monitor.h"
#include <nlohmann/json.hpp>
#include <unistd.h>
#include <fstream>
#include <sstream>
#include <cstdio>
#include <filesystem>

namespace typevoice {
using json = nlohmann::json;

PolisherInfo local_polisher() {
    // Read the PID published by the per-user launcher, not another user's llama process.
    const char* runtime = std::getenv("XDG_RUNTIME_DIR");
    std::string file =
        std::string(runtime ? runtime : "/tmp") + "/typevoice-polisher-" + std::to_string(getuid()) + ".info";
    PolisherInfo info;
    std::ifstream in(file);
    if (!(in >> info.pid >> info.model >> info.backend) || info.pid <= 0) return {};
    std::error_code ec;
    auto exe = std::filesystem::read_symlink("/proc/" + std::to_string(info.pid) + "/exe", ec);
    if (ec || (exe.filename() != "typevoice-polisher" && exe.filename() != "llama-server")) return {};
    return info;
}

json resource_usage(int server, int polisher) {
    json rows = json::array();
    for (int pid : {server, polisher}) {
        json row = {{"pid", 0}, {"ram", nullptr}, {"vram", nullptr}, {"shared", nullptr}};
        long long pages, rss;
        if (pid > 0 && (std::ifstream("/proc/" + std::to_string(pid) + "/statm") >> pages >> rss)) {
            row["pid"] = pid;
            row["ram"] = rss * sysconf(_SC_PAGESIZE);
        }
        rows.push_back(row);
    }
    // CUDA reports dedicated memory by PID. Linux does not expose a comparable
    // per-process shared-GPU counter. Leave unsupported measurements null.
    if (server || polisher) {
        auto* pipe = popen("timeout 2s nvidia-smi --query-compute-apps=pid,used_gpu_memory "
                           "--format=csv,noheader,nounits 2>/dev/null",
                           "r");
        if (pipe) {
            char line[256];
            while (fgets(line, sizeof(line), pipe)) {
                int pid;
                long long mib;
                if (std::sscanf(line, "%d, %lld", &pid, &mib) != 2 || pid <= 0 || mib < 0) continue;
                for (auto& row : rows)
                    if (row["pid"] == pid) {
                        auto& bytes = row["vram"];
                        bytes = (bytes.is_null() ? 0LL : bytes.get<long long>()) + mib * 1048576;
                    }
            }
            pclose(pipe);
        }
    }
    return rows;
}
} // namespace typevoice
