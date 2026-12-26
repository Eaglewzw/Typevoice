#pragma once
#include <nlohmann/json_fwd.hpp>
#include <string>
namespace typevoice {
struct PolisherInfo {
    int pid = 0;
    std::string model, backend;
};
PolisherInfo local_polisher();
nlohmann::json resource_usage(int server, int polisher);
} // namespace typevoice
