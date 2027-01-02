#pragma once

#include <string>
#include <utility>
#include <vector>

namespace typevoice {

// Resolve all replacements against the original string, never their own output.
using Replacements = std::vector<std::pair<std::string, std::string>>;
struct LocalTerm {
    std::string topic;
    std::string heard;
    std::string spelling;
};
std::vector<LocalTerm> load_local_terms(const std::string& path);
std::string replace_terms(const std::string& text, const Replacements& rules);
std::string correct_terminology(const std::string& text, const std::vector<LocalTerm>& terms = {});

}  // namespace typevoice
