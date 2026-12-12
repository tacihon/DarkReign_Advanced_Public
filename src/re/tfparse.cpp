#include "tfparse.h"
#include "dk_globals.h"
#include "dk_data.h"
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>
#include "debug.h"
#include "error.h"
#include "tlog.h"

#include "genllist.h"
#include "packman.h"
#include "str.h"

#include <cstdarg>
#ifdef _WIN32
#include <intrin.h>

struct _iobuf;
#else
#include "dk_platform_posix.h"
#endif

namespace dk {
namespace {

using Word = std::int32_t;
using Size = std::uint32_t;
using Parser = TextfileParser;
using Va = std::uintptr_t;

inline auto& parser_pack_class() noexcept { return ::dk::localization_pack_class; }
inline Word& japanese_font_mode() noexcept { return reinterpret_cast<Word&>(::dk::g_latin_fonts); }
inline auto& tf_error_site_line() noexcept { return reinterpret_cast<Word&>(::dk::g_parser_error_line); }
inline auto& tf_error_site_file() noexcept { return ::dk::g_parser_error_file; }
inline const char*& error_file() noexcept { return ::dk::g_error_file; }
inline Word& error_line() noexcept { return reinterpret_cast<Word&>(::dk::g_error_line); }
inline const char*& log_file() noexcept { return ::dk::g_trace_file; }
inline Word& log_line() noexcept { return reinterpret_cast<Word&>(::dk::g_trace_line); }
#ifdef _WIN32
char* error_arguments_storage{};
inline auto& error_arguments() noexcept { return error_arguments_storage; }
#endif

struct NativeStat {
    Word device;
    std::uint16_t inode, mode;
    std::int16_t links, uid, gid;
    Word rdev;
    Size size;
    Word accessed, modified, created;
};


constexpr Word previous(Word value) {
    return static_cast<Word>(static_cast<Size>(value) - 1U);
}


struct Delimiter {
    const char* text;
    const char* missing;
};
constexpr Delimiter argument_begin{original_data::str_005D7230, original_data::str_005D7234};
constexpr Delimiter argument_end{original_data::str_005D7238, original_data::str_005D723C};
constexpr Delimiter block_begin{original_data::str_005D7240, original_data::str_005D7244};
constexpr Delimiter block_end{original_data::str_005D7248, original_data::str_005D724C};

Size length(const char* text) {
    Size size = 0;
    while (text[size] != '\0') {
        ++size;
    }
    return size;
}

void copy_bytes(void* destination, const void* source, Size size) {
#ifdef _WIN32
    __movsd(static_cast<unsigned long*>(destination), static_cast<const unsigned long*>(source), size / 4U);
    const auto done = size & ~3U;
    __movsb(static_cast<unsigned char*>(destination) + done,
            static_cast<const unsigned char*>(source) + done, size & 3U);
#else
    std::memmove(destination, source, size);
#endif
}

void release_parser(Parser* parser) {
    dk_free(&parser->buffer);
    void* allocation = parser;
    dk_free(&allocation);
}

char advance(Parser* parser) {
    const auto next = reinterpret_cast<Va>(parser->cursor) + 1U;
    parser->cursor = reinterpret_cast<char*>(next);
    if (next > reinterpret_cast<Va>(parser->last)) {
        parser->eof = 1;
        parser->cursor = reinterpret_cast<char*>(next - 1U);
    }
    return *parser->cursor;
}

bool native_space(const Parser* parser) {
    return std::isspace(static_cast<unsigned char>(*parser->cursor)) != 0;
}

void skip_spaces(Parser* parser) {
    while (!parser->eof) {
        if (!parser->comment && !native_space(parser) && *parser->cursor != ';') {
            break;
        }
        const char current = *parser->cursor;
        if (current == '\n') {
            parser->comment = 0;
            ++parser->line;
        } else if (current == ';') {
            parser->comment = 1;
        }
        advance(parser);
    }
}

bool token_delimiter(char c) {
    return c == ')' || c == '(' || c == '}' || c == '{';
}

[[noreturn]] void expectation_error(Parser* parser, const char* expected, const char* actual) {
    tf_error_site_file() = original_data::str_005D71EC;
    tf_error_site_line() = 0x288;
    _tferr(parser, original_data::str_005D7210, expected, actual);
}

bool expect(Parser* parser, const char* expected, const char* missing) {
    char token[64];
    if (Textfile_NextToken(parser, token, sizeof(token))) {
        if (::_stricmp(token, expected) == 0) {
            return true;
        }
        expectation_error(parser, expected, token);
    } else {
        token[0] = '\0';
    }
    expectation_error(parser, missing, token);
}

bool expect_delimiter(Parser* parser, Delimiter delimiter) {
    return expect(parser, delimiter.text, delimiter.missing);
}

bool is_exact(const char* token, char value) {
    return token[0] == value && token[1] == '\0';
}

Word peek_token(Parser* parser, char* output, Word capacity) {
    Parser saved;
    copy_bytes(&saved, parser, sizeof(saved));
    const auto result = Textfile_NextToken(parser, output, capacity);
    copy_bytes(parser, &saved, sizeof(saved));
    return result;
}

void log_location(Parser* parser) {
    log_file() = original_data::str_005D72B8;
    log_line() = 0x402;
    ::dk::tlog(1, original_data::str_005D72DC, parser->filename, parser->line);
}

bool read_string(Parser* parser, char* output, Word capacity) {
    char token[1024];
    if (!Textfile_NextToken(parser, token, sizeof(token))) {
        *output = '\0';
        return false;
    }
    strmcpy(output, token, static_cast<Size>(capacity));
    if (static_cast<Word>(length(token)) > previous(capacity)) {
        log_file() = original_data::str_005D71A8;
        log_line() = 0x277;
        ::dk::tlog(2, original_data::str_005D71CC, token, output, parser->filename);
    }
    return true;
}

template<class T>
bool read_number(Parser* parser, char* token, T* output) {
    if (!Textfile_NextToken(parser, token, 64)) {
        return false;
    }
    if constexpr (sizeof(T) == sizeof(double)) {
        *output = std::atof(token);
    } else {
        *output = std::atoi(token);
    }
    return true;
}

template<class ReadValue>
Word read_array(Parser* parser, Word maximum, ReadValue read) {
    if (!expect_delimiter(parser, argument_begin)) {
        return 0;
    }
    Word count = 0;
    for (; count < maximum; ++count) {
        char token[64];
        if (peek_token(parser, token, sizeof(token)) && is_exact(token, ')')) {
            break;
        }
        if (!read(count, token)) {
            return 0;
        }
    }
    return expect_delimiter(parser, argument_end) ? count : 0;
}

template<class T, Size N>
Word read_parameters(Parser* parser, T* const (&outputs)[N]) {
    if (!expect_delimiter(parser, argument_begin)) {
        return 0;
    }
    char token[64];
    for (auto* output : outputs) {
        if (!read_number(parser, token, output)) {
            return 0;
        }
    }
    return expect_delimiter(parser, argument_end);
}

template<Size N>
Word read_named_integers(Parser* parser, const char* name, const char* missing_name,
                          const char* const (&missing_values)[N],
                         Word* const (&outputs)[N]) {
    if (!expect(parser, name, missing_name) || !expect_delimiter(parser, argument_begin)) {
        return 0;
    }
    char token[64];
    for (Size i = 0; i < N; ++i) {
        if (!read_number(parser, token, outputs[i])) {
            expectation_error(parser, missing_values[i], token);
        }
    }
    return expect_delimiter(parser, argument_end);
}

} // namespace

void Textfile_SetPackClass(const Word* pack_class) {
    if (!pack_class) {
        ::dk::Debug_Assert(
            0x18, original_data::str_005D70E0, original_data::str_005D70D8);
    }
    parser_pack_class() = pack_class;
}

Parser* Textfile_Open(const char* filename, Word packed) {
    Parser* parser;
    if (packed) {
        PackManFastFile found;
        if (!PackMan_FastFindInClass(filename, parser_pack_class(), &found)) {
            return nullptr;
        }
        parser = static_cast<Parser*>(dk_malloc(sizeof(Parser)));
        parser->size = found.size;
        parser->buffer = dk_malloc(parser->size);
        if (!PackMan_FastRead(parser->buffer, &found)) {
            const auto size = parser->size;
            release_parser(parser);
            parser = nullptr;
            error_file() = original_data::str_005D7104;
            error_line() = 0x36;
            ::dk::_error(4, original_data::str_005D7128, size, filename);
        }
    } else {
#ifdef DARKREIGN_RUNTIME_DATA
        struct stat stat{};
        const auto path = posix::ResolveAssetPath(filename, false);
        const int stat_result = ::stat(path.c_str(), &stat);
#else
        struct _stat32 stat{};
        const int stat_result = ::_stat32(filename, &stat);
#endif
        if (stat_result != 0) {
            return nullptr;
        }
        parser = static_cast<Parser*>(dk_malloc(sizeof(Parser)));
        parser->size = static_cast<Size>(stat.st_size);
        parser->buffer = dk_malloc(parser->size);
        auto* stream = reinterpret_cast<_iobuf*>(::dk::FOPEN(
            filename, original_data::str_005D7148));
        if (!stream) {
            release_parser(parser);
            return nullptr;
        }
        const auto read = std::fread(parser->buffer, 1U, parser->size, stream);
        if (read != parser->size) {
            error_file() = original_data::str_005D714C;
            error_line() = 0x4E;
            ::dk::_error(4, original_data::str_005D7170, read, parser->size, filename);
        }
        std::fclose(stream);
    }
    parser->line = 1;
    parser->cursor = static_cast<char*>(parser->buffer);
    parser->last = reinterpret_cast<char*>(reinterpret_cast<Va>(parser->buffer) + parser->size - 1U);
    parser->eof = 0;
    parser->comment = 0;
    std::strncpy(parser->filename, filename, sizeof(parser->filename) - 1);
    parser->filename[sizeof(parser->filename) - 1] = '\0';
    return parser;
}

void Textfile_Close(Parser* parser) {
    release_parser(parser);
}

char Textfile_NextChar(Parser* parser) {
    return advance(parser);
}

void Textfile_UnderscoresToSpaces(char* text) {
    if (japanese_font_mode() == 0) {
        const auto ch = static_cast<unsigned char>(*text);
        if (ch > 0x7F && (ch < 0xA0 || ch > 0xDF)) {
            return;
        }
    }
    if (*text == '_') {
        *text = ' ';
    }
}

void Textfile_SkipSpaces(Parser* parser) {
    skip_spaces(parser);
}

Word Textfile_NextToken(Parser* parser, char* output, Word capacity) {
    skip_spaces(parser);
    const auto limit = previous(capacity);
    Word size = 0;
    if (*parser->cursor == '"') {
        auto c = advance(parser);
        while (size < limit && !parser->eof && c != '"') {
            output[size++] = c;
            c = advance(parser);
        }
        output[size] = '\0';
        advance(parser);
        return 1;
    }
    while (size < limit && !parser->eof && !native_space(parser)) {
        const auto c = *parser->cursor;
        const bool delimiter = token_delimiter(c);
        if (!delimiter || size == 0) {
            output[size++] = c;
            advance(parser);
        }
        if (delimiter) {
            break;
        }
    }
    output[size] = '\0';
    return size != 0;
}

Word Textfile_PeekNextToken(Parser* parser, char* output, Word capacity) {
    return peek_token(parser, output, capacity);
}

Word Textfile_ParseIntegers(Parser* parser, Word* output, Word count) {
    return read_array(parser, count, [=](Word i, char* token) {
        return read_number(parser, token, output + i);
    });
}

Word Textfile_ParseFloats(Parser* parser, float* output, Word count) {
    return read_array(parser, count, [=](Word i, char* token) {
        double value;
        if (!read_number(parser, token, &value)) {
            return false;
        }
        const volatile double rounded = value;
        output[i] = static_cast<float>(rounded);
        return true;
    });
}

Word Textfile_ParseString(Parser* parser, char* output, Word capacity) {
    return expect_delimiter(parser, argument_begin) && read_string(parser, output, capacity) &&
           expect_delimiter(parser, argument_end);
}

Word Textfile_ParseStrings(Parser* parser, char** output, Word count, Word capacity) {
    return read_array(parser, count, [=](Word i, char*) { return read_string(parser, output[i], capacity); });
}

Word Textfile_Get0Param(Parser* parser) {
    return expect_delimiter(parser, argument_begin) && expect_delimiter(parser, argument_end);
}

Word Textfile_Get1IntParam(Parser* parser, Word* a) {
    Word* const values[]{a};
    return read_parameters(parser, values);
}

Word Textfile_Get2IntParam(Parser* parser, Word* a, Word* b) {
    Word* const values[]{a, b};
    return read_parameters(parser, values);
}

Word Textfile_Get3IntParam(Parser* parser, Word* a, Word* b, Word* c) {
    Word* const values[]{a, b, c};
    return read_parameters(parser, values);
}

Word Textfile_Get4IntParam(Parser* parser, Word* a, Word* b, Word* c, Word* d) {
    Word* const values[]{a, b, c, d};
    return read_parameters(parser, values);
}

Word Textfile_Get3DoubleParam(Parser* parser, double* a, double* b, double* c) {
    double* const values[]{a, b, c};
    return read_parameters(parser, values);
}

Word Textfile_GetIntegerList(Parser* parser, GLL* list) {
    if (!expect_delimiter(parser, block_begin)) {
        return 0;
    }
    char token[64];
    while (Textfile_NextToken(parser, token, sizeof(token)) && !is_exact(token, '}')) {
        const auto data = std::atoi(token);
        GLL_Add(list, reinterpret_cast<void*>(static_cast<std::uintptr_t>(data)));
    }
    return is_exact(token, '}');
}

Word Textfile_SpecificToken(Parser* parser, const char* expected, char* token) {
    if (!Textfile_NextToken(parser, token, 64)) {
        *token = '\0';
        return 0;
    }
    if (::_stricmp(token, expected) == 0) {
        return 1;
    }
    expectation_error(parser, expected, token);
}

Word Textfile_ExpectSpecificToken(Parser* parser, Word consumed, const char* expected) {
    if (consumed) {
        return 1;
    }
    char token[64];
    if (Textfile_NextToken(parser, token, sizeof(token))) {
        if (::_stricmp(token, expected) == 0) {
            return 1;
        }
        expectation_error(parser, expected, token);
    } else {
        *token = '\0';
    }
    if (!parser->eof) {
        expectation_error(parser, expected, token);
    }
    return 0;
}

Word Textfile_GetLong(Parser* parser, char* token, Word* output) {
    return read_number(parser, token, output);
}

Word Textfile_GetInteger(Parser* parser, char* token, Word* output) {
    return read_number(parser, token, output);
}

Word Textfile_GetDouble(Parser* parser, char* token, double* output) {
    return read_number(parser, token, output);
}

Word Textfile_GetString(Parser* parser, char* output, Word capacity) {
    return read_string(parser, output, capacity);
}

void Textfile_ExpectationError(Parser* parser, const char* expected, const char* actual) {
    expectation_error(parser, expected, actual);
}

Word Textfile_GetArgumentBegin(Parser* parser) {
    return expect_delimiter(parser, argument_begin);
}

Word Textfile_GetArgumentEnd(Parser* parser) {
    return expect_delimiter(parser, argument_end);
}

Word Textfile_GetBlockBegin(Parser* parser) {
    return expect_delimiter(parser, block_begin);
}

Word Textfile_GetBlockEnd(Parser* parser) {
    return expect_delimiter(parser, block_end);
}

Word Textfile_GetStr1Function(Parser* parser, const char* name, char* output, Word capacity) {
    if (!expect(parser, name, name) || !expect_delimiter(parser, argument_begin)) {
        return 0;
    }
    if (!read_string(parser, output, capacity)) {
        expectation_error(parser, original_data::str_005D7250, output);
    }
    return expect_delimiter(parser, argument_end);
}

Word Textfile_GetLong1Function(Parser* parser, const char* name, Word* a) {
    Word* const values[]{a};
    return read_named_integers(parser, name, original_data::str_005D7254, {original_data::str_005D7258}, values);
}

Word Textfile_GetInt1Function(Parser* parser, const char* name, Word* a) {
    Word* const values[]{a};
    return read_named_integers(parser, name, original_data::str_005D725C, {original_data::str_005D7260}, values);
}

Word Textfile_GetInt2Function(Parser* parser, const char* name, Word* a, Word* b) {
    Word* const values[]{a, b};
    return read_named_integers(parser, name, original_data::str_005D7264,
                               {original_data::str_005D7268, original_data::str_005D726C}, values);
}

Word Textfile_GetInt3Function(Parser* parser, const char* name, Word* a, Word* b, Word* c) {
    Word* const values[]{a, b, c};
    return read_named_integers(parser, name, original_data::str_005D7270,
                               {original_data::str_005D7274, original_data::str_005D7278, original_data::str_005D727C}, values);
}

Word Textfile_GetInt4Function(Parser* parser, const char* name, Word* a, Word* b, Word* c, Word* d) {
    Word* const values[]{a, b, c, d};
    return read_named_integers(parser, name, original_data::str_005D7280,
                               {original_data::str_005D7284, original_data::str_005D7288,
                                original_data::str_005D728C, original_data::str_005D7290}, values);
}

Word Textfile_GetInt5Function(Parser* parser, const char* name, Word* a, Word* b, Word* c, Word* d,
                                       Word* e) {
    Word* const values[]{a, b, c, d, e};
    return read_named_integers(parser, name, original_data::str_005D7294,
                               {original_data::str_005D7298, original_data::str_005D729C, original_data::str_005D72A0,
                                original_data::str_005D72A4, original_data::str_005D72A8}, values);
}

Word Textfile_GetStr1Int1Function(Parser* parser, const char* name, char* text, Word* number,
                                           Word capacity) {
    if (!expect(parser, name, original_data::str_005D72AC) || !expect_delimiter(parser, argument_begin)) {
        return 0;
    }
    if (!read_string(parser, text, capacity)) {
        expectation_error(parser, original_data::str_005D72B0, text);
    }
    char token[64];
    if (!read_number(parser, token, number)) {
        expectation_error(parser, original_data::str_005D72B4, token);
    }
    return expect_delimiter(parser, argument_end);
}

void Textfile_ErrorLocation(Parser* parser) {
    log_location(parser);
}

void _tferr(Parser* parser, const char* format, ...) {
    const auto register_string = &::dk::Error_RegStr;
    register_string(original_data::str_005D72FC, parser->filename);
    register_string(original_data::str_005D7308, parser->line);
    va_list args;
    va_start(args, format);
#ifdef _WIN32
    error_arguments() = args;
#endif
    char message[1024];
    std::vsprintf(message, format, args);
#ifdef _WIN32
    error_arguments() = nullptr;
#endif
    va_end(args);
    error_file() = original_data::str_005D7314;
    error_line() = 0x41E;
    ::dk::_error(2, message);
}

Word Textfile_GetFilename(Parser* parser, char* output, Word capacity) {
    char name[64];
    if (!read_string(parser, name, capacity)) {
        expectation_error(parser, original_data::str_005D7338, name);
    }
    if (length(name) >= 13U) {
        log_file() = original_data::str_005D7344;
        log_line() = 0x431;
        ::dk::tlog(2, original_data::str_005D7368, name);
        log_location(parser);
        name[12] = '\0';
    }
    copy_bytes(output, name, length(name) + 1U);
    return 1;
}

} // namespace dk
