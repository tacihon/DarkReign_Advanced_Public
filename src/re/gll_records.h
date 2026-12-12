#pragma once

#include "dk_platform.h"

namespace dk {

#pragma pack(push, 1)
struct GLL_NODE {
    StoredData<GLL_NODE> next;
    StoredData<GLL_NODE> previous;
#if defined(DARKREIGN_RUNTIME_DATA)
    // The API selects the interpretation; all 32 bits remain available
    // to integer lists, so there is no in-band pointer/integer tag.
    std::uint32_t data_word;
#else
    void* data;
#endif
};

struct GLL {
    StoredData<GLL_NODE> head;
    StoredData<GLL_NODE> current;
    StoredData<GLL_NODE> tail;
    std::int32_t count;
    std::int32_t position;
};
#pragma pack(pop)

DK_ASSERT_SIZE(GLL_NODE, 0xC);
DK_ASSERT_OFFSET(GLL_NODE, next, 0);
DK_ASSERT_OFFSET(GLL_NODE, previous, 4);
#if defined(DARKREIGN_RUNTIME_DATA)
DK_ASSERT_OFFSET(GLL_NODE, data_word, 8);
#else
DK_ASSERT_OFFSET(GLL_NODE, data, 8);
#endif
DK_ASSERT_SIZE(GLL, 0x14);
DK_ASSERT_OFFSET(GLL, head, 0);
DK_ASSERT_OFFSET(GLL, current, 4);
DK_ASSERT_OFFSET(GLL, tail, 8);
DK_ASSERT_OFFSET(GLL, count, 0xC);
DK_ASSERT_OFFSET(GLL, position, 0x10);

} // namespace dk
