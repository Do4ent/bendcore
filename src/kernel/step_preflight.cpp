#include "step_preflight.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace bendcore::kernel::detail {

namespace {

bool isTokenCharacter(unsigned char c) {
    if (std::isalnum(c) != 0) return true;
    switch (c) {
        case '_': case '#': case '$': case '&': case '(': case ')': case '*': case '+': case ',':
        case '-': case '.': case '/': case ';': case '=': case '!': case '"':
        // blanks and the characters step.lex skips: space, tab, CR, LF, NUL
        case ' ': case '\t': case '\r': case '\n': case '\0':
            return true;
        default:
            return false;
    }
}

std::string describe(unsigned char c) {
    char buf[32];
    if (c >= 0x20 && c < 0x7f) {
        std::snprintf(buf, sizeof(buf), "'%c'", c);
    } else {
        std::snprintf(buf, sizeof(buf), "byte 0x%02X", c);
    }
    return buf;
}

constexpr std::string_view kEndIso = "END-ISO";

// Piece of a ByteSource scanned at a time.
constexpr std::size_t kPreflightChunkBytes = std::size_t(1) << 20;

}  // namespace

void StepLexicalCheck::reject(unsigned char c) {
    error_ = "STEP input has an invalid character " + describe(c) + " outside strings at line " +
             std::to_string(line_) + ", column " + std::to_string(offset_ - lineStart_ + 1) +
             " (ISO 10303-21 allows only keywords, numbers, #names, .enums., \"binaries\" and "
             "( ) , ; = $ * / & ! there)";
    done_ = true;
}

void StepLexicalCheck::initial(unsigned char c) {
    if (c == '/') {
        // "/*" starts a comment; a lone '/' is a token character.
        state_ = State::Slash;
        endIso_ = 0;
        return;
    }
    if (c == '\'') {
        state_ = State::Text;
        endIso_ = 0;
        return;
    }
    // (?i:END-ISO)[0-9\-]*; : everything after it is skipped by the lexer. No character of
    // "END-ISO" occurs twice in it, so after a mismatch the match can only restart here.
    const auto up = static_cast<unsigned char>(std::toupper(c));
    if (endIso_ == static_cast<int>(kEndIso.size())) {
        if (c == ';') {
            done_ = true;
            return;
        }
        if (std::isdigit(c) == 0 && c != '-') endIso_ = up == 'E' ? 1 : 0;
    } else if (up == static_cast<unsigned char>(kEndIso[static_cast<std::size_t>(endIso_)])) {
        ++endIso_;
    } else {
        endIso_ = up == 'E' ? 1 : 0;
    }
    if (!isTokenCharacter(c)) reject(c);
}

bool StepLexicalCheck::feed(std::string_view piece) {
    for (std::size_t k = 0; k < piece.size() && !done_; ++k, ++offset_) {
        const auto c = static_cast<unsigned char>(piece[k]);
        if (c == '\n') {
            ++line_;
            lineStart_ = offset_ + 1;
            // A newline breaks "/*", "*/" and END-ISO...; and is one of the blanks allowed
            // between a closing apostrophe and the , or ) that confirms it.
            if (state_ == State::Slash) state_ = State::Initial;
            if (state_ == State::CommentStar) state_ = State::Comment;
            endIso_ = 0;
            continue;
        }
        switch (state_) {
            case State::Comment:
                // <Com>[*]+[/]: end of comment
                if (c == '*') state_ = State::CommentStar;
                break;
            case State::CommentStar:
                if (c == '/') {
                    state_ = State::Initial;
                } else if (c != '*') {
                    state_ = State::Comment;
                }
                break;
            case State::Text:
                // <Text>[']/[" "\n\r]*[\)\,]: the string ends only at an apostrophe followed by
                // blanks and a comma or a closing parenthesis; any other apostrophe is text.
                if (c == '\'') state_ = State::TextQuote;
                break;
            case State::TextQuote:
                if (c == ')' || c == ',') {
                    state_ = State::Initial;
                } else if (c != ' ' && c != '\r') {
                    state_ = c == '\'' ? State::TextQuote : State::Text;
                }
                break;
            case State::Slash:
                if (c == '*') {
                    state_ = State::Comment;
                } else {
                    state_ = State::Initial;
                    initial(c);
                }
                break;
            case State::Initial:
                initial(c);
                break;
        }
    }
    return !done_;
}

std::optional<std::string> findInvalidStepCharacter(std::string_view data) {
    StepLexicalCheck check;
    check.feed(data);
    return check.error();
}

std::optional<std::string> findInvalidStepCharacter(const ByteSource& data) {
    if (auto whole = data.contiguous()) return findInvalidStepCharacter(*whole);
    StepLexicalCheck check;
    std::string buffer(std::min(data.size(), kPreflightChunkBytes), '\0');
    for (std::size_t at = 0; at < data.size();) {
        const std::size_t n = data.read(at, buffer.data(), buffer.size());
        if (n == 0) break;
        if (!check.feed(std::string_view(buffer.data(), n))) break;
        at += n;
    }
    return check.error();
}

std::optional<std::string> stepSizeLimitMessage(std::size_t size, std::size_t maxInputBytes) {
    if (size <= maxInputBytes) return std::nullopt;
    return "STEP input of " + std::to_string(size) + " bytes exceeds the limit of " + std::to_string(maxInputBytes) +
           " bytes (StepReadOptions::maxInputBytes; the reader needs several times the file size in memory)";
}

std::optional<std::string> preflightStep(std::string_view data, std::size_t maxInputBytes) {
    if (auto tooLarge = stepSizeLimitMessage(data.size(), maxInputBytes)) return tooLarge;
    return findInvalidStepCharacter(data);
}

std::optional<std::string> preflightStep(const ByteSource& data, std::size_t maxInputBytes) {
    if (auto tooLarge = stepSizeLimitMessage(data.size(), maxInputBytes)) return tooLarge;
    return findInvalidStepCharacter(data);
}

}  // namespace bendcore::kernel::detail
