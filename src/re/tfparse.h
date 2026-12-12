#pragma once

#include "dk_platform.h"

namespace dk {

struct GLL;

struct TextfileParser {
    char filename[0x104];
    std::uint32_t size;
    void* buffer;
    char* last;
    std::uint32_t line;
    char* cursor;
    std::uint8_t eof;
    std::uint8_t comment;
    std::uint8_t padding[2];
};


void Textfile_SetPackClass(const std::int32_t* pack_class);
TextfileParser* Textfile_Open(const char* filename, std::int32_t packed);
void Textfile_Close(TextfileParser* parser);
char Textfile_NextChar(TextfileParser* parser);
void Textfile_UnderscoresToSpaces(char* text);
void Textfile_SkipSpaces(TextfileParser* parser);
std::int32_t Textfile_NextToken(TextfileParser* parser, char* output, std::int32_t capacity);
std::int32_t Textfile_PeekNextToken(TextfileParser* parser, char* output, std::int32_t capacity);
std::int32_t Textfile_ParseIntegers(TextfileParser* parser, std::int32_t* output, std::int32_t count);
std::int32_t Textfile_ParseFloats(TextfileParser* parser, float* output, std::int32_t count);
std::int32_t Textfile_ParseString(TextfileParser* parser, char* output, std::int32_t capacity);
std::int32_t Textfile_ParseStrings(TextfileParser* parser, char** output, std::int32_t count, std::int32_t capacity);
std::int32_t Textfile_Get0Param(TextfileParser* parser);
std::int32_t Textfile_Get1IntParam(TextfileParser* parser, std::int32_t* a);
std::int32_t Textfile_Get2IntParam(TextfileParser* parser, std::int32_t* a, std::int32_t* b);
std::int32_t Textfile_Get3IntParam(TextfileParser* parser, std::int32_t* a, std::int32_t* b, std::int32_t* c);
std::int32_t Textfile_Get4IntParam(TextfileParser* parser, std::int32_t* a, std::int32_t* b, std::int32_t* c, std::int32_t* d);
std::int32_t Textfile_Get3DoubleParam(TextfileParser* parser, double* a, double* b, double* c);
std::int32_t Textfile_GetIntegerList(TextfileParser* parser, GLL* list);
std::int32_t Textfile_SpecificToken(TextfileParser* parser, const char* expected, char* token);
std::int32_t Textfile_ExpectSpecificToken(TextfileParser* parser, std::int32_t consumed, const char* expected);
std::int32_t Textfile_GetLong(TextfileParser* parser, char* token, std::int32_t* output);
std::int32_t Textfile_GetInteger(TextfileParser* parser, char* token, std::int32_t* output);
std::int32_t Textfile_GetDouble(TextfileParser* parser, char* token, double* output);
std::int32_t Textfile_GetString(TextfileParser* parser, char* output, std::int32_t capacity);
void Textfile_ExpectationError(TextfileParser* parser, const char* expected, const char* actual);
std::int32_t Textfile_GetArgumentBegin(TextfileParser* parser);
std::int32_t Textfile_GetArgumentEnd(TextfileParser* parser);
std::int32_t Textfile_GetBlockBegin(TextfileParser* parser);
std::int32_t Textfile_GetBlockEnd(TextfileParser* parser);
std::int32_t Textfile_GetStr1Function(TextfileParser* parser, const char* name, char* output, std::int32_t capacity);
std::int32_t Textfile_GetLong1Function(TextfileParser* parser, const char* name, std::int32_t* a);
std::int32_t Textfile_GetInt1Function(TextfileParser* parser, const char* name, std::int32_t* a);
std::int32_t Textfile_GetInt2Function(TextfileParser* parser, const char* name, std::int32_t* a, std::int32_t* b);
std::int32_t Textfile_GetInt3Function(TextfileParser* parser, const char* name, std::int32_t* a, std::int32_t* b, std::int32_t* c);
std::int32_t Textfile_GetInt4Function(TextfileParser* parser, const char* name, std::int32_t* a, std::int32_t* b, std::int32_t* c, std::int32_t* d);
std::int32_t Textfile_GetInt5Function(TextfileParser* parser, const char* name, std::int32_t* a, std::int32_t* b, std::int32_t* c, std::int32_t* d, std::int32_t* e);
std::int32_t Textfile_GetStr1Int1Function(TextfileParser* parser, const char* name, char* text, std::int32_t* number, std::int32_t capacity);
#ifdef DARKREIGN_RUNTIME_DATA
[[noreturn]]
#endif
void _tferr(TextfileParser* parser, const char* format, ...);
void Textfile_ErrorLocation(TextfileParser* parser);
std::int32_t Textfile_GetFilename(TextfileParser* parser, char* output, std::int32_t capacity);

} // namespace dk
