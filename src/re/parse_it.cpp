#include "parse_it.h"
#include "dk_globals.h"
#include "dk_data.h"
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "ai.h"
#include "error.h"
#include "tlog.h"

#include "dk_platform.h"
#include "dk_structs.h"
#include "expressn.h"
#include "linklist.h"
#include "pack.h"

#include <bit>

namespace dk {

struct IParseVariable {
    std::int32_t kind;
    char* name;
    char* data;
    std::int32_t integer;
    double real;
    IParseStructure* structure;
    std::int32_t elements;
    std::uint32_t word20;
    IParseVariable* next;
};

struct IParseField {
    std::int32_t kind;
    char* name;
    std::uint32_t size;
    IParseField* next;
};

struct IParseStructure {
    char* name;
    std::uint32_t size;
    IParseField* fields;
    IParseStructure* next;
};

struct ExpressionContext {
    std::uint32_t word00;
    IParseVariable* variables;
    std::uint32_t word08;
    IParseStructure* structures;
    C_LINKED_LIST paths;
};


namespace {

using Int = std::int32_t;
using Word = std::uint32_t;
using Byte = std::int8_t;
using NativeConditional = Int (*)(const char*, Int*, Int, IParseDomain*, Int,
                                            const Int*, const double*, const char (*)[0x50], const Int*);

inline const char*& log_file() noexcept { return ::dk::g_trace_file; }
inline Int& log_line() noexcept { return ::dk::g_trace_line; }
inline const char*& error_file() noexcept { return ::dk::g_error_file; }
inline Int& error_line() noexcept { return ::dk::g_error_line; }
#ifdef DARKREIGN_RUNTIME_DATA
inline const auto& missing_real() noexcept { return original_data::missing_real_initial; }
#else
const double missing_real_storage = original_data::missing_real_initial;
inline auto& missing_real() noexcept { return missing_real_storage; }
#endif

Int increment(Int value) {
    return std::bit_cast<Int>(static_cast<Word>(value) + 1U);
}


void report(const char* message, Int severity) {
    if (severity == 2) {
        error_file() = original_data::str_005CE8FC;
        error_line() = 0xC4;
        ::dk::_error(4, original_data::str_005CE924, message);
        return;
    }
    if (severity == 0) {
        log_file() = original_data::str_005CE894;
        log_line() = 0xBA;
        ::dk::tlog(2, original_data::str_005CE8BC, message);
    } else if (severity == 1) {
        log_file() = original_data::str_005CE8C8;
        log_line() = 0xBF;
        ::dk::tlog(1, original_data::str_005CE8F0, message);
    } else {
        log_file() = original_data::str_005CE930;
        log_line() = 0xC9;
        ::dk::tlog(4, original_data::str_005CE958, message);
    }
}

Word length(const char* text) {
    const auto* end = text;
    while (*end) ++end;
    return static_cast<Word>(end - text);
}

void copy(char* dest, const char* source, Word bytes) {
    for (Word i = 0; i < bytes; ++i) dest[i] = source[i];
}

char* duplicate(const char* source, Word allocation) {
    auto* dest = static_cast<char*>(dk_malloc(allocation));
    copy(dest, source, length(source) + 1U);
    return dest;
}

char* duplicate(const char* source) {
    return duplicate(source, length(source) + 1U);
}

char* reallocate(char* source, Word bytes) {
    return static_cast<char*>(dk_realloc(source, bytes));
}

void release(void* data) {
    dk_free(&data);
}

template<class T>
void release_field(T*& pointer) {
    // Native ReleaseFree takes the address of the owning pointer and clears it.
    if (pointer) dk_free(reinterpret_cast<void**>(&pointer));
}

bool equal(const char* left, const char* right) {
    while (*left == *right) {
        if (!*left) return true;
        ++left;
        ++right;
    }
    return false;
}

IParseVariable* find_variable(IParseDomain* domain, const char* name) {
    for (auto* node = domain->variables; node; node = node->next) {
        if (equal(name, node->name)) return node;
    }
    return nullptr;
}

IParseStructure* find_structure(IParseDomain* domain, const char* name) {
    for (auto* node = domain->structures; node; node = node->next) {
        if (equal(name, node->name)) return node;
    }
    return nullptr;
}

Int ctype_mask(Int ch, Int mask) {
    return _isctype(ch, mask);
}

Int character_type(Byte ch) {
    if (ctype_mask(ch, 0x107) || ch == '.' || ch == '_') return 1;
    if (ctype_mask(ch, 8)) return 0;
    return ctype_mask(ch, 0x117) && ch != '\r' ? 2 : 0;
}

IParseField* allocate_field(Int kind, const char* name) {
    auto* field = static_cast<IParseField*>(dk_malloc(sizeof(IParseField)));
    field->name = duplicate(name);
    field->kind = kind;
    field->next = nullptr;
    return field;
}

void append_field(IParseStructure* structure, IParseField* field, Word size) {
    structure->size += size;
    field->size = size;
    auto** link = &structure->fields;
    while (*link) link = &(*link)->next;
    *link = field;
}

void skip_field_declaration(Int* position, const char (*tokens)[0x50]) {
    const char* name;
    do {
        name = tokens[*position];
        *position = increment(*position);
    } while (!equal(name, original_data::str_005CEA7C));
}

IParseVariable* allocate_variable(Int kind, const char* name) {
    auto* variable = static_cast<IParseVariable*>(dk_malloc(sizeof(IParseVariable)));
    variable->name = duplicate(name);
    variable->kind = kind;
    variable->structure = nullptr;
    variable->data = nullptr;
    variable->word20 = 0;
    variable->next = nullptr;
    variable->elements = 0;
    return variable;
}

void prepend(IParseDomain* domain, IParseVariable* variable) {
    variable->next = domain->variables;
    const auto old = domain->word00;
    domain->variables = variable;
    domain->word00 = old + 1U;
}

void assign_quoted(IParseVariable* variable, const char* token) {
    std::strncpy(variable->data, token + 1, length(token) - 2U);
    variable->data[length(token) - 2U] = '\0';
}

void release_structure(IParseStructure* structure) {
    release_field(structure->name);
    if (auto* field = structure->fields) {
        IParse_Trash_Field_Definitions(field->next);
        release_field(field->name);
        release(field);
    }
    release(structure);
}

template<class T>
T load_field(const void* field) {
    T value;
    auto* out = reinterpret_cast<unsigned char*>(&value);
    const auto* in = static_cast<const unsigned char*>(field);
    for (std::size_t i = 0; i < sizeof(value); ++i) out[i] = in[i];
    return value;
}

template<class T>
double load_real_field(const void* field, Int* status) {
    const double value = load_field<T>(field);
    *status = 0;
    return value;
}

double load_missing_field(Int* status) {
    const double value = missing_real();
    *status = -1;
    return value;
}

char* termination_string(Int kind, char* output) {
    constexpr const char* strings[] = {
        original_data::str_005CEABC, original_data::str_005CEAD8, original_data::str_005CEAB4,
        original_data::str_005CEAC0, original_data::str_005CEAD8, original_data::str_005CEAD8,
        original_data::str_005CEAD0, original_data::str_005CEAD4, original_data::str_005CEACC,
        original_data::str_005CEAD8, original_data::str_005CEAD8, original_data::str_005CEAB8,
    };
    const auto index = static_cast<Word>(kind) - 5U;
    const auto* suffix = index < 12 ? strings[index] : original_data::str_005CEAD8;
    copy(output, suffix, index == 3 ? 10U : index == 0 ? 3U : 2U);
    return output;
}

} // namespace

void IParse_Report(const char* message, Int severity) {
    report(message, severity);
}

void* IParse_Get_Runtime_Struct_Field(IParseDomain* domain, const char* name) {
    auto* text = duplicate(name);
    IParse_Save_Only_Alpha_Numeric(&text, IParse_Is_OK_Char_Not_Float);
    Int count = 0;
    Int integers[30]{};
    double reals[30]{};
    char tokens[30][0x50]{};
    Int kinds[30]{};
    IParse_Parse_New_Command(text, &count, integers, reals, tokens, kinds);
    auto* variable = find_variable(domain, tokens[0]);
    if (variable) {
        Word offset = variable->structure->size * static_cast<Word>(integers[2]);
        for (auto* field = variable->structure->fields; field; field = field->next) {
            if (equal(field->name, tokens[5])) {
                release(text);
                return reinterpret_cast<void*>(reinterpret_cast<std::uintptr_t>(variable->data) + offset);
            }
            offset += field->size;
        }
    }
    release(text);
    return nullptr;
}

std::int32_t IParse_Is_OK_Char_Not_Float(Byte ch) {
    if (ctype_mask(static_cast<std::uint8_t>(ch), 0x107)) return 1;
    switch (ch) {
    case ';': case '"': case '{': case '}': case '\'': case '=': case '!':
    case '<': case '>': case '.': case ',': case '(': case ')': case '[':
    case ']': case '*': case '^': case '+': case '/': case '-': case '#':
        return 2;
    default:
        return ch == '_';
    }
}

void IParse_Save_Only_Alpha_Numeric(char** source, IParseCharacterClass classify) {
    Word size = 0;
    auto* out = static_cast<char*>(dk_malloc(1));
    out[0] = '\0';
    auto append = [&](char ch, const char* message, bool direct) {
        out[size++] = ch;
        out = reallocate(out, size + 1U);
        if (!out) {
            if (direct) IParse_Report(message, 1);
            else report(message, 1);
        }
    };
    auto after_word = [&] { return size != 0 && out[size - 1U] != ' '; };
    for (Word index = 0; (*source)[index]; ++index) {
        const auto kind = classify(static_cast<Byte>((*source)[index]));
        const char ch = (*source)[index];
        if (kind == 1) {
            if (ch != ' ' || after_word()) append(ch, original_data::str_005CE9B0, true);
        } else if (kind == 2 && ch == '"') {
            append(ch, original_data::str_005CE9C4, true);
            ++index;
            while ((*source)[index] && (*source)[index] != '"') {
                append((*source)[index], original_data::str_005CE9C4, false);
                ++index;
            }
            if ((*source)[index] == '"') append('"', original_data::str_005CE9C4, true);
        } else if (kind == 2) {
            if (after_word()) append(' ', original_data::str_005CE9B0, true);
            if ((*source)[index] != ' ' || size != 0) {
                if ((*source)[index] != ' ' || after_word()) append((*source)[index], original_data::str_005CE9B0, false);
                if (after_word()) append(' ', original_data::str_005CE9B0, true);
            }
        } else if (after_word()) {
            append(' ', original_data::str_005CE9B0, true);
        }
    }
    out = reallocate(out, size + 1U);
    out[size] = '\0';
    auto* old = *source;
    *source = out;
    release(old);
}

void IParse_Parse_New_Command(const char* source, Int* count, Int* integers,
                                        double* reals, char (*tokens)[0x50], Int* kinds) {
    *count = 0;
    while (*source) {
        auto* out = tokens[*count];
        if (*source == ' ') ++source;
        Int kind = 4;
        Int numeric = 0;
        if (ctype_mask(static_cast<std::uint8_t>(*source), 4)) {
            kind = numeric = 1;
        }
        if (*source == '"') {
            *out++ = *source++;
            while (*source && *source != '"') *out++ = *source++;
            if (*source == '"') *out++ = *source++;
        } else {
            while (character_type(static_cast<Byte>(*source))) {
                const char ch = *source;
                if (!ctype_mask(static_cast<std::uint8_t>(ch), 4) && ch != '.') {
                    numeric = -1;
                    kind = 4;
                }
                if (numeric != -1 && ch == '.') {
                    if (kind == 3) {
                        numeric = -1;
                        kind = 4;
                    } else {
                        kind = 3;
                    }
                }
                *out++ = *source++;
            }
        }
        *out = '\0';
        if (*source) ++source;
        if (kind == 1) {
            integers[*count] = std::atoi(tokens[*count]);
            volatile double converted = static_cast<double>(integers[*count]);
            reals[*count] = converted;
        } else {
            integers[*count] = -1;
        }
        reals[*count] = kind == 3 ? std::atof(tokens[*count]) : -1.0;
        kinds[*count] = kind;
        *count = increment(*count);
    }
}

IParseDomain* IParse_New_Domain() {
    auto* domain = static_cast<IParseDomain*>(dk_malloc(sizeof(IParseDomain)));
    domain->word00 = 0;
    domain->variables = nullptr;
    domain->word08 = 0;
    domain->structures = nullptr;
    C_Linked_List_Init(&domain->paths);
    return domain;
}

std::int32_t IParse_Parse_File(const char* filename, IParseDomain* domain) {
#ifdef DARKREIGN_RUNTIME_DATA
    const auto open = &posix::OpenAsset;
#else
    const auto open = &std::fopen;
#endif
    PackStream* stream = nullptr;
    for (Int i = 0; i < domain->paths.count && !stream; ++i) {
        const auto* path = static_cast<const char*>(C_Linked_List_Return_Data_By_Number(&domain->paths, i));
        char full_path[0x100];
        std::sprintf(full_path, original_data::str_005CEB78, path, filename);
        stream = open(full_path, original_data::str_005CEB80);
    }
    if (!stream) stream = open(filename, original_data::str_005CEB84);
    if (!stream) return 10;

    const auto seek = &std::fseek;
    if (seek(stream, 0, 2)) report(original_data::str_005CEADC, 2);
    auto* source = static_cast<char*>(dk_malloc(static_cast<Word>(std::ftell(stream))));
    if (!source) report(original_data::str_005CEB18, 2);
    if (seek(stream, 0, 0)) IParse_Report(original_data::str_005CEB58, 2);

    Word written = 0;
    bool block_comment = false;
    bool line_comment = false;
    bool slash = false;
    bool star = false;
    for (int input; (input = std::fgetc(stream)) != EOF;) {
        const auto ch = static_cast<Byte>(input);
        const auto kind = IParse_Find_Char_Type(ch);
        if (slash) {
            slash = false;
            if (ch == '/') {
                line_comment = true;
            } else if (ch == '*') {
                block_comment = true;
            } else {
                source[written++] = '/';
                block_comment = line_comment = false;
            }
        }
        if (line_comment) {
            if (ch == '\n' || ch == '\r') {
                line_comment = false;
                source[written++] = static_cast<char>(ch);
            }
        } else if (block_comment) {
            if (star) {
                if (ch == '/') block_comment = false;
                else star = false;
            }
            if (ch == '*') star = true;
        } else if (kind == 2 && ch == '/') {
            slash = true;
        } else if (kind == 3) {
            break;
        } else {
            source[written++] = static_cast<char>(ch);
        }
    }

    Int status = 0;
    Int position = 0;
    const auto end = std::bit_cast<Int>(written);
    while (!status) {
        char word[0x50];
        if (IParse_Read_Next_String(source, &position, end, word) == -1) break;
        const auto kind = IParse_Variable_Match(domain, word);
        if (kind == -1) break;
        auto* declaration = static_cast<char*>(dk_malloc(1));
        char delimiter[10];
        status = IParse_Read_Until_String(source, &position, end,
                                         termination_string(kind, delimiter), &declaration);
        if (!status) {
            status = parse_declaration(source, &position, end, domain, kind, word, &declaration);
        }
        release(declaration);
    }
    std::fclose(stream);
    release(source);
    return status;
}

std::int32_t IParse_Find_Char_Type(Byte ch) {
    return character_type(ch);
}

namespace {

Int read_next_string(const char* source, Int* position, Int end, char* output) {
    Byte ch = 0x14;
    auto take = [&] {
        ch = static_cast<Byte>(source[*position]);
        *position = increment(*position);
        return *position <= end;
    };
    while (!character_type(ch)) {
        if (!take()) return -1;
    }
    if (ch == '#') {
        *output++ = '#';
        if (!take()) return -1;
    }
    if (ch == '{') {
        *output++ = '{';
        *position = increment(*position);
        if (*position > end) return -1;
    } else {
        while (character_type(ch) == 1) {
            *output++ = static_cast<char>(ch);
            if (!take()) return -1;
        }
    }
    *position = std::bit_cast<Int>(static_cast<Word>(*position) - 1U);
    *output = '\0';
    return 1;
}

Int variable_match(IParseDomain* domain, const char* word) {
    constexpr struct { const char* text; Int kind; } keywords[] = {
        {original_data::str_005CE964, 1}, {original_data::str_005CE968, 2}, {original_data::str_005CE970, 3}, {original_data::str_005CE978, 4},
        {original_data::str_005CE980, 5}, {original_data::str_005CE988, 7}, {original_data::str_005CE990, 16}, {original_data::str_005CE99C, 11},
        {original_data::str_005CE9A0, 14}, {original_data::str_005CE9A8, 12}, {original_data::str_005CE9AC, 13}
    };
    for (const auto& keyword : keywords) {
        if (equal(word, keyword.text)) return keyword.kind;
    }
    if (find_structure(domain, word)) return 8;
    return find_variable(domain, word) ? 9 : -3;
}

} // namespace

std::int32_t IParse_Read_Next_String(const char* source, Int* position, Int end, char* output) {
    return read_next_string(source, position, end, output);
}

std::int32_t IParse_Variable_Match(IParseDomain* domain, const char* word) {
    return variable_match(domain, word);
}

std::int32_t IParse_Search_For_Next_Declaration(const char* source, Int* position,
                                                           Int end, IParseDomain* domain, char* output) {
    if (read_next_string(source, position, end, output) == -1) return -1;
    return variable_match(domain, output);
}

std::int32_t IParse_Read_Until_String(const char* source, Int* position,
                                               Int end, const char* delimiter, char** output) {
    Word size = 1;
    Word delimiter_index = 1;
    bool matching = false;
    bool done = false;
    Byte ch;
    do {
        ch = static_cast<Byte>(source[*position]);
        *position = increment(*position);
        if (*position > end) return -1;
        ++size;
        (*output)[size - 2U] = static_cast<char>(ch);
        *output = reallocate(*output, size);
        if (matching) {
            if (static_cast<std::uint8_t>(delimiter[delimiter_index]) != ch) {
                matching = false;
            } else if (!delimiter[++delimiter_index]) {
                done = true;
                size -= length(delimiter) + 1U;
            }
        }
        if (static_cast<std::uint8_t>(*delimiter) == ch) {
            matching = true;
            if (!delimiter[1]) {
                size -= 2U;
                done = true;
            }
        }
    } while (!done);
    if (ch == -1) return -1;
    (*output)[size] = '\0';
    return 0;
}

std::int32_t parse_declaration(const char* source, Int* position, Int end,
                                         IParseDomain* domain, Int kind, const char* word, char** declaration) {
    if (kind == 6) return 0;
    Int count = 0;
    Int integers[250]{};
    double reals[250]{};
    char tokens[250][0x50]{};
    Int kinds[250]{};
    IParse_Save_Only_Alpha_Numeric(declaration, IParse_Find_Char_Type);
    IParse_Parse_New_Command(*declaration, &count, integers, reals, tokens, kinds);
    switch (kind) {
    case 1: case 2: case 3: {
        Int status = 0;
        const bool initialized = equal(tokens[1], kind == 1 ? original_data::str_005CE9D8 : original_data::str_005CE9E8);
        if (!initialized && count != 1) return -1;
        auto* variable = IParse_Get_New_Variable(kind, tokens[0]);
        if (initialized) {
            Int integral = 0;
            variable->real = expression(domain, 2, count - 1, integers, reals,
                                        reinterpret_cast<const ExpressionToken*>(tokens), kinds,
                                        &integral, &variable->integer, &status);
        }
        prepend(domain, variable);
        return status;
    }
    case 4:
        return IParse_Parse_Char(domain, count, integers, reals, tokens, kinds);
    case 5: {
        auto* structure = IParse_Get_New_Struct(tokens[0]);
        Int field = 2;
        while (field < count - 1) IParse_Add_Next_Field(structure, &field, static_cast<Word>(count), integers, tokens);
        structure->next = domain->structures;
        const auto old = domain->word08;
        domain->structures = structure;
        domain->word08 = old + 1U;
        return 0;
    }
    case 7:
        return IParse_Parse_Pound_Define(domain, count, integers, reals, tokens, kinds);
    case 8:
        return IParse_Parse_Struct_Array(domain, word, count, integers, reals, tokens, kinds);
    case 9:
        return IParse_Assign_To_Variable(domain, word, count, integers, reals, tokens, kinds);
    case 11:
        // The original conditional parser remains the owner of its branch cursor.
        return ::dk::IParse_Parse_Conditional_Code(
            source, position, end, domain, count, integers, reals, tokens, kinds);
    case 16: {
        if (count != 1) return -1;
        const auto size = length(tokens[0]);
        if (tokens[0][0] != '"' || tokens[0][size - 1U] != '"') return -1;
        char file[0x50];
        char full_path[0x104];
        std::strncpy(file, tokens[0] + 1, size - 2U);
        file[size - 2U] = '\0';
        if (::dk::AI_MakeFilename(full_path, file)) {
            log_file() = original_data::str_005CE9EC;
            log_line() = 0x593;
            ::dk::tlog(0x200, original_data::str_005CEA14, full_path, 0);
            return IParse_Parse_File(full_path, domain);
        }
        log_file() = original_data::str_005CEA2C;
        log_line() = 0x599;
        ::dk::tlog(1, original_data::str_005CEA54, file);
        return 0;
    }
    default:
        return -2;
    }
}

IParseStructure* IParse_Get_New_Struct(const char* name) {
    auto* structure = static_cast<IParseStructure*>(dk_malloc(sizeof(IParseStructure)));
    structure->name = duplicate(name);
    structure->size = 0;
    structure->fields = nullptr;
    structure->next = nullptr;
    return structure;
}

IParseVariable* IParse_Get_New_Variable(Int kind, const char* name) {
    return allocate_variable(kind, name);
}

std::int32_t IParse_Parse_Char(IParseDomain* domain, Int count, const Int* integers,
                                        const double*, const char (*tokens)[0x50], const Int*) {
    IParseVariable* variable;
    if (equal(tokens[1], original_data::str_005CE9DC)) {
        variable = allocate_variable(4, tokens[0]);
        variable->integer = static_cast<std::uint8_t>(tokens[3][0]);
    } else if (count == 1) {
        variable = allocate_variable(4, tokens[0]);
    } else if (equal(tokens[1], original_data::str_005CE9E0) && count == 4) {
        variable = allocate_variable(10, tokens[0]);
        variable->data = static_cast<char*>(dk_malloc(static_cast<Word>(integers[2])));
        variable->integer = integers[2];
    } else if (equal(tokens[1], original_data::str_005CE9E4) && count == 6) {
        variable = allocate_variable(10, tokens[0]);
        variable->data = static_cast<char*>(dk_malloc(static_cast<Word>(integers[2])));
        variable->integer = integers[2];
        assign_quoted(variable, tokens[5]);
    } else {
        return -1;
    }
    prepend(domain, variable);
    return 0;
}

std::int32_t IParse_Assign_To_Variable(IParseDomain* domain, const char* name, Int count,
                                                 const Int* integers, const double* reals,
                                                 const char (*tokens)[0x50], const Int* kinds) {
    auto* variable = find_variable(domain, name);
    if (!variable) return -2;
    Int error = 0;
    switch (variable->kind) {
    case 1: case 2: case 3: {
        Int integral = 0;
        variable->real = expression(domain, 1, std::bit_cast<Int>(static_cast<Word>(count) - 1U),
                                    integers, reals, reinterpret_cast<const ExpressionToken*>(tokens),
                                    kinds, &integral, &variable->integer, &error);
        break;
    }
    case 4:
        variable->integer = static_cast<std::uint8_t>(tokens[2][0]);
        break;
    case 10:
        assign_quoted(variable, tokens[1]);
        break;
    default:
        error = -1;
    }
    return error;
}

std::int32_t IParse_Parse_Pound_Define(IParseDomain* domain, Int count, const Int* integers,
                                                 const double* reals, const char (*tokens)[0x50], const Int* kinds) {
    Int error = 0;
    IParseVariable* variable;
    if (tokens[1][0] == '"') {
        variable = allocate_variable(10, tokens[0]);
        variable->data = static_cast<char*>(dk_malloc(length(tokens[1]) - 1U));
        variable->integer = std::bit_cast<Int>(length(tokens[1]) - 1U);
        assign_quoted(variable, tokens[1]);
    } else {
        variable = allocate_variable(3, tokens[0]);
        Int integral = 0;
        variable->real = expression(domain, 1, std::bit_cast<Int>(static_cast<Word>(count) - 1U),
                                    integers, reals, reinterpret_cast<const ExpressionToken*>(tokens),
                                    kinds, &integral, &variable->integer, &error);
        if (integral) variable->kind = 1;
    }
    prepend(domain, variable);
    return error;
}

std::int32_t IParse_Add_Next_Field(IParseStructure* structure, Int* position, Word unused,
                                              const Int* integers, const char (*tokens)[0x50]) {
    const auto index = *position;
    const auto* type = tokens[index];
    const auto* name = tokens[increment(index)];
    if (equal(type, original_data::str_005CEA80)) {
        if (equal(tokens[index + 2], original_data::str_005CEA88)) {
            const auto size = static_cast<Word>(integers[index + 3]);
            append_field(structure, allocate_field(10, name), size);
        } else {
            append_field(structure, allocate_field(4, name), 1);
        }
    } else if (equal(type, original_data::str_005CEA8C)) {
        append_field(structure, allocate_field(1, name), 4);
    } else if (equal(type, original_data::str_005CEA90)) {
        append_field(structure, IParse_Get_New_Field(2, name), 4);
    } else if (equal(type, original_data::str_005CEA98)) {
        IParse_Append_Field_To_Structure(structure, position, unused, tokens, 3, 8);
        return *position;
    } else {
        report(original_data::str_005CEAA0, 1);
        return *position;
    }
    skip_field_declaration(position, tokens);
    return *position;
}

IParseField* IParse_Get_New_Field(Int kind, const char* name) {
    return allocate_field(kind, name);
}

void IParse_Append_Field_To_Structure(IParseStructure* structure, Int* position,
                                                Word, const char (*tokens)[0x50], Int kind, Word size) {
    auto* field = allocate_field(kind, tokens[increment(*position)]);
    append_field(structure, field, size);
    skip_field_declaration(position, tokens);
}

std::int32_t IParse_Parse_Struct_Array(IParseDomain* domain, const char* type, Int count,
                                                 const Int* integers, const double* reals,
                                                 const char (*tokens)[0x50], const Int* kinds) {
    auto* structure = find_structure(domain, type);
    Int index = 3;
    while (tokens[index][0] != ']') index = increment(index);
    Int error = 0;
    Int integral = 0;
    Int capacity = 0;
    const auto* expression_tokens = reinterpret_cast<const ExpressionToken*>(tokens);
    expression(domain, 2, index - 1, integers, reals, expression_tokens, kinds, &integral, &capacity, &error);
    auto* variable = allocate_variable(8, tokens[0]);
    variable->structure = structure;
    variable->data = static_cast<char*>(dk_malloc(structure->size * static_cast<Word>(capacity)));
    auto* dest = variable->data;
    index += 4;
    while (count - 1 > index) {
        for (auto* field = structure->fields; field; field = field->next) {
            const auto* first = tokens[index];
            auto end = index;
            while (tokens[end][0] != ';' && tokens[end][0] != ',') end = increment(end);
            Int field_error = 0;
            Int integer = 0;
            switch (field->kind) {
            case 1:
                expression(domain, index, end - 1, integers, reals, expression_tokens, kinds,
                           &integral, &integer, &field_error);
                copy(dest, reinterpret_cast<const char*>(&integer), sizeof(integer));
                index = increment(end);
                break;
            case 2: {
                const volatile double value = expression(
                    domain, index, end - 1, integers, reals, expression_tokens,
                    kinds, &integral, &integer, &field_error);
                const float narrowed = static_cast<float>(value);
                copy(dest, reinterpret_cast<const char*>(&narrowed), sizeof(narrowed));
                index = increment(end);
                break;
            }
            case 3:
                expression(domain, index, end - 1, integers, reals, expression_tokens, kinds,
                           &integral, &integer, &field_error);
                // Native writes the first token's raw binary64, not the evaluated value.
                copy(dest, reinterpret_cast<const char*>(reals + index), sizeof(double));
                index = increment(end);
                break;
            case 4:
                *dest = tokens[increment(index)][0];
                index += 4;
                break;
            case 10: {
                std::strncpy(dest, first + 1, length(first) - 2U);
                dest[length(first) - 2U] = '\0';
                index += 2;
                break;
            }
            }
            dest += field->size;
        }
        variable->elements = increment(variable->elements);
    }
    prepend(domain, variable);
    return error;
}

std::int32_t IParse_Parse_Conditional_Code(const char* source, Int* position, Int end,
                                                     IParseDomain* domain, Int count, const Int* integers,
                                                     const double* reals, const char (*tokens)[0x50],
                                                     const Int* kinds) {
    const auto* keyword = original_data::str_005CEAB0;
    if (tokens[0][0] != keyword[0] || tokens[0][1] != keyword[1]) return -1;

    Int integral{}, condition{}, status{};
    expression(domain, 1, count - 1, integers, reals,
               reinterpret_cast<const ExpressionToken*>(tokens), kinds, &integral, &condition, &status);

    const auto peek_kind = [&](Int& cursor) {
        char word[0x50]{};
        auto* scratch = dk_malloc(1);
        const auto kind = IParse_Search_For_Next_Declaration(source, &cursor, end, domain, word);
        dk_free(&scratch);
        return kind;
    };
    Int then_start = *position;
    const Int then_kind = peek_kind(then_start);
    // The original reuses the cleared allocation slot when no opening brace is read.
    const Int then_end = then_kind == 13 ? IParse_Find_Matched_Bracket(source, then_start, end) : 0;
    Int else_probe = increment(then_end);
    Int else_start{};
    Int branch_end = then_end;
    if (peek_kind(else_probe) == 14) {
        const Int else_kind = peek_kind(else_probe);
        else_start = else_probe;
        branch_end = else_kind == 13 ? IParse_Find_Matched_Bracket(source, else_start, end)
                                     : else_start;
    }

    Int cursor = condition ? then_start : else_start;
    const Int limit = condition ? then_end : branch_end;
    for (Int branch_status = 0; !branch_status;) {
        char word[0x50]{};
        if (IParse_Read_Next_String(source, &cursor, limit, word) == -1) break;
        const auto kind = IParse_Variable_Match(domain, word);
        if (kind == -1) break;
        auto* declaration = static_cast<char*>(dk_malloc(1));
        char delimiter[10]{};
        branch_status = IParse_Read_Until_String(source, &cursor, limit,
                                                IParse_Get_Termination_String(kind, delimiter), &declaration);
        if (!branch_status) branch_status = parse_declaration(source, &cursor, limit, domain, kind, word, &declaration);
        release_field(declaration);
    }
    *position = increment(branch_end);
    return status;
}

std::int32_t IParse_Find_Matched_Bracket(const char* source, Int position, Int end) {
    Word depth = 1;
    while (position != end) {
        const auto ch = source[position];
        if (ch == '{') ++depth;
        if (ch == '}' && --depth == 0) break;
        position = increment(position);
    }
    return position;
}

char* IParse_Get_Termination_String(Int kind, char* output) {
    return termination_string(kind, output);
}

void IParse_Trash_Domain(IParseDomain* domain) {
    if (auto* structure = domain->structures) {
        IParse_Trash_Structs(structure->next);
        release_structure(structure);
    }
    if (auto* variable = domain->variables) {
        IParse_Trash_Variables(variable->next);
        release_field(variable->name);
        release_field(variable->data);
        release(variable);
    }
    for (auto i = std::bit_cast<Int>(static_cast<Word>(domain->paths.count) - 1U); i >= 0; --i) {
        release(C_Linked_List_Return_Data_By_Number(&domain->paths, i));
    }
    C_Linked_List_Empty(&domain->paths);
    release(domain);
}

void IParse_Trash_Variables(IParseVariable* first) {
    if (!first) return;
    IParse_Trash_Variables(first->next);
    release_field(first->name);
    release_field(first->data);
    release(first);
}

void IParse_Trash_Field_Definitions(IParseField* first) {
    if (!first) return;
    IParse_Trash_Field_Definitions(first->next);
    release_field(first->name);
    release(first);
}

void IParse_Trash_Structs(IParseStructure* first) {
    if (!first) return;
    IParse_Trash_Structs(first->next);
    release_structure(first);
}

std::int8_t IParse_Get_Runtime_Char(IParseDomain* domain, const char* name, Int* error) {
    auto* variable = find_variable(domain, name);
    *error = variable ? 0 : -1;
    return variable ? static_cast<Byte>(variable->integer) : static_cast<Byte>(-1);
}

std::int32_t IParse_Get_Runtime_Int(IParseDomain* domain, const char* name, Int* error) {
    auto* variable = find_variable(domain, name);
    if (!variable || variable->kind != 1) {
        *error = -1;
        return -1;
    }
    *error = 0;
    return variable->integer;
}

double IParse_Get_Runtime_Float(IParseDomain* domain, const char* name, Int* error) {
    auto* variable = find_variable(domain, name);
    if (!variable || (variable->kind != 2 && variable->kind != 3)) {
        *error = -1;
        return missing_real();
    }
    *error = 0;
    return variable->real;
}

double IParse_Get_Runtime_Double(IParseDomain* domain, const char* name, Int* error) {
    auto* variable = find_variable(domain, name);
    if (!variable || variable->kind != 3) {
        *error = -1;
        return missing_real();
    }
    *error = 0;
    return variable->real;
}

char* IParse_Get_Runtime_String(IParseDomain* domain, const char* name, Int* error, char* output) {
    auto* variable = find_variable(domain, name);
    *error = variable ? 0 : -1;
    if (!variable) return nullptr;
    copy(output, variable->data, length(variable->data) + 1U);
    return output;
}

char* IParse_Allocate_And_Get_Runtime_String(IParseDomain* domain, const char* name, Int* error) {
    auto* variable = find_variable(domain, name);
    *error = variable ? 0 : -1;
    if (!variable) return nullptr;
    // The native allocator receives strlen, not strlen + 1.
    const auto size = length(variable->data);
    auto* output = static_cast<char*>(dk_malloc(size));
    copy(output, variable->data, length(variable->data) + 1U);
    return output;
}

std::int8_t IParse_Get_Runtime_Char_Field(IParseDomain* domain, const char* name, Int* error) {
    const auto* field = static_cast<const Byte*>(IParse_Get_Runtime_Struct_Field(domain, name));
    *error = field ? 0 : -1;
    return field ? *field : static_cast<Byte>(-1);
}

std::int32_t IParse_Get_Runtime_Int_Field(IParseDomain* domain, const char* name, Int* error) {
    const auto* field = IParse_Get_Runtime_Struct_Field(domain, name);
    const auto value = field ? load_field<Int>(field) : -1;
    *error = field ? 0 : -1;
    return value;
}

double IParse_Get_Runtime_Float_Field(IParseDomain* domain, const char* name, Int* error) {
    const auto* field = IParse_Get_Runtime_Struct_Field(domain, name);
    if (!field) return load_missing_field(error);
    return load_real_field<float>(field, error);
}

double IParse_Get_Runtime_Double_Field(IParseDomain* domain, const char* name, Int* error) {
    const auto* field = IParse_Get_Runtime_Struct_Field(domain, name);
    if (!field) return load_missing_field(error);
    return load_real_field<double>(field, error);
}

char* IParse_Get_Runtime_String_Field(IParseDomain* domain, const char* name, Int* error, char* output) {
    const auto* field = static_cast<const char*>(IParse_Get_Runtime_Struct_Field(domain, name));
    if (!field) {
        *error = -1;
        return nullptr;
    }
    std::strncpy(output, field, length(field) + 1U);
    *error = 0;
    return output;
}

std::int32_t IParse_Get_Struct_Array_Element_Count(IParseDomain* domain, const char* name, Int* error) {
    auto* variable = find_variable(domain, name);
    *error = variable ? 0 : -1;
    return variable ? variable->elements : -1;
}

C_LIST_CELL* IParse_Append_Path(IParseDomain* domain, const char* path) {
    const auto size = length(path);
    // The original inspects the last byte without an empty-path guard.
    const auto* last = reinterpret_cast<const char*>(reinterpret_cast<std::uintptr_t>(path) + size - 1U);
    const bool append = *last != '\\';
    auto* stored = duplicate(path, size + 1U + static_cast<Word>(append));
    if (append) {
        stored[size] = '\\';
        stored[size + 1U] = '\0';
    }
    // For paths already ending in '\', the original may rewrite identical bytes.
    return C_Linked_List_Append_Data(&domain->paths, stored);
}

} // namespace dk
