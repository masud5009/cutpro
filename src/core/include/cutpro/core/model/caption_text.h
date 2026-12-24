#pragma once

#include <cutpro/core/model/clip.h>
#include <cutpro/core/time/rational_time.h>

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace cutpro::core {

// The parts of `text` between ASCII whitespace.
[[nodiscard]] std::vector<std::string_view> splitWords(std::string_view text);

// Lowercase letters and digits of a word, for comparing words: "Hello," and "hello" are the same.
// Empty for pure punctuation. Case is folded for Latin, Greek and Cyrillic letters.
[[nodiscard]] std::string normalizedWord(std::string_view word);

[[nodiscard]] std::size_t countCodepoints(std::string_view text) noexcept;

// Word timings after the caption's wording changed. The timing of every word is kept when their
// number is the same; otherwise the words are spread over `duration`. Words that were keywords
// stay keywords.
[[nodiscard]] std::vector<TimedWord> wordsForEditedText(const std::vector<TimedWord>& before,
                                                        std::string_view newText,
                                                        const RationalTime& duration);

// What a caption shows on screen once its translation is taken into account.
struct ComposedCaption {
    static constexpr std::size_t kNone = static_cast<std::size_t>(-1);

    std::string text;
    std::vector<TimedWord> words;               // One per word of `text`
    std::size_t spokenWords = 0;                // Leading `words` that can be highlighted
    std::size_t translationParagraph = kNone;   // First line set in `CaptionStyle::translationLine`
};

[[nodiscard]] bool showsTranslation(const TextClipSource& source) noexcept;

// Only for sources where `showsTranslation` is true; other clips show `text` as it is.
[[nodiscard]] ComposedCaption composeCaption(const TextClipSource& source);

} // namespace cutpro::core
