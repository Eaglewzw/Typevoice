#pragma once

#include "../common/correction_memory.h"
#include <nlohmann/json.hpp>
#include <sys/stat.h>
#include <cerrno>
#include <fstream>

namespace typevoice {

// Never use a comparison as history text, a correction or a training target.
// Local and Teacher used the confirmed transcript. Replay used the raw ASR
// result and must remain visible if the user later revises the transcript.
enum class ComparisonSource { Local, Teacher, Replay };

inline std::filesystem::path comparison_path(const std::string& id,
                                              ComparisonSource source = ComparisonSource::Local) {
    if (!std::getenv("HOME") || id.empty() || id.size() > 20 ||
        id.find_first_not_of("0123456789") != id.npos) return {};
    auto dir = data_directory() / (source == ComparisonSource::Teacher ? "teacher-comparisons" :
                                   source == ComparisonSource::Replay ? "raw-polish-comparisons" :
                                   "polish-comparisons");
    struct stat st{};
    if (lstat(dir.c_str(), &st) || !S_ISDIR(st.st_mode) || st.st_uid != geteuid() ||
        (st.st_mode & 0077)) return {};
    return dir / (id + ".json");
}

inline nlohmann::json read_polish_comparison(const std::string& id, const std::string& transcript,
                                            ComparisonSource source = ComparisonSource::Local) {
    if (transcript.empty()) return nullptr;
    auto path = comparison_path(id, source);
    struct stat st{};
    if (path.empty() || lstat(path.c_str(), &st) || !S_ISREG(st.st_mode) ||
        st.st_uid != geteuid() || st.st_size > 1024 * 1024) return nullptr;
    std::ifstream in(path);
    auto item = nlohmann::json::parse(in, nullptr, false);
    if (!item.is_object() || item["id"] != id || item["transcript"] != transcript ||
        !item["text"].is_string() || item["text"].get_ref<const std::string&>().empty()) return nullptr;
    const auto& status = item["status"];
    if (source == ComparisonSource::Teacher) {
        if (status != "teacher" || item["model"] != "ChatGPT") return nullptr;
    } else if (status != "applied" && status != "reviewed" && status != "protected") return nullptr;
    if (source == ComparisonSource::Replay && item["input"] != "raw_text") return nullptr;
    return {{"text", item["text"]}, {"status", status}};
}

inline bool remove_polish_comparison(const std::string& id, ComparisonSource source = ComparisonSource::Local) {
    auto path = comparison_path(id, source);
    return path.empty() || unlink(path.c_str()) == 0 || errno == ENOENT;
}

} // namespace typevoice
