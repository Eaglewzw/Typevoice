#pragma once

#include "polish_layout.h"
#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace typevoice {

struct PersonaSnapshot {
    bool auto_learn = true;
    std::string keywords;        // User-edited keywords & mappings (comma/newline separated)
    std::string auto_keywords;   // Auto-mined frequent keywords
    std::string style_profile;   // Distilled or user-edited speaking style profile
    std::string app_rules;       // Per-app tone/style rules ("app => style", newline separated)
    int history_count = 0;
};

// Local personal language alignment engine:
// 1. Persists user keywords/mappings + auto-mined frequent terms + speaking style profile
// 2. Uses approved personal corrections for real-time few-shot alignment
// 3. Periodically distills speaking style & domain keywords using local Qwen3
class PersonaEngine {
public:
    using LlmCallFn = std::function<std::string(const std::string& sys_prompt,
                                                const std::string& user_prompt,
                                                int max_tokens)>;

    PersonaEngine();

    // Load history.tsv + persona files from ~/.local/share/typevoice/
    void load();

    // Build personalized polishing system prompt for the current raw ASR utterance + active app
    std::string buildSystemPrompt(const std::string& raw_text, const std::string& active_app = "",
                                  PolishLayout layout = PolishLayout::Adaptive, bool review = false) const;
    std::string adapterPrompt(const std::string& active_app) const;

    // Format spoken numbers and apply explicit dictionary replacements last.
    std::string applyUserReplacements(const std::string& text, bool polish = true) const;
    std::vector<std::string> recognitionTerms(bool automatic = true) const;

    // Record a completed utterance, update keyword frequency stats, and trigger async learn if due
    void recordUtterance(const std::string& final_text, const LlmCallFn& llm_fn);

    // Explicitly trigger style & keyword learning from recent history (blocking)
    bool learnFromHistory(const LlmCallFn& llm_fn, std::string& out_summary);

    // Trigger initial learning once if history exists but style_profile is still empty
    void maybeInitialLearnAsync(const LlmCallFn& llm_fn);

    // Get/Update persona state (for HTTP /persona API & UI sync)
    PersonaSnapshot getSnapshot() const;
    void updateUserSettings(bool auto_learn,
                            const std::string& keywords,
                            const std::string& style_profile,
                            bool style_manually_edited,
                            const std::string& app_rules = "",
                            bool update_app_rules = false);

private:
    std::string personaDir() const;
    std::string historyPath() const;
    void saveLocked() const;
    void loadHistoryLocked();
    void mineKeywordsFromTextLocked(const std::string& text);
    std::string buildAutoKeywordsStringLocked() const;

    mutable std::mutex mtx_;
    bool auto_learn_ = true;
    bool style_locked_by_user_ = false;
    std::string user_keywords_;
    std::string style_profile_;
    std::string app_rules_;
    std::string matchAppRuleLocked(const std::string& active_app) const;
    std::vector<std::string> history_texts_;
    std::unordered_map<std::string, int> term_counts_;
    std::unordered_set<std::string> mixed_names_;
    std::vector<std::string> llm_learned_keywords_;
    int new_since_learn_ = 0;
    std::atomic<bool> learning_in_progress_{false};
};

}  // namespace typevoice
