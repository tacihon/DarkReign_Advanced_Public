#pragma once

#include "dk_platform.h"
#if defined(DARKREIGN_RUNTIME_DATA)
#include "linklist.h"
#endif

namespace dk {

struct IParseStructure;

struct IParseVariable {
    std::int32_t kind;
    StoredData<char> name, data;
    std::int32_t integer;
    double real;
    StoredData<IParseStructure> structure;
    std::int32_t elements;
    std::uint32_t word20;
    StoredData<IParseVariable> next;
};

struct IParseField {
    std::int32_t kind;
    StoredData<char> name;
    std::uint32_t size;
    StoredData<IParseField> next;
};

struct IParseStructure {
    StoredData<char> name;
    std::uint32_t size;
    StoredData<IParseField> fields;
    StoredData<IParseStructure> next;
};

#if !defined(DARKREIGN_RUNTIME_DATA)
struct C_LIST_CELL {
    StoredData<void> data;
    StoredData<C_LIST_CELL> next, previous;
};
#endif

struct IParsePaths {
    std::int32_t modified;
    StoredData<C_LIST_CELL> cached_cell;
    std::int32_t count;
    StoredData<C_LIST_CELL> head, tail;
};

struct ExpressionContext {
    std::uint32_t word00;
    StoredData<IParseVariable> variables;
    std::uint32_t word08;
    StoredData<IParseStructure> structures;
    IParsePaths paths;
};

DK_ASSERT_SIZE(IParseVariable, 0x28);
DK_ASSERT_OFFSET(IParseVariable, name, 0x04);
DK_ASSERT_OFFSET(IParseVariable, data, 0x08);
DK_ASSERT_OFFSET(IParseVariable, integer, 0x0C);
DK_ASSERT_OFFSET(IParseVariable, real, 0x10);
DK_ASSERT_OFFSET(IParseVariable, structure, 0x18);
DK_ASSERT_OFFSET(IParseVariable, elements, 0x1C);
DK_ASSERT_OFFSET(IParseVariable, next, 0x24);
DK_ASSERT_SIZE(IParseField, 0x10);
DK_ASSERT_OFFSET(IParseField, next, 0x0C);
DK_ASSERT_SIZE(IParseStructure, 0x10);
DK_ASSERT_OFFSET(IParseStructure, fields, 0x08);
DK_ASSERT_SIZE(C_LIST_CELL, 0x0C);
DK_ASSERT_SIZE(IParsePaths, 0x14);
DK_ASSERT_SIZE(ExpressionContext, 0x24);
DK_ASSERT_OFFSET(ExpressionContext, variables, 0x04);
DK_ASSERT_OFFSET(ExpressionContext, structures, 0x0C);
DK_ASSERT_OFFSET(ExpressionContext, paths, 0x10);

} // namespace dk
