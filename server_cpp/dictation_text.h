#pragma once

#include <string>
#include <string_view>

namespace typevoice {

// Used before generation and on the final text. With polishing off only the
// existing technical formats (percentages, versions and ASCII units) apply.
std::string normalize_dictation(std::string_view text, bool polish);
// Repair a broken choice question in the editor input only.
std::string prepare_choices(std::string_view text);
// Extra checks for adapter-enabled dictation, including base-model retries.
bool adapter_keeps_details(std::string_view source, std::string_view draft);
// Display-only spacing for prose, never applied to source transcripts.
std::string finish_dictation(std::string_view text);

} // namespace typevoice
