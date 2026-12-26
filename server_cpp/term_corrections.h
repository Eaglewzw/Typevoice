#pragma once

#include <string>
#include <utility>
#include <vector>

namespace typevoice {

// Resolve all replacements against the original string, never their own output.
using Replacements = std::vector<std::pair<std::string, std::string>>;
std::string replace_terms(const std::string& text, const Replacements& rules);
std::string correct_terminology(const std::string& text);

}  // namespace typevoice
