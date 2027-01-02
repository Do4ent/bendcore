#pragma once

// Private helper of bendcore_kernel: checks on STEP text made before OCCT's reader sees it
// (docs/kernel/KERNEL_CORE.md, "Повреждённые файлы"; docs/kernel/OCCT_BUILD.md, раздел 6).
//
// 1. Size limit: the reader needs several times the file size in memory
//    (docs/qa/PERFORMANCE.md); a larger input is refused before any copy.
// 2. Lexical check (ISO 10303-21, clause 5): outside strings and comments an exchange
//    structure consists only of keywords, numbers, entity names (#n), enumerations (.X.),
//    binaries ("..."), and the punctuation ( ) , ; = $ * / & !. OCCT's lexer (step.lex, last
//    rule `[^)]`) turns every other character into a separate "misc" parameter instead of an
//    error; a line of 200 000 such characters makes the reader allocate more than 8 GiB.
//    The scanner follows the start conditions of step.lex exactly (comment, text string with
//    OCCT's end rule "' followed by blanks and , or )", the tail after END-ISO-10303-21;), so a
//    file OCCT reads as intended is never refused.
//
// The check runs over the text in pieces of any size (StepLexicalCheck::feed), so input that is
// not one block of memory (ByteSource, e.g. a JS buffer copied in chunks) is checked without a
// copy of the whole file; the result does not depend on where the pieces are cut.

#include <bendcore/kernel/byte_source.hpp>

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace bendcore::kernel::detail {

class StepLexicalCheck {
public:
    // Scans the next piece of the text. Returns false once a verdict is known (an invalid
    // character, or the END-ISO-10303-21; that ends what the lexer reads); further input is
    // then not needed.
    bool feed(std::string_view piece);
    // Error message (with line and column) for the first invalid character; nullopt when the
    // text fed so far has none.
    const std::optional<std::string>& error() const { return error_; }

private:
    enum class State { Initial, Slash, Comment, CommentStar, Text, TextQuote };
    void reject(unsigned char c);
    // One character in the Initial state (a '/' already resolved as not starting a comment).
    void initial(unsigned char c);

    State state_ = State::Initial;
    // Characters of "END-ISO" matched so far in the Initial state (7 = all, then the tail
    // [0-9-]* up to ';').
    int endIso_ = 0;
    bool done_ = false;
    std::size_t offset_ = 0;  // bytes before the current piece
    std::size_t line_ = 1;
    std::size_t lineStart_ = 0;  // offset of the first byte of the current line
    std::optional<std::string> error_;
};

// Error message (with line and column) for the first character that no STEP token outside a
// string or comment can contain; nullopt when there is none.
std::optional<std::string> findInvalidStepCharacter(std::string_view data);
std::optional<std::string> findInvalidStepCharacter(const ByteSource& data);

// Message of the size limit, or nullopt when `size` is within it.
std::optional<std::string> stepSizeLimitMessage(std::size_t size, std::size_t maxInputBytes);

// Size limit and lexical check together; the message is ready for Error::message.
std::optional<std::string> preflightStep(std::string_view data, std::size_t maxInputBytes);
std::optional<std::string> preflightStep(const ByteSource& data, std::size_t maxInputBytes);

}  // namespace bendcore::kernel::detail
