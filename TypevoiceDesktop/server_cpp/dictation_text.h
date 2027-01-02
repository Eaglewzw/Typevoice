#pragma once

#include <string>
#include <string_view>

namespace typevoice {

// Used before generation and on the final text. With polishing off only the
// existing technical formats (percentages, versions and ASCII units) apply.
std::string normalize_dictation(std::string_view text, bool polish);
// Display-only spacing for prose, never applied to source transcripts.
std::string finish_dictation(std::string_view text);

} // namespace typevoice
