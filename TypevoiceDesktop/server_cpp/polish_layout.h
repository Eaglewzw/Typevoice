#pragma once

#include <string>
#include <string_view>

namespace typevoice {

// Adaptive is a request for a second opinion, never an output format.
enum class PolishLayout { Paragraph, Adaptive, Numbered, Requirements };
enum class RequirementExample { None, Document, Comparison, Feature, Assignment };
unsigned dictationLength(std::string_view text);
bool longDictation(std::string_view text);
bool hasSpokenNumbering(std::string_view text);
unsigned questionCount(std::string_view text);
bool numberedQuestions(std::string_view draft, unsigned expected);
RequirementExample requirementExample(std::string_view text);
PolishLayout polishLayout(std::string_view text);
bool technicalRequest(std::string_view text);
bool explicitList(std::string_view text);
bool reflectiveAlternative(std::string_view text);
bool parallelIntent(std::string_view text);
// A verbatim fallback for unambiguous spoken ordinals or a complete sequence
// of steps. It cannot create headings, infer content or reorder the source.
std::string spokenList(std::string_view text, unsigned expectedItems = 0, unsigned* found = nullptr);
std::string normalizeListFormat(std::string_view draft);
std::string fixListHeading(std::string_view draft, unsigned expectedItems);
std::string groupListContext(std::string_view draft);
std::string paragraphBreaks(std::string_view draft);
bool layoutMatches(std::string_view draft, PolishLayout layout, bool allowFragments = false,
                   unsigned expectedItems = 0);

} // namespace typevoice
