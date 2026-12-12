#include "cfile.h"
#include "dk_data.h"
#include "debug.h"

#include <bit>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace dk {
namespace {

auto crt_flush() { return &std::fflush; }
auto crt_print() { return &std::fprintf; }
auto crt_write() { return &std::fwrite; }
auto crt_seek() { return &std::fseek; }
auto crt_open() {
#ifdef DARKREIGN_RUNTIME_DATA
    return &posix::OpenAsset;
#else
    return &std::fopen;
#endif
}
auto crt_close() { return &std::fclose; }
auto crt_format() { return &std::vsprintf; }
auto crt_read() { return &std::fread; }

const char* native_string(const char* va) {
    return va;
}

void assert_handle(bool condition, int line, const char* filename, const char* expression) {
    if (!condition) {
        Debug_Assert(line, native_string(filename), native_string(expression));
    }
}

template<class T>
T read_scalar(CFILE* file) {
    // Native returns the bytes written by fread without checking its count.
    // If the scalar is not fully written, the remaining bytes are indeterminate.
    T value;
    crt_read()(&value, 1, sizeof(value), file->stream);
    return value;
}

std::uint32_t put_bytes(CFILE* file, const void* buffer, std::int32_t size) {
    if (size <= 0 || !buffer || file->text_mode) {
        return 0;
    }
    return static_cast<std::uint32_t>(crt_write()(buffer, 1, static_cast<std::uint32_t>(size), file->stream));
}

} // namespace

std::int32_t Cfile_flush(CFILE* file) {
    return crt_flush()(file->stream);
}

CFILE* Cfile_Construct() {
    auto* file = static_cast<CFILE*>(dk_malloc(sizeof(CFILE)));
    assert_handle(file != nullptr, 20, original_data::str_005D1684, original_data::str_005D1680);
    file->buffer = dk_malloc(16);
    assert_handle(file->buffer != nullptr, 22, original_data::str_005D16B4, original_data::str_005D16A8);
    file->filename = nullptr;
    file->buffer_cursor = file->buffer;
    file->buffer_size = 16;
    // The stream and mode words are not initialized by the native constructor.
    return file;
}

void Cfile_Destruct(CFILE* file) {
    assert_handle(file != nullptr, 31, original_data::str_005D16DC, original_data::str_005D16D8);
    assert_handle(file->buffer != nullptr, 32, original_data::str_005D170C, original_data::str_005D1700);
    dk_free(&file->buffer);
    void* allocation = file;
    dk_free(&allocation);
}

std::int32_t Cfile_Open(CFILE* file, const char* filename) {
    if (file->filename) {
        return 0;
    }
    file->stream = crt_open()(filename, native_string(original_data::str_005D1730));
    if (!file->stream) {
        return 0;
    }
    file->filename = filename;
    return 1;
}

std::int32_t Cfile_Close(CFILE* file) {
    crt_flush()(file->stream);
    if (!file->filename) {
        return 0;
    }
    if (file->stream) {
        crt_close()(file->stream);
    }
    file->filename = nullptr;
    return 1;
}

std::int32_t Cfile_Create(CFILE* file, const char* filename, std::int32_t text_mode) {
    if (file->filename) {
        return 0;
    }
    const auto* mode = native_string(text_mode ? original_data::str_005D1734 : original_data::str_005D1738);
    file->stream = crt_open()(filename, mode);
    if (!file->stream) {
        return 0;
    }
    file->filename = filename;
    file->text_mode = text_mode;
    return 1;
}

std::uint32_t Cfile_Put(CFILE* file, const void* buffer, std::int32_t size) {
    return put_bytes(file, buffer, size);
}

std::uint32_t Cfile_Putc(CFILE* file, std::uint8_t value) {
    return file->text_mode ? 1U : static_cast<std::uint32_t>(crt_write()(&value, sizeof(value), 1, file->stream));
}

std::uint32_t Cfile_Putw(CFILE* file, std::uint16_t value) {
    return file->text_mode ? 1U : static_cast<std::uint32_t>(crt_write()(&value, sizeof(value), 1, file->stream));
}

std::uint32_t Cfile_Puti(CFILE* file, std::uint32_t value) {
    const auto mode = file->text_mode;
    return mode ? static_cast<std::uint32_t>(mode) :
                  static_cast<std::uint32_t>(crt_write()(&value, sizeof(value), 1, file->stream));
}

std::int32_t Cfile_PutCR(CFILE* file) {
    return file->text_mode ? crt_print()(file->stream, native_string(original_data::str_005D173C)) : 0;
}

std::int32_t Cfile_Puts(CFILE* file, const char* format, ...) {
    if (!file->text_mode) {
        return 0;
    }
    char rendered[256];
    std::va_list args;
    va_start(args, format);
    crt_format()(rendered, format, args);
    va_end(args);
    // The native fprintf treats the already formatted buffer as its format.
    return crt_print()(file->stream, rendered);
}

std::uint32_t Cfile_Get(CFILE* file, void* buffer, std::int32_t size) {
    if (size <= 0 || !buffer) {
        return 0;
    }
    return static_cast<std::uint32_t>(crt_read()(buffer, 1, static_cast<std::uint32_t>(size), file->stream));
}

std::uint8_t Cfile_Getc(CFILE* file) {
    return read_scalar<std::uint8_t>(file);
}

std::uint16_t Cfile_Getw(CFILE* file) {
    return read_scalar<std::uint16_t>(file);
}

std::uint32_t Cfile_Geti(CFILE* file) {
    return read_scalar<std::uint32_t>(file);
}

std::int32_t Cfile_Seek(CFILE* file, std::int32_t offset) {
    return crt_seek()(file->stream, offset, SEEK_CUR);
}

std::uint32_t Cfile_PutBlock(CFILE* file, const void* buffer, std::int32_t size) {
    const auto stored_size = buffer ? size : 0;
    if (!file->text_mode) {
        crt_write()(&stored_size, sizeof(stored_size), 1, file->stream);
    }
    return put_bytes(file, buffer, size);
}

std::int32_t Cfile_GetBlock(CFILE* file, void* buffer, std::int32_t capacity) {
    const auto size = read_scalar<std::uint32_t>(file);
    const auto capacity_word = static_cast<std::uint32_t>(capacity);
    if (capacity_word < size) {
        if (capacity > 0 && buffer) {
            crt_read()(buffer, 1, capacity_word, file->stream);
        }
        crt_seek()(file->stream, std::bit_cast<std::int32_t>(size - capacity_word), SEEK_CUR);
    } else {
        if (std::bit_cast<std::int32_t>(size) > 0 && buffer) {
            crt_read()(buffer, 1, size, file->stream);
        }
        if (size < capacity_word) {
            // This path does not guard null output, unlike the payload read.
            const auto start = reinterpret_cast<std::uintptr_t>(buffer) + size;
            std::memset(reinterpret_cast<void*>(start), 0, capacity_word - size);
        }
    }
    return 1;
}

} // namespace dk
