#include <bendcore/kernel/step_io.hpp>

#include "../../src/kernel/memory_stream.hpp"
#include "../../src/kernel/step_preflight.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <iterator>
#include <map>
#include <random>

#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <BRep_Builder.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Trsf.hxx>

using namespace bendcore::kernel;

namespace {

constexpr double kPi = 3.14159265358979323846;

std::map<SurfaceType, int> surfaceHistogram(const Shape& shape) {
    std::map<SurfaceType, int> histogram;
    for (const FaceInfo& face : TopologyIndex::build(shape).value().faces()) ++histogram[face.surface];
    return histogram;
}

Shape roundTrip(const Shape& shape, StepLengthUnit unit, std::string* text = nullptr) {
    StepWriteOptions options;
    options.fileUnit = unit;
    auto written = writeStep(shape, options);
    EXPECT_TRUE(written.ok()) << (written.ok() ? "" : written.error().message);
    if (!written.ok()) return Shape();
    if (text) *text = written.value();
    auto read = readStep(written.value());
    EXPECT_TRUE(read.ok()) << (read.ok() ? "" : read.error().message);
    return read.ok() ? read.value() : Shape();
}

}  // namespace

TEST(KernelStepIo, PrimitivesSurviveRoundTrip) {
    struct Case {
        const char* name;
        Shape shape;
        double volume;
        std::map<SurfaceType, int> surfaces;
    };
    const std::vector<Case> cases = {
        {"box", Shape(BRepPrimAPI_MakeBox(10.0, 20.0, 30.0).Shape()), 6000.0, {{SurfaceType::Plane, 6}}},
        {"cylinder", Shape(BRepPrimAPI_MakeCylinder(5.0, 20.0).Shape()), kPi * 25.0 * 20.0,
         {{SurfaceType::Plane, 2}, {SurfaceType::Cylinder, 1}}},
        {"sphere", Shape(BRepPrimAPI_MakeSphere(7.0).Shape()), 4.0 / 3.0 * kPi * 343.0, {{SurfaceType::Sphere, 1}}},
    };
    for (const Case& c : cases) {
        SCOPED_TRACE(c.name);
        const Shape restored = roundTrip(c.shape, StepLengthUnit::Millimetre);
        ASSERT_FALSE(restored.isNull());
        EXPECT_TRUE(restored.checkValidity().valid);
        EXPECT_NEAR(restored.volumeProperties().value().volume, c.volume, c.volume * 1e-6);
        EXPECT_EQ(restored.counts().faces, c.shape.counts().faces);
        EXPECT_EQ(restored.counts().solids, 1u);
        EXPECT_EQ(surfaceHistogram(restored), c.surfaces);
    }
}

TEST(KernelStepIo, FileUnitIsConvertedBackToMillimetres) {
    gp_Trsf shift;
    shift.SetTranslation(gp_Vec(100.0, 200.0, 300.0));
    const Shape box(BRepPrimAPI_MakeBox(10.0, 20.0, 30.0).Shape().Moved(TopLoc_Location(shift)));

    struct Case {
        StepLengthUnit unit;
        const char* marker;     // unit entity the file must declare
        const char* corner;     // far corner (110, 220, 330) mm written in the file unit
    };
    const std::vector<Case> cases = {
        {StepLengthUnit::Millimetre, "SI_UNIT(.MILLI.,.METRE.)", "(110.,220.,330.)"},
        {StepLengthUnit::Metre, "SI_UNIT($,.METRE.)", "(0.11,0.22,0.33)"},
        {StepLengthUnit::Inch, "'INCH'", nullptr},
    };
    for (const Case& c : cases) {
        SCOPED_TRACE(c.marker);
        std::string text;
        const Shape restored = roundTrip(box, c.unit, &text);
        ASSERT_FALSE(restored.isNull());
        EXPECT_NE(text.find(c.marker), std::string::npos);
        if (c.corner) EXPECT_NE(text.find(c.corner), std::string::npos);
        EXPECT_NEAR(restored.volumeProperties().value().volume, 6000.0, 6000.0 * 1e-6);
        const BoundingBox bbox = restored.boundingBox().value();
        EXPECT_NEAR(bbox.min[0], 100.0, 1e-5);
        EXPECT_NEAR(bbox.min[1], 200.0, 1e-5);
        EXPECT_NEAR(bbox.min[2], 300.0, 1e-5);
        EXPECT_NEAR(bbox.max[0], 110.0, 1e-5);
        EXPECT_NEAR(bbox.max[1], 220.0, 1e-5);
        EXPECT_NEAR(bbox.max[2], 330.0, 1e-5);
    }
}

TEST(KernelStepIo, CompoundOfSolidsIsReadBack) {
    gp_Trsf shift;
    shift.SetTranslation(gp_Vec(50.0, 0.0, 0.0));
    BRep_Builder builder;
    TopoDS_Compound compound;
    builder.MakeCompound(compound);
    builder.Add(compound, BRepPrimAPI_MakeBox(10.0, 10.0, 10.0).Shape());
    builder.Add(compound, BRepPrimAPI_MakeSphere(gp_Pnt(0, 0, 0), 3.0).Shape().Moved(TopLoc_Location(shift)));
    const Shape restored = roundTrip(Shape(compound), StepLengthUnit::Millimetre);
    ASSERT_FALSE(restored.isNull());
    EXPECT_EQ(restored.counts().solids, 2u);
    const double expected = 1000.0 + 4.0 / 3.0 * kPi * 27.0;
    EXPECT_NEAR(restored.volumeProperties().value().volume, expected, expected * 1e-6);
    EXPECT_NEAR(restored.boundingBox().value().max[0], 53.0, 1e-5);
}

TEST(KernelStepIo, GarbageInputIsParseError) {
    EXPECT_EQ(readStep("").error().code, ErrorCode::ParseError);
    EXPECT_EQ(readStep("definitely not a STEP file\n\x01\x02\x03").error().code, ErrorCode::ParseError);
    const char* empty =
        "ISO-10303-21;\nHEADER;\nFILE_DESCRIPTION((''),'2;1');\n"
        "FILE_NAME('x','2026-01-01T00:00:00',(''),(''),'','','');\n"
        "FILE_SCHEMA(('AUTOMOTIVE_DESIGN { 1 0 10303 214 1 1 1 1 }'));\nENDSEC;\nDATA;\nENDSEC;\n"
        "END-ISO-10303-21;\n";
    EXPECT_EQ(readStep(empty).error().code, ErrorCode::ParseError);
}

TEST(KernelStepIo, NullShapeCannotBeWritten) {
    EXPECT_EQ(writeStep(Shape()).error().code, ErrorCode::InvalidInput);
}

// ---------------------------------------------------------------- reading in pieces (ByteSource)

namespace {

// A ByteSource that is not one block of memory and returns at most `piece` bytes per read,
// like the JS buffer of the WebAssembly module (src/wasm/js_byte_source.hpp).
class PiecewiseSource final : public ByteSource {
public:
    PiecewiseSource(std::string data, std::size_t piece) : data_(std::move(data)), piece_(piece) {}
    std::size_t size() const override { return data_.size(); }
    std::size_t read(std::size_t offset, char* dst, std::size_t count) const override {
        ++reads_;
        if (offset >= data_.size()) return 0;
        const std::size_t n = std::min({count, piece_, data_.size() - offset});
        std::copy_n(data_.data() + offset, n, dst);
        return n;
    }
    std::size_t reads() const { return reads_; }

private:
    std::string data_;
    std::size_t piece_;
    mutable std::size_t reads_ = 0;
};

// The lexical check as it was before it became incremental (one pass over the whole text with
// lookahead), kept as the reference the incremental StepLexicalCheck must agree with. Returns
// the offset of the first invalid character.
std::optional<std::size_t> referenceInvalidOffset(std::string_view data) {
    auto token = [](unsigned char c) {
        if (std::isalnum(c) != 0 || c == '\0') return true;
        return std::string_view("_#$&()*+,-./;=!\" \t\r\n").find(static_cast<char>(c)) != std::string_view::npos;
    };
    auto startsWithNoCase = [&](std::size_t at, std::string_view word) {
        if (data.size() - at < word.size()) return false;
        for (std::size_t k = 0; k < word.size(); ++k)
            if (std::toupper(static_cast<unsigned char>(data[at + k])) != word[k]) return false;
        return true;
    };
    enum class State { Initial, Comment, Text };
    State state = State::Initial;
    const std::size_t n = data.size();
    for (std::size_t i = 0; i < n; ++i) {
        const auto c = static_cast<unsigned char>(data[i]);
        if (c == '\n') continue;
        switch (state) {
            case State::Comment:
                if (c == '*' && i + 1 < n && data[i + 1] == '/') {
                    state = State::Initial;
                    ++i;
                }
                break;
            case State::Text:
                if (c == '\'') {
                    std::size_t j = i + 1;
                    while (j < n && (data[j] == ' ' || data[j] == '\n' || data[j] == '\r')) ++j;
                    if (j < n && (data[j] == ')' || data[j] == ',')) state = State::Initial;
                }
                break;
            case State::Initial:
                if (c == '/' && i + 1 < n && data[i + 1] == '*') {
                    state = State::Comment;
                    ++i;
                } else if (c == '\'') {
                    state = State::Text;
                } else if (startsWithNoCase(i, "END-ISO")) {
                    std::size_t j = i + 7;
                    while (j < n && (std::isdigit(static_cast<unsigned char>(data[j])) != 0 || data[j] == '-')) ++j;
                    if (j < n && data[j] == ';') return std::nullopt;
                } else if (!token(c)) {
                    return i;
                }
                break;
        }
    }
    return std::nullopt;
}

// "line L, column C" of an offset, as the message of the check names it.
std::string positionText(std::string_view data, std::size_t offset) {
    const auto line = 1 + static_cast<std::size_t>(std::count(data.begin(), data.begin() + offset, '\n'));
    const std::size_t newline = offset == 0 ? std::string_view::npos : data.rfind('\n', offset - 1);
    const std::size_t column = newline == std::string_view::npos ? offset + 1 : offset - newline;
    return "line " + std::to_string(line) + ", column " + std::to_string(column) + " ";
}

std::optional<std::string> fedInPieces(std::string_view data, std::size_t piece) {
    detail::StepLexicalCheck check;
    for (std::size_t at = 0; at < data.size(); at += piece) {
        if (!check.feed(data.substr(at, piece))) break;
    }
    return check.error();
}

std::string stepOf(const Shape& shape) {
    auto text = writeStep(shape);
    EXPECT_TRUE(text.ok());
    return text.ok() ? text.value() : std::string();
}

}  // namespace

TEST(KernelStepIo, LexicalCheckInPiecesAgreesWithTheWholeTextReference) {
    // Random texts over the characters that drive the scanner's states (comments, strings and
    // their end rule, END-ISO...;, newlines) plus two invalid ones; every text is fed whole and
    // in pieces of 1, 2, 3, 7 and 64 bytes, so every state change falls on a piece boundary.
    const std::string alphabet = "'/*),( \n\rENDISO-0123;#a[~";
    std::mt19937 rng(20261204);
    int invalid = 0;
    for (int round = 0; round < 20000; ++round) {
        std::string text(1 + rng() % 40, ' ');
        for (char& c : text) c = alphabet[rng() % alphabet.size()];
        const std::optional<std::size_t> expected = referenceInvalidOffset(text);
        if (expected) ++invalid;
        for (std::size_t piece : {1u, 2u, 3u, 7u, 64u}) {
            const std::optional<std::string> got = fedInPieces(text, piece);
            ASSERT_EQ(got.has_value(), expected.has_value()) << "piece " << piece << ", text: " << text;
            if (expected) {
                EXPECT_NE(got->find(positionText(text, *expected)), std::string::npos)
                    << "piece " << piece << ", text: " << text << "\n" << *got;
            }
        }
    }
    // Both verdicts occur often enough for the comparison to mean something.
    EXPECT_GT(invalid, 2000);
    EXPECT_LT(invalid, 18000);
}

TEST(KernelStepIo, LexicalCheckStatesAcrossPieceBoundaries) {
    struct Case {
        const char* text;
        bool valid;
    };
    const std::vector<Case> cases = {
        {"/* [ */ A;", true},             // comment, closed by */
        {"/* [ *\n/ ] */ A;", true},      // "*\n/" does not close it, the later */ does
        {"/\n* [", false},                // a newline breaks "/*"
        {"('it''s [', 1);", true},        // doubled apostrophe inside a string
        {"('a' \r\n , [);", false},       // ' blanks , closes the string: [ is outside
        {"('a' x [', 1);", true},         // ' followed by x does not close it
        {"END-ISO-10303-21; [ ~", true},  // the lexer stops at END-ISO...;
        {"END-ISO-10303-21 [", false},    // no ';': the tail is read on
        {"EEND-ISO-1; [", true},          // the match restarts at the second E
        {"end-iso; ~", true},             // case-insensitive
        {"END-\nISO; [", false},          // a newline breaks the keyword
    };
    for (const Case& c : cases) {
        const std::string_view text = c.text;
        ASSERT_EQ(!referenceInvalidOffset(text).has_value(), c.valid) << text;
        for (std::size_t piece = 1; piece <= text.size(); ++piece) {
            EXPECT_EQ(!fedInPieces(text, piece).has_value(), c.valid) << text << " (piece " << piece << ")";
        }
    }
}

TEST(KernelStepIo, SourceStreamBufReadsAndSeeksAcrossPieces) {
    std::string text(10000, ' ');
    for (std::size_t i = 0; i < text.size(); ++i) text[i] = static_cast<char>('a' + i % 26);
    const PiecewiseSource source(text, 333);
    detail::SourceStreamBuf buffer(source, 1000);
    std::istream in(&buffer);
    const std::string all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_EQ(all, text);
    in.clear();
    in.seekg(4321);
    EXPECT_EQ(in.get(), text[4321]);
    EXPECT_EQ(in.tellg(), std::streampos(4322));
    in.seekg(-10, std::ios::end);
    std::string tail(10, '\0');
    in.read(tail.data(), 10);
    EXPECT_EQ(tail, text.substr(text.size() - 10));
    in.seekg(5, std::ios::beg);
    in.seekg(3, std::ios::cur);
    EXPECT_EQ(in.get(), text[8]);
}

TEST(KernelStepIo, ReadingFromPiecesGivesTheSameModel) {
    // Two bodies with known volume and faces, read from a source that hands out 4093 bytes at a
    // time (a prime: piece boundaries fall everywhere in the records).
    gp_Trsf shift;
    shift.SetTranslation(gp_Vec(40.0, 0.0, 0.0));
    BRep_Builder builder;
    TopoDS_Compound compound;
    builder.MakeCompound(compound);
    builder.Add(compound, BRepPrimAPI_MakeBox(10.0, 20.0, 30.0).Shape());
    builder.Add(compound, BRepPrimAPI_MakeCylinder(5.0, 20.0).Shape().Moved(TopLoc_Location(shift)));
    const std::string text = stepOf(Shape(compound));
    ASSERT_GT(text.size(), 3u * 4093u);
    const PiecewiseSource source(text, 4093);
    auto fromPieces = readStep(source);
    ASSERT_TRUE(fromPieces.ok()) << fromPieces.error().message;
    // The check and the parser each walk the text once, never as one block.
    EXPECT_GE(source.reads(), 2 * (text.size() / 4093));
    const double expected = 6000.0 + kPi * 25.0 * 20.0;
    EXPECT_NEAR(fromPieces.value().volumeProperties().value().volume, expected, expected * 1e-6);
    EXPECT_EQ(fromPieces.value().counts().solids, 2u);
    EXPECT_EQ(fromPieces.value().counts().faces, 9u);
    EXPECT_EQ(surfaceHistogram(fromPieces.value()),
              (std::map<SurfaceType, int>{{SurfaceType::Plane, 8}, {SurfaceType::Cylinder, 1}}));
    const BoundingBox box = fromPieces.value().boundingBox().value();
    EXPECT_NEAR(box.min[0], 0.0, 1e-5);
    EXPECT_NEAR(box.max[0], 45.0, 1e-5);
    EXPECT_NEAR(box.max[2], 30.0, 1e-5);
}

TEST(KernelStepIo, ErrorsFromPiecesMatchErrorsFromMemory) {
    std::string text = stepOf(Shape(BRepPrimAPI_MakeBox(100.0, 60.0, 20.0).Shape()));
    // An invalid character far from the start, so that it is in a later piece.
    const std::size_t at = text.find("VECTOR('',", text.size() / 2);
    ASSERT_NE(at, std::string::npos);
    text.insert(at + 10, "[");
    auto fromMemory = readStep(text);
    auto fromPieces = readStep(PiecewiseSource(text, 97));
    ASSERT_FALSE(fromMemory.ok());
    ASSERT_FALSE(fromPieces.ok());
    EXPECT_EQ(fromPieces.error().code, ErrorCode::ParseError);
    EXPECT_EQ(fromPieces.error().message, fromMemory.error().message);
    EXPECT_NE(fromPieces.error().message.find(positionText(text, at + 10)), std::string::npos)
        << fromPieces.error().message;

    StepReadOptions small;
    small.maxInputBytes = text.size() - 1;
    auto tooLarge = readStep(PiecewiseSource(text, 97), small);
    ASSERT_FALSE(tooLarge.ok());
    EXPECT_EQ(tooLarge.error().code, ErrorCode::InvalidInput);
    EXPECT_NE(tooLarge.error().message.find("exceeds the limit"), std::string::npos);
    EXPECT_EQ(readStep(PiecewiseSource(std::string(), 97)).error().code, ErrorCode::ParseError);
}
