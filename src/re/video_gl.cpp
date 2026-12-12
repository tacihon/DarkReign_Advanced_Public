#include "video_gl.h"

#pragma warning(push, 3)
#include <SDL3/SDL.h>
#ifndef DARKREIGN_PORTMASTER
#include <SDL3/SDL_opengl.h>
#else
#define SDL_USE_BUILTIN_OPENGL_DEFINITIONS
#include <SDL3/SDL_opengles2.h>
#undef SDL_USE_BUILTIN_OPENGL_DEFINITIONS
#endif
#pragma warning(pop)

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>
#include <new>

namespace dk::video_gl {
namespace {

#ifndef DARKREIGN_PORTMASTER
const char* GlString(GLenum name) {
    const auto* value = reinterpret_cast<const char*>(glGetString(name));
    return value ? value : "(unavailable)";
}

std::string GlError(GLenum code) {
    char text[32]{};
    std::snprintf(text, sizeof(text), "GL error 0x%04X", static_cast<unsigned>(code));
    return text;
}
#endif

int MapAxis(int origin, int extent, int position, int logical, int drawable, int client) {
    // Combine the two scales before truncating, especially on DPI-scaled clients.
    const auto numerator = static_cast<double>(origin) * logical + static_cast<double>(position) * extent;
    return static_cast<int>(numerator * client / (static_cast<double>(logical) * drawable));
}

// SDL3 dropped the position arguments of SDL_CreateWindow; keep the centered placement.
SDL_Window* CreateCenteredWindow(const char* title, int width, int height, std::uint64_t flags) {
    const auto props = SDL_CreateProperties();
    if (!props) return nullptr;
    SDL_SetStringProperty(props, SDL_PROP_WINDOW_CREATE_TITLE_STRING, title);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_X_NUMBER, SDL_WINDOWPOS_CENTERED);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_Y_NUMBER, SDL_WINDOWPOS_CENTERED);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, width);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, height);
    SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER,
                          static_cast<Sint64>(flags | SDL_WINDOW_OPENGL));
    auto* window = SDL_CreateWindowWithProperties(props);
    SDL_DestroyProperties(props);
    return window;
}

SDL_GLContext Context(void* context) noexcept { return static_cast<SDL_GLContext>(context); }

int QuerySwapInterval() noexcept {
    int interval{};
    return SDL_GL_GetSwapInterval(&interval) ? interval : 0;
}

} // namespace

bool IsDesktopVersionSupported(const char* version) noexcept {
    if (!version) return false;
    const auto* end = version + std::strlen(version);
    int major{}, minor{};
    const auto first = std::from_chars(version, end, major);
    if (first.ec != std::errc{} || first.ptr == end || *first.ptr != '.') return false;
    const auto second = std::from_chars(first.ptr + 1, end, minor);
    if (second.ec != std::errc{} || minor < 0) return false;
    auto suffix = second.ptr;
    if (suffix != end && *suffix == '.') {
        int release{};
        const auto third = std::from_chars(suffix + 1, end, release);
        if (third.ec != std::errc{} || release < 0) return false;
        suffix = third.ptr;
    }
    return (suffix == end || *suffix == ' ') && (major > 4 || (major == 4 && minor >= 5));
}

Viewport FitViewport(int frame_w, int frame_h, int drawable_w, int drawable_h) noexcept {
    if (frame_w <= 0 || frame_h <= 0 || drawable_w <= 0 || drawable_h <= 0) return {};
    const auto by_width = static_cast<std::int64_t>(drawable_w) * frame_h;
    const auto by_height = static_cast<std::int64_t>(drawable_h) * frame_w;
    const int w = by_width <= by_height ? drawable_w : static_cast<int>(by_height / frame_h);
    const int h = by_width <= by_height ? static_cast<int>(by_width / frame_w) : drawable_h;
    if (w == 0 || h == 0) return {};
    return {(drawable_w - w) / 2, (drawable_h - h) / 2, w, h};
}

Point LogicalToClient(Viewport viewport, int x, int y, int frame_w, int frame_h,
                      int drawable_w, int drawable_h, int client_w, int client_h) noexcept {
    if (viewport.w <= 0 || viewport.h <= 0 || frame_w <= 0 || frame_h <= 0 ||
        drawable_w <= 0 || drawable_h <= 0 || client_w <= 0 || client_h <= 0) return {};
    return {MapAxis(viewport.x, viewport.w, x, frame_w, drawable_w, client_w),
            MapAxis(viewport.y, viewport.h, y, frame_h, drawable_h, client_h)};
}

#ifdef DARKREIGN_PORTMASTER
std::optional<Point> TouchToLogical(Viewport viewport, float x, float y, int frame_w, int frame_h,
                                    int drawable_w, int drawable_h) noexcept {
    if (viewport.w <= 0 || viewport.h <= 0 || frame_w <= 0 || frame_h <= 0 ||
        drawable_w <= 0 || drawable_h <= 0 || !std::isfinite(x) || !std::isfinite(y)) return std::nullopt;
    const auto map = [](float position, int drawable, int origin, int extent, int frame) {
        const double pixel = std::clamp(position, 0.0f, 1.0f) * static_cast<float>(drawable);
        const double logical = (pixel - origin) * frame / extent;
        return static_cast<int>(std::clamp(logical, 0.0, static_cast<double>(frame - 1)));
    };
    // Touch starts at the top; the OpenGL viewport starts at the bottom.
    return Point{map(x, drawable_w, viewport.x, viewport.w, frame_w),
                 map(y, drawable_h, drawable_h - viewport.y - viewport.h, viewport.h, frame_h)};
}
#endif

#ifndef DARKREIGN_PORTMASTER
// Desktop OpenGL 4.5 core presenter (DSA). GL 1.1 entry points come from the
// system library; everything newer is resolved through SDL once the context exists.
#define DK_DESKTOP_GL_FUNCTIONS(X) \
    X(PFNGLACTIVETEXTUREPROC, glActiveTexture) X(PFNGLCREATESHADERPROC, glCreateShader) \
    X(PFNGLSHADERSOURCEPROC, glShaderSource) X(PFNGLCOMPILESHADERPROC, glCompileShader) \
    X(PFNGLGETSHADERIVPROC, glGetShaderiv) X(PFNGLGETSHADERINFOLOGPROC, glGetShaderInfoLog) \
    X(PFNGLCREATEPROGRAMPROC, glCreateProgram) X(PFNGLATTACHSHADERPROC, glAttachShader) \
    X(PFNGLLINKPROGRAMPROC, glLinkProgram) \
    X(PFNGLGETPROGRAMIVPROC, glGetProgramiv) X(PFNGLGETPROGRAMINFOLOGPROC, glGetProgramInfoLog) \
    X(PFNGLGETPROGRAMBINARYPROC, glGetProgramBinary) \
    X(PFNGLPROGRAMBINARYPROC, glProgramBinary) \
    X(PFNGLPROGRAMPARAMETERIPROC, glProgramParameteri) \
    X(PFNGLDELETESHADERPROC, glDeleteShader) X(PFNGLDELETEPROGRAMPROC, glDeleteProgram) \
    X(PFNGLUSEPROGRAMPROC, glUseProgram) X(PFNGLGETUNIFORMLOCATIONPROC, glGetUniformLocation) \
    X(PFNGLPROGRAMUNIFORM1IPROC, glProgramUniform1i) \
    X(PFNGLPROGRAMUNIFORM1FPROC, glProgramUniform1f) \
    X(PFNGLPROGRAMUNIFORM2FPROC, glProgramUniform2f) \
    X(PFNGLPROGRAMUNIFORM4IPROC, glProgramUniform4i) \
    X(PFNGLPROGRAMUNIFORM4FPROC, glProgramUniform4f) \
    X(PFNGLCREATEVERTEXARRAYSPROC, glCreateVertexArrays) \
    X(PFNGLBINDVERTEXARRAYPROC, glBindVertexArray) X(PFNGLDELETEVERTEXARRAYSPROC, glDeleteVertexArrays) \
    X(PFNGLVERTEXARRAYVERTEXBUFFERPROC, glVertexArrayVertexBuffer) \
    X(PFNGLVERTEXARRAYATTRIBFORMATPROC, glVertexArrayAttribFormat) \
    X(PFNGLVERTEXARRAYATTRIBBINDINGPROC, glVertexArrayAttribBinding) \
    X(PFNGLENABLEVERTEXARRAYATTRIBPROC, glEnableVertexArrayAttrib) \
    X(PFNGLCREATEBUFFERSPROC, glCreateBuffers) \
    X(PFNGLBINDBUFFERPROC, glBindBuffer) \
    X(PFNGLNAMEDBUFFERSTORAGEPROC, glNamedBufferStorage) \
    X(PFNGLMAPNAMEDBUFFERRANGEPROC, glMapNamedBufferRange) \
    X(PFNGLUNMAPNAMEDBUFFERPROC, glUnmapNamedBuffer) \
    X(PFNGLDELETEBUFFERSPROC, glDeleteBuffers) \
    X(PFNGLFENCESYNCPROC, glFenceSync) \
    X(PFNGLCLIENTWAITSYNCPROC, glClientWaitSync) \
    X(PFNGLDELETESYNCPROC, glDeleteSync) \
    X(PFNGLDEBUGMESSAGECALLBACKPROC, glDebugMessageCallback) \
    X(PFNGLDEBUGMESSAGECONTROLPROC, glDebugMessageControl) \
    X(PFNGLCREATETEXTURESPROC, glCreateTextures) \
    X(PFNGLTEXTURESTORAGE2DPROC, glTextureStorage2D) \
    X(PFNGLTEXTURESUBIMAGE2DPROC, glTextureSubImage2D) \
    X(PFNGLTEXTUREPARAMETERIPROC, glTextureParameteri) \
    X(PFNGLBINDTEXTUREUNITPROC, glBindTextureUnit) \
    X(PFNGLCREATESAMPLERSPROC, glCreateSamplers) \
    X(PFNGLSAMPLERPARAMETERIPROC, glSamplerParameteri) \
    X(PFNGLBINDSAMPLERPROC, glBindSampler) \
    X(PFNGLDELETESAMPLERSPROC, glDeleteSamplers) \
    X(PFNGLCREATEFRAMEBUFFERSPROC, glCreateFramebuffers) \
    X(PFNGLBINDFRAMEBUFFERPROC, glBindFramebuffer) \
    X(PFNGLNAMEDFRAMEBUFFERTEXTUREPROC, glNamedFramebufferTexture) \
    X(PFNGLCHECKNAMEDFRAMEBUFFERSTATUSPROC, glCheckNamedFramebufferStatus) \
    X(PFNGLDELETEFRAMEBUFFERSPROC, glDeleteFramebuffers)

struct DesktopFunctions {
#define MEMBER(type, name) type name = nullptr;
    DK_DESKTOP_GL_FUNCTIONS(MEMBER)
#undef MEMBER
};

namespace {

constexpr GLuint kPositionAttribute = 0;
constexpr GLuint kUvAttribute = 1;

GLuint CompileDesktopShader(const DesktopFunctions& api, GLenum kind, const char* text, std::string& error) {
    const auto shader = api.glCreateShader(kind);
    if (!shader) {
        error = "glCreateShader failed";
        return 0;
    }
    api.glShaderSource(shader, 1, &text, nullptr);
    api.glCompileShader(shader);
    GLint good{};
    api.glGetShaderiv(shader, GL_COMPILE_STATUS, &good);
    if (good) return shader;
    char log[1024]{};
    api.glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
    error = std::string("GLSL 450 shader compilation failed: ") + log;
    api.glDeleteShader(shader);
    return 0;
}

struct ShaderCacheHeader {
    std::uint32_t magic;
    std::uint32_t version;
    std::uint64_t hash;
    std::uint32_t format;
    std::uint32_t length;
};

constexpr std::uint32_t kShaderCacheMagic = 0x43534B44u; // 'DKSC'
constexpr std::uint32_t kShaderCacheVersion = 1u;
constexpr std::uint32_t kMaxShaderBinaryBytes = 16u * 1024u * 1024u;

void HashBytes(std::uint64_t& hash, const char* text) noexcept {
    if (!text) return;
    for (const auto* p = reinterpret_cast<const unsigned char*>(text); *p; ++p) {
        hash ^= *p;
        hash *= 1099511628211ULL;
    }
    hash ^= 0xFFu;
    hash *= 1099511628211ULL;
}

std::uint64_t ComputeProgramHash(const char* fragment_source) noexcept {
    std::uint64_t hash = 14695981039346656037ULL;
    HashBytes(hash, GlString(GL_VENDOR));
    HashBytes(hash, GlString(GL_RENDERER));
    HashBytes(hash, GlString(GL_VERSION));
    HashBytes(hash, DesktopVertexShaderSource());
    HashBytes(hash, fragment_source);
    return hash;
}

std::filesystem::path ShaderCachePath(std::uint64_t hash) {
    std::filesystem::path dir;
#ifdef _WIN32
    if (const char* local = std::getenv("LOCALAPPDATA"); local && *local) {
        dir = std::filesystem::path(local) / "DarkReign_Advanced" / "shader_cache";
    }
#else
    if (const char* xdg = std::getenv("XDG_CACHE_HOME"); xdg && *xdg) {
        dir = std::filesystem::path(xdg) / "DarkReign_Advanced" / "shaders";
    } else if (const char* home = std::getenv("HOME"); home && *home) {
        dir = std::filesystem::path(home) / ".cache" / "DarkReign_Advanced" / "shaders";
    }
#endif
    if (dir.empty()) {
        std::error_code ec;
        dir = std::filesystem::temp_directory_path(ec) / "DarkReign_Advanced_shaders";
    }
    char name[32]{};
    std::snprintf(name, sizeof(name), "%016llx.bin", static_cast<unsigned long long>(hash));
    return dir / name;
}

GLuint TryLoadCachedProgram(const DesktopFunctions& api, const std::filesystem::path& path, std::uint64_t hash) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) return 0;
    std::ifstream in(path, std::ios::binary);
    if (!in) return 0;
    ShaderCacheHeader header{};
    if (!in.read(reinterpret_cast<char*>(&header), sizeof(header))) return 0;
    if (header.magic != kShaderCacheMagic || header.version != kShaderCacheVersion ||
        header.hash != hash || header.length == 0 || header.length > kMaxShaderBinaryBytes) {
        return 0;
    }
    std::vector<char> binary(header.length);
    if (!in.read(binary.data(), static_cast<std::streamsize>(header.length))) return 0;
    while (glGetError() != GL_NO_ERROR) {}
    const auto program = api.glCreateProgram();
    if (!program) return 0;
    api.glProgramBinary(program, static_cast<GLenum>(header.format),
                        binary.data(), static_cast<GLsizei>(header.length));
    GLint linked{};
    api.glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (linked == GL_TRUE && glGetError() == GL_NO_ERROR) return program;
    api.glDeleteProgram(program);
    while (glGetError() != GL_NO_ERROR) {}
    return 0;
}

void SaveCachedProgram(const DesktopFunctions& api, GLuint program,
                       const std::filesystem::path& path, std::uint64_t hash) {
    GLint length{};
    api.glGetProgramiv(program, GL_PROGRAM_BINARY_LENGTH, &length);
    if (length <= 0 || static_cast<std::uint32_t>(length) > kMaxShaderBinaryBytes) return;
    std::vector<char> binary(static_cast<std::size_t>(length));
    GLsizei written{};
    GLenum format{};
    api.glGetProgramBinary(program, static_cast<GLsizei>(binary.size()), &written, &format, binary.data());
    if (glGetError() != GL_NO_ERROR || written <= 0 || static_cast<std::size_t>(written) > binary.size()) {
        while (glGetError() != GL_NO_ERROR) {}
        return;
    }
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) return;
    const ShaderCacheHeader header{
        kShaderCacheMagic,
        kShaderCacheVersion,
        hash,
        static_cast<std::uint32_t>(format),
        static_cast<std::uint32_t>(written),
    };
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return;
    out.write(reinterpret_cast<const char*>(&header), sizeof(header));
    out.write(binary.data(), written);
}

GLuint LinkDesktopProgram(const DesktopFunctions& api, const char* fragment_source, std::string& error) {
    GLint binary_formats{};
    glGetIntegerv(GL_NUM_PROGRAM_BINARY_FORMATS, &binary_formats);
    const bool cache_supported = binary_formats > 0;
    std::uint64_t hash{};
    std::filesystem::path cache_path;
    if (cache_supported) {
        hash = ComputeProgramHash(fragment_source);
        cache_path = ShaderCachePath(hash);
        if (const auto cached = TryLoadCachedProgram(api, cache_path, hash)) return cached;
    }

    const auto vertex = CompileDesktopShader(api, GL_VERTEX_SHADER, DesktopVertexShaderSource(), error);
    if (!vertex) return 0;
    const auto fragment = CompileDesktopShader(api, GL_FRAGMENT_SHADER, fragment_source, error);
    if (!fragment) {
        api.glDeleteShader(vertex);
        return 0;
    }
    const auto program = api.glCreateProgram();
    api.glAttachShader(program, vertex);
    api.glAttachShader(program, fragment);
    if (cache_supported) api.glProgramParameteri(program, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);
    api.glLinkProgram(program);
    api.glDeleteShader(vertex);
    api.glDeleteShader(fragment);
    GLint linked{};
    api.glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (linked) {
        if (cache_supported) SaveCachedProgram(api, program, cache_path, hash);
        return program;
    }
    char log[1024]{};
    api.glGetProgramInfoLog(program, sizeof(log), nullptr, log);
    error = std::string("GLSL 450 program link failed: ") + log;
    api.glDeleteProgram(program);
    return 0;
}

void SetSampling(const DesktopFunctions& api, GLuint texture, GLint filter) {
    api.glTextureParameteri(texture, GL_TEXTURE_MIN_FILTER, filter);
    api.glTextureParameteri(texture, GL_TEXTURE_MAG_FILTER, filter);
    api.glTextureParameteri(texture, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    api.glTextureParameteri(texture, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

bool IsGlDebugEnabled() noexcept {
#ifndef NDEBUG
    return true;
#else
    const char* env = std::getenv("DARKREIGN_GL_DEBUG");
    return env && env[0] == '1' && env[1] == '\0';
#endif
}

const char* DebugSeverityName(GLenum severity) noexcept {
    switch (severity) {
    case GL_DEBUG_SEVERITY_HIGH: return "HIGH";
    case GL_DEBUG_SEVERITY_MEDIUM: return "MEDIUM";
    case GL_DEBUG_SEVERITY_LOW: return "LOW";
    default: return "NOTE";
    }
}

const char* DebugTypeName(GLenum type) noexcept {
    switch (type) {
    case GL_DEBUG_TYPE_ERROR: return "ERROR";
    case GL_DEBUG_TYPE_DEPRECATED_BEHAVIOR: return "DEPRECATED";
    case GL_DEBUG_TYPE_UNDEFINED_BEHAVIOR: return "UNDEFINED";
    case GL_DEBUG_TYPE_PORTABILITY: return "PORTABILITY";
    case GL_DEBUG_TYPE_PERFORMANCE: return "PERF";
    default: return "OTHER";
    }
}

void APIENTRY OnGlDebugMessage(GLenum, GLenum type, GLuint id, GLenum severity, GLsizei length,
                               const GLchar* message, const void*) {
    char line[1024]{};
    const int msg_len = length > 0 ? length : static_cast<int>(std::strlen(message ? message : ""));
    std::snprintf(line, sizeof(line), "[OpenGL 4.5 %s/%s #%u] %.*s\n",
                  DebugSeverityName(severity), DebugTypeName(type), id, msg_len, message ? message : "");
    std::fputs(line, stderr);
#ifdef _WIN32
    OutputDebugStringA(line);
#endif
}

} // namespace

const char* DesktopVertexShaderSource() noexcept {
    return "#version 450 core\n"
           "layout(location = 0) in vec2 a_position;\n"
           "layout(location = 1) in vec2 a_uv;\n"
           "layout(location = 0) out vec2 v_uv;\n"
           "void main() {\n"
           "    v_uv = a_uv;\n"
           "    gl_Position = vec4(a_position, 0.0, 1.0);\n"
           "}\n";
}

// Final pass into the window. Mode 0 uses the texture's own sampling (pixels,
// smooth, or the xBR result); 1 is Catmull-Rom and 2 Lanczos-2, 16 taps each.
// The colour adjustment runs last: gamma, contrast, saturation, brightness.
const char* DesktopFragmentShaderSource() noexcept {
    return "#version 450 core\n"
           "layout(location = 0) in vec2 v_uv;\n"
           "layout(binding = 0) uniform sampler2D u_frame;\n"
           "layout(binding = 1) uniform sampler2D u_bloom_tex;\n"
           "uniform vec2 u_size;\n"
           "uniform int u_mode;\n"
           "uniform vec4 u_grade;\n"
           "uniform int u_grade_on;\n"
           "uniform float u_sharpen;\n"
           "uniform float u_bloom;\n"
           "uniform vec4 u_subpixel_rect;\n"
           "uniform vec2 u_subpixel_shift;\n"
           "layout(location = 0) out vec4 o_color;\n"
           "vec3 tx(vec2 p) { return texture(u_frame, (p + 0.5) / u_size).rgb; }\n"
           "float lz(float x) {\n"
           "    x = abs(x);\n"
           "    if (x < 1e-4) return 1.0;\n"
           "    if (x >= 2.0) return 0.0;\n"
           "    float a = 3.14159265 * x;\n"
           "    return 2.0 * sin(a) * sin(a * 0.5) / (a * a);\n"
           "}\n"
           "void main() {\n"
           "    vec2 uv = v_uv;\n"
           "    if ((u_subpixel_shift.x != 0.0 || u_subpixel_shift.y != 0.0) &&\n"
           "        v_uv.x >= u_subpixel_rect.x && v_uv.x < u_subpixel_rect.z &&\n"
           "        v_uv.y >= u_subpixel_rect.y && v_uv.y < u_subpixel_rect.w) {\n"
           "        vec2 pad = 0.5 / u_size;\n"
           "        uv = clamp(v_uv + u_subpixel_shift, u_subpixel_rect.xy + pad, u_subpixel_rect.zw - pad);\n"
           "    }\n"
           "    vec4 base = texture(u_frame, uv);\n"
           "    vec3 c;\n"
           "    if (u_mode == 0) {\n"
           "        c = base.rgb;\n"
           "    } else {\n"
           "        vec2 t = uv * u_size - 0.5;\n"
           "        vec2 b = floor(t);\n"
           "        vec2 f = t - b;\n"
           "        vec4 wx, wy;\n"
           "        if (u_mode == 1) {\n"
           "            wx = vec4(f.x * (-0.5 + f.x * (1.0 - 0.5 * f.x)), 1.0 + f.x * f.x * (-2.5 + 1.5 * f.x),\n"
           "                      f.x * (0.5 + f.x * (2.0 - 1.5 * f.x)), f.x * f.x * (-0.5 + 0.5 * f.x));\n"
           "            wy = vec4(f.y * (-0.5 + f.y * (1.0 - 0.5 * f.y)), 1.0 + f.y * f.y * (-2.5 + 1.5 * f.y),\n"
           "                      f.y * (0.5 + f.y * (2.0 - 1.5 * f.y)), f.y * f.y * (-0.5 + 0.5 * f.y));\n"
           "        } else {\n"
           "            wx = vec4(lz(1.0 + f.x), lz(f.x), lz(1.0 - f.x), lz(2.0 - f.x));\n"
           "            wx /= dot(wx, vec4(1.0));\n"
           "            wy = vec4(lz(1.0 + f.y), lz(f.y), lz(1.0 - f.y), lz(2.0 - f.y));\n"
           "            wy /= dot(wy, vec4(1.0));\n"
           "        }\n"
           "        c = vec3(0.0);\n"
           "        for (int j = 0; j < 4; ++j) {\n"
           "            float y = float(j) - 1.0;\n"
           "            vec3 r = wx.x * tx(b + vec2(-1.0, y)) + wx.y * tx(b + vec2(0.0, y)) +\n"
           "                     wx.z * tx(b + vec2(1.0, y)) + wx.w * tx(b + vec2(2.0, y));\n"
           "            c += r * wy[j];\n"
           "        }\n"
           "        c = clamp(c, 0.0, 1.0);\n"
           "    }\n"
           "    if (u_sharpen > 0.0) {\n"
           "        vec2 s = 1.0 / u_size;\n"
           "        vec3 b = texture(u_frame, uv + vec2(0.0, -s.y)).rgb;\n"
           "        vec3 d = texture(u_frame, uv + vec2(-s.x, 0.0)).rgb;\n"
           "        vec3 f = texture(u_frame, uv + vec2(s.x, 0.0)).rgb;\n"
           "        vec3 h = texture(u_frame, uv + vec2(0.0, s.y)).rgb;\n"
           "        vec3 mn = min(min(min(d, c), min(f, b)), h);\n"
           "        vec3 mx = max(max(max(d, c), max(f, b)), h);\n"
           "        vec3 amp = sqrt(clamp(min(mn, 1.0 - mx) / max(mx, vec3(1e-5)), 0.0, 1.0));\n"
           "        float peak = -1.0 / mix(8.0, 5.0, u_sharpen);\n"
           "        vec3 w = amp * (peak * u_sharpen);\n"
           "        c = clamp((c + (b + d + f + h) * w) / (1.0 + 4.0 * w), 0.0, 1.0);\n"
           "    }\n"
           "    if (u_bloom > 0.0) {\n"
           "        vec3 glow = clamp(texture(u_bloom_tex, uv).rgb * u_bloom, 0.0, 1.0);\n"
           "        c = 1.0 - (1.0 - c) * (1.0 - glow);\n"
           "    }\n"
           "    if (u_grade_on != 0) {\n"
           "        c = pow(c, vec3(u_grade.w));\n"
           "        c = (c - 0.5) * u_grade.x + 0.5;\n"
           "        float l = dot(c, vec3(0.299, 0.587, 0.114));\n"
           "        c = (l + (c - l) * u_grade.y) * u_grade.z;\n"
           "        c = clamp(c, 0.0, 1.0);\n"
           "    }\n"
           "    o_color = vec4(c, base.a);\n"
           "}\n";
}

// Hyllian's 2xBR, level 2: draws the frame at twice its size. Each output
// pixel is a quarter of a source pixel, blended half way towards a neighbour
// where the edge rule finds a diagonal line. Output row 0 is source row 0.
const char* DesktopXbrShaderSource() noexcept {
    return "#version 450 core\n"
           "layout(binding = 0) uniform sampler2D u_frame;\n"
           "uniform vec2 u_size;\n"
           "layout(location = 0) out vec4 o_color;\n"
           "vec2 P;\n"
           "vec2 D;\n"
           "vec3 px(float x, float y) { return texture(u_frame, (P + vec2(x, y) * D + 0.5) / u_size).rgb; }\n"
           "vec3 yuv(vec3 c) {\n"
           "    return vec3(dot(c, vec3(0.299, 0.587, 0.114)), dot(c, vec3(-0.169, -0.331, 0.5)),\n"
           "                dot(c, vec3(0.5, -0.419, -0.081)));\n"
           "}\n"
           "float d(vec3 a, vec3 b) {\n"
           "    vec3 c = abs(yuv(a) - yuv(b));\n"
           "    return dot(c, vec3(1.0, 7.0 / 48.0, 6.0 / 48.0));\n"
           "}\n"
           "void main() {\n"
           "    vec2 o = floor(gl_FragCoord.xy);\n"
           "    P = floor(o * 0.5);\n"
           "    D = mod(o, 2.0) * 2.0 - 1.0;\n"
           "    vec3 E = px(0.0, 0.0), F = px(1.0, 0.0), H = px(0.0, 1.0), I = px(1.0, 1.0);\n"
           "    vec3 C = px(1.0, -1.0), G = px(-1.0, 1.0), Dd = px(-1.0, 0.0), B = px(0.0, -1.0);\n"
           "    vec3 F4 = px(2.0, 0.0), H5 = px(0.0, 2.0), I4 = px(2.0, 1.0), I5 = px(1.0, 2.0);\n"
           "    float e = d(E, C) + d(E, G) + d(I, F4) + d(I, H5) + 4.0 * d(H, F);\n"
           "    float i = d(H, Dd) + d(H, I5) + d(F, I4) + d(F, B) + 4.0 * d(E, I);\n"
           "    vec3 c = E;\n"
           "    float t = 1.0 / 255.0;\n"
           "    if (e < i && d(E, F) > t && d(E, H) > t) c = mix(E, d(E, F) <= d(E, H) ? F : H, 0.5);\n"
           "    float e_alpha = texture(u_frame, (P + 0.5) / u_size).a;\n"
           "    o_color = vec4(c, e_alpha);\n"
           "}\n";
}

// GPU 8-bit indexed palette resolve pass + optional 32-bit smooth Fog of War.
// Pixels overwritten after Fog_Display (chat, dialogs, tooltips, rally, cursor)
// are flagged in u_ui_mask and stay at full brightness.
const char* DesktopPaletteShaderSource() noexcept {
    return "#version 450 core\n"
           "layout(binding = 0) uniform usampler2D u_indices;\n"
           "layout(binding = 1) uniform sampler2D u_palette;\n"
           "layout(binding = 2) uniform sampler2D u_fog_corners;\n"
           "layout(binding = 3) uniform usampler2D u_ui_mask;\n"
           "uniform int u_fog_on;\n"
           "uniform int u_key_zero_alpha;\n"
           "uniform vec2 u_fog_origin;\n"
           "uniform vec2 u_fog_grid_size;\n"
           "uniform ivec4 u_fog_clip;\n"
           "layout(location = 0) out vec4 o_color;\n"
           "void main() {\n"
           "    ivec2 coord = ivec2(gl_FragCoord.xy);\n"
           "    uint idx = texelFetch(u_indices, coord, 0).r;\n"
           "    vec3 rgb = texelFetch(u_palette, ivec2(int(idx), 0), 0).rgb;\n"
           "    if (u_fog_on != 0 &&\n"
           "        coord.x >= u_fog_clip.x && coord.x < u_fog_clip.z &&\n"
           "        coord.y >= u_fog_clip.y && coord.y < u_fog_clip.w) {\n"
           "        uint word = texelFetch(u_ui_mask, ivec2(coord.x >> 5, coord.y), 0).r;\n"
           "        if (((word >> uint(coord.x & 31)) & 1u) == 0u) {\n"
           "            vec2 cell = (vec2(coord) + 0.5 - u_fog_origin) / 24.0;\n"
           "            vec2 fog_uv = (cell + 0.5) / u_fog_grid_size;\n"
           "            float fog = texture(u_fog_corners, fog_uv).r;\n"
           "            rgb *= (1.0 - fog);\n"
           "        }\n"
           "    }\n"
           "    float alpha = (u_key_zero_alpha != 0 && idx == 0u) ? 0.0 : 1.0;\n"
           "    o_color = vec4(rgb, alpha);\n"
           "}\n";
}

// Quarter-resolution emissive bright-pass extraction using gl_FragCoord so
// row 0 stays aligned with source texture row 0 across offscreen passes.
// Threshold each sample before averaging so thin 1-2 px lasers and sparks
// keep their emissive energy instead of being averaged out by dark terrain.
const char* DesktopBloomExtractShaderSource() noexcept {
    return "#version 450 core\n"
           "layout(binding = 0) uniform sampler2D u_frame;\n"
           "uniform vec2 u_out_size;\n"
           "layout(location = 0) out vec4 o_color;\n"
           "vec3 bright(vec2 uv) {\n"
           "    vec3 c = texture(u_frame, uv).rgb;\n"
           "    float peak = max(c.r, max(c.g, c.b));\n"
           "    float sat = peak - min(c.r, min(c.g, c.b));\n"
           "    float energy = peak + sat * 0.12;\n"
           "    const float threshold = 0.58;\n"
           "    const float knee = 0.18;\n"
           "    float soft = clamp((energy - (threshold - knee)) / (2.0 * knee), 0.0, 1.0);\n"
           "    float contrib = max(energy - threshold, 0.0) + soft * soft * knee;\n"
           "    return c * (contrib / max(energy, 1e-5)) * 2.2;\n"
           "}\n"
           "void main() {\n"
           "    vec2 uv = gl_FragCoord.xy / u_out_size;\n"
           "    vec2 d = 0.25 / u_out_size;\n"
           "    vec3 c = 0.25 * (bright(uv + vec2(-d.x, -d.y)) + bright(uv + vec2( d.x, -d.y)) +\n"
           "                     bright(uv + vec2(-d.x,  d.y)) + bright(uv + vec2( d.x,  d.y)));\n"
           "    o_color = vec4(c, 1.0);\n"
           "}\n";
}

// 9-tap separable Gaussian blur (5 linear texture fetches) for the bloom FBOs.
const char* DesktopBloomBlurShaderSource() noexcept {
    return "#version 450 core\n"
           "layout(binding = 0) uniform sampler2D u_frame;\n"
           "uniform vec2 u_out_size;\n"
           "uniform vec2 u_dir;\n"
           "layout(location = 0) out vec4 o_color;\n"
           "void main() {\n"
           "    vec2 uv = gl_FragCoord.xy / u_out_size;\n"
           "    vec2 step1 = u_dir * (1.38461538 / u_out_size);\n"
           "    vec2 step2 = u_dir * (3.23076923 / u_out_size);\n"
           "    vec3 c = texture(u_frame, uv).rgb * 0.22702703;\n"
           "    c += (texture(u_frame, uv + step1).rgb + texture(u_frame, uv - step1).rgb) * 0.31621622;\n"
           "    c += (texture(u_frame, uv + step2).rgb + texture(u_frame, uv - step2).rgb) * 0.07027027;\n"
           "    o_color = vec4(c, 1.0);\n"
           "}\n";
}

// 32-bit native-resolution translucent vector overlay shader (SDF rings & boxes).
const char* DesktopOverlayShaderSource() noexcept {
    return "#version 450 core\n"
           "layout(location = 0) in vec2 v_uv;\n"
           "uniform int u_kind;\n"
           "uniform vec2 u_frame_size;\n"
           "uniform vec4 u_rect;\n"
           "uniform vec4 u_stroke;\n"
           "uniform vec4 u_fill;\n"
           "layout(location = 0) out vec4 o_color;\n"
           "void main() {\n"
           "    vec2 p = v_uv * u_frame_size;\n"
           "    if (u_kind == 0) {\n"
           "        float d = abs(length(p - u_rect.xy) - u_rect.z);\n"
           "        float aa = max(fwidth(d), 0.35);\n"
           "        float half_w = max(u_rect.w * 0.5, 0.65);\n"
           "        float cov = 1.0 - smoothstep(half_w - aa, half_w + aa, d);\n"
           "        if (cov <= 0.002) discard;\n"
           "        o_color = vec4(u_stroke.rgb, u_stroke.a * cov);\n"
           "    } else if (u_kind == 1) {\n"
           "        vec2 bmin = u_rect.xy;\n"
           "        vec2 bmax = u_rect.xy + u_rect.zw;\n"
           "        if (p.x < bmin.x || p.x > bmax.x || p.y < bmin.y || p.y > bmax.y) discard;\n"
           "        vec2 px = max(fwidth(p), vec2(0.5));\n"
           "        bool edge = (p.x < bmin.x + px.x || p.x > bmax.x - px.x ||\n"
           "                     p.y < bmin.y + px.y || p.y > bmax.y - px.y);\n"
           "        o_color = edge ? u_stroke : u_fill;\n"
           "    } else {\n"
           "        vec2 a = u_rect.xy;\n"
           "        vec2 b = u_rect.zw;\n"
           "        vec2 ab = b - a;\n"
           "        float len2 = dot(ab, ab);\n"
           "        float t = len2 > 1e-5 ? clamp(dot(p - a, ab) / len2, 0.0, 1.0) : 0.0;\n"
           "        float d = length(p - (a + ab * t));\n"
           "        float aa = max(fwidth(d), 0.35);\n"
           "        float half_w = max(u_fill.x * 0.5, 0.55);\n"
           "        float cov = 1.0 - smoothstep(half_w - aa, half_w + aa, d);\n"
           "        if (cov <= 0.002) discard;\n"
           "        o_color = vec4(u_stroke.rgb, u_stroke.a * cov);\n"
           "    }\n"
           "}\n";
}

bool Presenter::RequestAttributes(std::string& error) {
    const int context_flags = IsGlDebugEnabled() ? SDL_GL_CONTEXT_DEBUG_FLAG : 0;
    const struct {
        SDL_GLAttr attribute;
        int value;
        const char* name;
    } attributes[] = {
        {SDL_GL_CONTEXT_MAJOR_VERSION, 4, "major version"},
        {SDL_GL_CONTEXT_MINOR_VERSION, 5, "minor version"},
        {SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE, "profile"},
        {SDL_GL_CONTEXT_FLAGS, context_flags, "context flags"},
        {SDL_GL_SHARE_WITH_CURRENT_CONTEXT, 0, "context sharing"},
        {SDL_GL_RED_SIZE, 8, "red bits"},
        {SDL_GL_GREEN_SIZE, 8, "green bits"},
        {SDL_GL_BLUE_SIZE, 8, "blue bits"},
        {SDL_GL_DOUBLEBUFFER, 1, "double buffer"},
        {SDL_GL_DEPTH_SIZE, 0, "depth bits"},
        {SDL_GL_STENCIL_SIZE, 0, "stencil bits"},
        {SDL_GL_MULTISAMPLEBUFFERS, 0, "multisample buffers"},
        {SDL_GL_MULTISAMPLESAMPLES, 0, "multisample samples"},
    };
    for (const auto& item : attributes) {
        if (!SDL_GL_SetAttribute(item.attribute, item.value)) {
            error = std::string("SDL_GL_SetAttribute (") + item.name + "): " + SDL_GetError();
            return false;
        }
    }
    return true;
}

SDL_Window* Presenter::CreateGlWindow(const char* title, int width, int height,
                                      std::uint64_t flags, std::string& error) {
    if (!RequestAttributes(error)) return nullptr;

#ifdef _WIN32
    // An explicit system path bypasses SDL_OPENGL_LIBRARY and application-
    // local renderer DLLs. Windows supplies the WGL front end and its driver.
    wchar_t directory[MAX_PATH]{};
    const auto length = GetSystemDirectoryW(directory, MAX_PATH);
    if (!length || length >= MAX_PATH) {
        error = "GetSystemDirectoryW: could not locate system OpenGL";
        return nullptr;
    }
    const std::wstring path = std::wstring(directory) + L"\\opengl32.dll";
    char utf8_path[4 * (MAX_PATH + 16)]{};
    if (!WideCharToMultiByte(CP_UTF8, 0, path.c_str(), -1, utf8_path, sizeof(utf8_path), nullptr, nullptr)) {
        error = "WideCharToMultiByte: could not encode the system OpenGL path";
        return nullptr;
    }
    if (!SDL_GL_LoadLibrary(utf8_path)) {
        error = std::string("SDL_GL_LoadLibrary (system opengl32.dll): ") + SDL_GetError();
        return nullptr;
    }
#endif
    auto* window = CreateCenteredWindow(title, width, height, flags);
    if (!window) error = std::string("SDL_CreateWindow (SDL_WINDOW_OPENGL): ") + SDL_GetError();
#ifdef _WIN32
    SDL_GL_UnloadLibrary(); // The window retains its own SDL reference on success.
#endif
    return window;
}

bool Presenter::Open(SDL_Window* window, std::string& info, std::string& error) {
    if (context_) Close();
    context_ = SDL_GL_CreateContext(window);
    if (!context_) {
        error = std::string("SDL_GL_CreateContext (OpenGL 4.5 core): ") + SDL_GetError();
        return false;
    }
    window_ = window;
    const auto fail = [&]() {
        Close();
        return false;
    };
    if (!SDL_GL_MakeCurrent(window_, Context(context_))) {
        error = std::string("SDL_GL_MakeCurrent: ") + SDL_GetError();
        return fail();
    }

    const std::string version = GlString(GL_VERSION);
    GLint major{}, minor{}, profile{};
    glGetIntegerv(GL_MAJOR_VERSION, &major);
    glGetIntegerv(GL_MINOR_VERSION, &minor);
    glGetIntegerv(GL_CONTEXT_PROFILE_MASK, &profile);
    if (glGetError() != GL_NO_ERROR || major < 4 || (major == 4 && minor < 5) ||
        !IsDesktopVersionSupported(version.c_str())) {
        error = "GL_VERSION=" + version + ": desktop OpenGL 4.5 or later is required";
        return fail();
    }

    gl_ = new (std::nothrow) DesktopFunctions;
    if (!gl_) {
        error = "Could not allocate the OpenGL function table";
        return fail();
    }
    auto& api = *gl_;
#define LOAD(type, name)                                                              \
    api.name = reinterpret_cast<type>(SDL_GL_GetProcAddress(#name));                  \
    if (!api.name) { error = "Missing OpenGL 4.5 entry point " #name; return fail(); }
    DK_DESKTOP_GL_FUNCTIONS(LOAD)
#undef LOAD

    GLint context_flags{};
    glGetIntegerv(GL_CONTEXT_FLAGS, &context_flags);
    debug_enabled_ = IsGlDebugEnabled() || (context_flags & GL_CONTEXT_FLAG_DEBUG_BIT) != 0;
    if (debug_enabled_) {
        glEnable(GL_DEBUG_OUTPUT);
        glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
        api.glDebugMessageCallback(OnGlDebugMessage, nullptr);
        api.glDebugMessageControl(GL_DONT_CARE, GL_DONT_CARE, GL_DEBUG_SEVERITY_NOTIFICATION, 0, nullptr, GL_FALSE);
    }

    program_ = LinkDesktopProgram(api, DesktopFragmentShaderSource(), error);
    if (!program_) return fail();
    final_size_location_ = api.glGetUniformLocation(program_, "u_size");
    final_mode_location_ = api.glGetUniformLocation(program_, "u_mode");
    final_grade_location_ = api.glGetUniformLocation(program_, "u_grade");
    final_grade_on_location_ = api.glGetUniformLocation(program_, "u_grade_on");
    final_sharpen_location_ = api.glGetUniformLocation(program_, "u_sharpen");
    final_bloom_location_ = api.glGetUniformLocation(program_, "u_bloom");
    final_subpixel_rect_location_ = api.glGetUniformLocation(program_, "u_subpixel_rect");
    final_subpixel_shift_location_ = api.glGetUniformLocation(program_, "u_subpixel_shift");
    // xBR is optional: without it, frames fall back to smooth scaling.
    std::string xbr_error;
    xbr_program_ = LinkDesktopProgram(api, DesktopXbrShaderSource(), xbr_error);
    if (xbr_program_) {
        xbr_size_location_ = api.glGetUniformLocation(xbr_program_, "u_size");
    }
    // Bloom is optional: without it, frames present without glow.
    std::string bloom_error;
    bloom_extract_program_ = LinkDesktopProgram(api, DesktopBloomExtractShaderSource(), bloom_error);
    bloom_blur_program_ = LinkDesktopProgram(api, DesktopBloomBlurShaderSource(), bloom_error);
    if (bloom_extract_program_ && bloom_blur_program_) {
        bloom_extract_size_location_ = api.glGetUniformLocation(bloom_extract_program_, "u_out_size");
        bloom_blur_size_location_ = api.glGetUniformLocation(bloom_blur_program_, "u_out_size");
        bloom_blur_dir_location_ = api.glGetUniformLocation(bloom_blur_program_, "u_dir");
        api.glCreateSamplers(1, &bloom_sampler_);
        if (bloom_sampler_) {
            api.glSamplerParameteri(bloom_sampler_, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            api.glSamplerParameteri(bloom_sampler_, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            api.glSamplerParameteri(bloom_sampler_, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            api.glSamplerParameteri(bloom_sampler_, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
    } else {
        if (bloom_extract_program_) api.glDeleteProgram(bloom_extract_program_);
        if (bloom_blur_program_) api.glDeleteProgram(bloom_blur_program_);
        bloom_extract_program_ = bloom_blur_program_ = 0;
        bloom_unavailable_ = true;
    }
    std::string overlay_error;
    overlay_program_ = LinkDesktopProgram(api, DesktopOverlayShaderSource(), overlay_error);
    if (overlay_program_) {
        overlay_kind_location_ = api.glGetUniformLocation(overlay_program_, "u_kind");
        overlay_frame_size_location_ = api.glGetUniformLocation(overlay_program_, "u_frame_size");
        overlay_rect_location_ = api.glGetUniformLocation(overlay_program_, "u_rect");
        overlay_stroke_location_ = api.glGetUniformLocation(overlay_program_, "u_stroke");
        overlay_fill_location_ = api.glGetUniformLocation(overlay_program_, "u_fill");
    }
    palette_program_ = LinkDesktopProgram(api, DesktopPaletteShaderSource(), error);
    if (!palette_program_) return fail();
    palette_fog_on_location_ = api.glGetUniformLocation(palette_program_, "u_fog_on");
    palette_fog_origin_location_ = api.glGetUniformLocation(palette_program_, "u_fog_origin");
    palette_fog_grid_location_ = api.glGetUniformLocation(palette_program_, "u_fog_grid_size");
    palette_fog_clip_location_ = api.glGetUniformLocation(palette_program_, "u_fog_clip");
    palette_key_zero_location_ = api.glGetUniformLocation(palette_program_, "u_key_zero_alpha");
    api.glCreateTextures(GL_TEXTURE_2D, 1, &palette_texture_);
    SetSampling(api, palette_texture_, GL_NEAREST);
    api.glTextureStorage2D(palette_texture_, 1, GL_RGBA8, 256, 1);
    palette_uploaded_ = false;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &default_framebuffer_);

    // One full-screen strip: x, y, u, v. Texture row 0 is the top of the frame.
    constexpr GLfloat quad[]{
        -1.0f, 1.0f, 0.0f, 0.0f,
        -1.0f, -1.0f, 0.0f, 1.0f,
        1.0f, 1.0f, 1.0f, 0.0f,
        1.0f, -1.0f, 1.0f, 1.0f,
    };
    api.glCreateVertexArrays(1, &vertex_array_);
    api.glCreateBuffers(1, &vertex_buffer_);
    api.glNamedBufferStorage(vertex_buffer_, sizeof(quad), quad, 0);
    constexpr GLsizei stride = 4 * sizeof(GLfloat);
    api.glVertexArrayVertexBuffer(vertex_array_, 0, vertex_buffer_, 0, stride);
    api.glEnableVertexArrayAttrib(vertex_array_, kPositionAttribute);
    api.glVertexArrayAttribFormat(vertex_array_, kPositionAttribute, 2, GL_FLOAT, GL_FALSE, 0);
    api.glVertexArrayAttribBinding(vertex_array_, kPositionAttribute, 0);
    api.glEnableVertexArrayAttrib(vertex_array_, kUvAttribute);
    api.glVertexArrayAttribFormat(vertex_array_, kUvAttribute, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(GLfloat));
    api.glVertexArrayAttribBinding(vertex_array_, kUvAttribute, 0);
    api.glBindVertexArray(vertex_array_);
    api.glUseProgram(program_);
    api.glActiveTexture(GL_TEXTURE0);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DITHER);

    GLint double_buffered{}, red{}, green{}, blue{};
    SDL_GL_GetAttribute(SDL_GL_DOUBLEBUFFER, &double_buffered);
    SDL_GL_GetAttribute(SDL_GL_RED_SIZE, &red);
    SDL_GL_GetAttribute(SDL_GL_GREEN_SIZE, &green);
    SDL_GL_GetAttribute(SDL_GL_BLUE_SIZE, &blue);
    if (const auto code = glGetError(); code != GL_NO_ERROR || !double_buffered ||
        red < 8 || green < 8 || blue < 8) {
        error = "GL_VERSION=" + version + ": double-buffered RGB8 OpenGL 4.5 setup failed";
        if (code != GL_NO_ERROR) error += " (" + GlError(code) + ")";
        return fail();
    }

    if (!SDL_GL_SetSwapInterval(-1)) SDL_GL_SetSwapInterval(1);
    swap_interval_ = QuerySwapInterval();
    const bool core = (profile & GL_CONTEXT_CORE_PROFILE_BIT) != 0;
    info = std::string("OpenGL vendor=") + GlString(GL_VENDOR) + " renderer=" + GlString(GL_RENDERER) +
           " version=" + version + (core ? " (core)" : " (compatibility)") +
           " swap interval=" + std::to_string(swap_interval_) + (xbr_program_ ? "" : " xBR unavailable: " + xbr_error);
    return true;
}

void Presenter::Close() {
    if (context_) {
        // Normally this context stays current for the lifetime of the window.
        // Deleting the context also frees its objects if it cannot be rebound.
        if (gl_ && (SDL_GL_GetCurrentContext() == context_ ||
                    SDL_GL_MakeCurrent(window_, Context(context_)))) {
            ReleaseFrame();
            auto& api = *gl_;
            if (vertex_buffer_ && api.glDeleteBuffers) api.glDeleteBuffers(1, &vertex_buffer_);
            if (vertex_array_ && api.glDeleteVertexArrays) api.glDeleteVertexArrays(1, &vertex_array_);
            if (palette_texture_) glDeleteTextures(1, &palette_texture_);
            if (backdrop_texture_) glDeleteTextures(1, &backdrop_texture_);
            if (movie_texture_) glDeleteTextures(1, &movie_texture_);
            if (palette_program_ && api.glDeleteProgram) api.glDeleteProgram(palette_program_);
            if (bloom_sampler_ && api.glDeleteSamplers) api.glDeleteSamplers(1, &bloom_sampler_);
            if (bloom_extract_program_ && api.glDeleteProgram) api.glDeleteProgram(bloom_extract_program_);
            if (bloom_blur_program_ && api.glDeleteProgram) api.glDeleteProgram(bloom_blur_program_);
            if (overlay_program_ && api.glDeleteProgram) api.glDeleteProgram(overlay_program_);
            if (program_ && api.glDeleteProgram) api.glDeleteProgram(program_);
            if (xbr_program_ && api.glDeleteProgram) api.glDeleteProgram(xbr_program_);
        }
        SDL_GL_DestroyContext(Context(context_));
    }
    delete gl_;
    gl_ = nullptr;
    texture_ = program_ = vertex_array_ = vertex_buffer_ = 0;
    xbr_program_ = xbr_texture_ = xbr_framebuffer_ = 0;
    palette_program_ = palette_texture_ = index_texture_ = palette_framebuffer_ = 0;
    fog_corners_texture_ = fog_mask_texture_ = 0;
    fog_grid_w_ = fog_grid_h_ = fog_mask_w_ = fog_mask_h_ = 0;
    fog_layer_ = {};
    fog_was_active_ = false;
    subpixel_scroll_ = {};
    backdrop_width_ = backdrop_height_ = 0;
    backdrop_active_ = backdrop_was_active_ = false;
    pending_backdrop_rgba_.clear();
    pending_backdrop_w_ = pending_backdrop_h_ = 0;
    pending_backdrop_dirty_ = false;
    movie_texture_ = 0;
    movie_width_ = movie_height_ = 0;
    subpixel_scroll_ = {};
    cached_fog_corners_.clear();
    bloom_extract_program_ = bloom_blur_program_ = bloom_sampler_ = overlay_program_ = 0;
    overlays_.clear();
    bloom_textures_.fill(0);
    bloom_framebuffers_.fill(0);
    bloom_width_ = bloom_height_ = 0;
    bloom_valid_ = false;
    bloom_unavailable_ = false;
    palette_uploaded_ = false;
    upload_pbo_ = 0;
    upload_mapped_ = nullptr;
    upload_slot_bytes_ = 0;
    upload_slot_index_ = 0;
    upload_fences_.fill(nullptr);
    upload_ring_disabled_ = false;
    debug_enabled_ = false;
    shadow_pixels_.clear();
    shadow_bpp_ = 0;
    shadow_valid_ = false;
    xbr_valid_ = false;
    width_ = height_ = 0;
    context_ = nullptr;
    window_ = nullptr;
    swap_interval_ = 0;
}

bool Presenter::AllocateFrame(int width, int height, bool linear, std::string& error) {
    ReleaseFrame();
    if (!gl_ || SDL_GL_GetCurrentContext() != context_) {
        error = "frame texture allocation: OpenGL context is not current";
        return false;
    }
    GLint max_size{};
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_size);
    const auto query_error = glGetError();
    if (query_error != GL_NO_ERROR || width <= 0 || height <= 0 || width > max_size || height > max_size) {
        error = "frame texture size " + std::to_string(width) + "x" + std::to_string(height) +
                " is unsupported (GL_MAX_TEXTURE_SIZE=" + std::to_string(max_size) + ")";
        if (query_error != GL_NO_ERROR) error += ": " + GlError(query_error);
        return false;
    }

    active_filter_ = has_options_ ? options_.filter : (linear ? Filter::linear : Filter::nearest);
    if (active_filter_ == Filter::xbr && (!xbr_program_ || width * 2 > max_size || height * 2 > max_size))
        active_filter_ = Filter::linear;

    auto& api = *gl_;
    api.glCreateTextures(GL_TEXTURE_2D, 1, &texture_);
    SetSampling(api, texture_, active_filter_ == Filter::linear ? GL_LINEAR : GL_NEAREST);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    api.glTextureStorage2D(texture_, 1, GL_RGBA8, width, height);
    auto code = glGetError();
    if (!texture_ || code != GL_NO_ERROR) {
        error = "GL_RGBA8 frame texture setup failed";
        if (code != GL_NO_ERROR) error += ": " + GlError(code);
        ReleaseFrame();
        return false;
    }

    if (active_filter_ == Filter::xbr) {
        // The xBR pass renders the frame at twice its size into this texture,
        // which the final pass then scales smoothly into the window.
        api.glCreateTextures(GL_TEXTURE_2D, 1, &xbr_texture_);
        SetSampling(api, xbr_texture_, GL_LINEAR);
        api.glTextureStorage2D(xbr_texture_, 1, GL_RGBA8, width * 2, height * 2);
        api.glCreateFramebuffers(1, &xbr_framebuffer_);
        api.glNamedFramebufferTexture(xbr_framebuffer_, GL_COLOR_ATTACHMENT0, xbr_texture_, 0);
        const bool complete =
            api.glCheckNamedFramebufferStatus(xbr_framebuffer_, GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        code = glGetError();
        if (!complete || code != GL_NO_ERROR) {
            // Keep the frame and scale it smoothly instead.
            api.glDeleteFramebuffers(1, &xbr_framebuffer_);
            glDeleteTextures(1, &xbr_texture_);
            xbr_framebuffer_ = xbr_texture_ = 0;
            active_filter_ = Filter::linear;
            SetSampling(api, texture_, GL_LINEAR);
            while (glGetError() != GL_NO_ERROR) {}
        }
    }
    api.glBindTextureUnit(0, texture_);
    width_ = width;
    height_ = height;
    return true;
}

void Presenter::ReleaseUploadRing() {
    if (gl_ && SDL_GL_GetCurrentContext() == context_) {
        auto& api = *gl_;
        for (auto& fence : upload_fences_) {
            if (fence && api.glDeleteSync) api.glDeleteSync(static_cast<GLsync>(fence));
        }
        if (upload_pbo_) {
            if (upload_mapped_ && api.glUnmapNamedBuffer) api.glUnmapNamedBuffer(upload_pbo_);
            if (api.glDeleteBuffers) api.glDeleteBuffers(1, &upload_pbo_);
        }
    }
    upload_pbo_ = 0;
    upload_mapped_ = nullptr;
    upload_slot_bytes_ = 0;
    upload_slot_index_ = 0;
    upload_fences_.fill(nullptr);
    upload_ring_disabled_ = false;
}

bool Presenter::EnsureUploadRing(std::size_t frame_bytes) {
    if (upload_ring_disabled_ || frame_bytes == 0 || !gl_) return false;
    const std::size_t aligned_slot = (frame_bytes + 255U) & ~std::size_t{255U};
    if (upload_pbo_ && upload_mapped_ && upload_slot_bytes_ >= aligned_slot) return true;

    ReleaseUploadRing();
    auto& api = *gl_;
    const auto total_bytes = static_cast<GLsizeiptr>(aligned_slot * kUploadRingSlots);
    constexpr GLbitfield flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
    api.glCreateBuffers(1, &upload_pbo_);
    if (!upload_pbo_) {
        upload_ring_disabled_ = true;
        return false;
    }
    api.glNamedBufferStorage(upload_pbo_, total_bytes, nullptr, flags);
    void* mapped = api.glMapNamedBufferRange(upload_pbo_, 0, total_bytes, flags);
    if (!mapped || glGetError() != GL_NO_ERROR) {
        if (mapped) api.glUnmapNamedBuffer(upload_pbo_);
        api.glDeleteBuffers(1, &upload_pbo_);
        upload_pbo_ = 0;
        while (glGetError() != GL_NO_ERROR) {}
        upload_ring_disabled_ = true;
        return false;
    }
    upload_mapped_ = static_cast<std::uint8_t*>(mapped);
    upload_slot_bytes_ = aligned_slot;
    upload_slot_index_ = 0;
    return true;
}

bool Presenter::ComputeDirtyRect(const void* frame_data, int bpp, int& x, int& y, int& rw, int& rh) {
    const auto* src = static_cast<const std::uint8_t*>(frame_data);
    const std::size_t row_bytes = static_cast<std::size_t>(width_) * static_cast<std::size_t>(bpp);
    const std::size_t total_bytes = row_bytes * static_cast<std::size_t>(height_);
    if (!shadow_valid_ || shadow_bpp_ != bpp || shadow_pixels_.size() != total_bytes) {
        shadow_pixels_.resize(total_bytes);
        std::memcpy(shadow_pixels_.data(), src, total_bytes);
        shadow_bpp_ = bpp;
        shadow_valid_ = true;
        x = 0;
        y = 0;
        rw = width_;
        rh = height_;
        return true;
    }

    int y0 = height_;
    int y1 = -1;
    int x0 = width_;
    int x1 = -1;
    auto* shadow = shadow_pixels_.data();

    for (int row = 0; row < height_; ++row) {
        const auto* srow = src + static_cast<std::size_t>(row) * row_bytes;
        auto* drow = shadow + static_cast<std::size_t>(row) * row_bytes;
        if (std::memcmp(srow, drow, row_bytes) == 0) continue;
        if (row < y0) y0 = row;
        y1 = row;
        if (x0 > 0) {
            for (int col = 0; col < x0; ++col) {
                const std::size_t off = static_cast<std::size_t>(col) * static_cast<std::size_t>(bpp);
                if (bpp == 1 ? (srow[off] != drow[off])
                             : (std::memcmp(srow + off, drow + off, static_cast<std::size_t>(bpp)) != 0)) {
                    x0 = col;
                    break;
                }
            }
        }
        if (x1 < width_ - 1) {
            for (int col = width_ - 1; col > x1; --col) {
                const std::size_t off = static_cast<std::size_t>(col) * static_cast<std::size_t>(bpp);
                if (bpp == 1 ? (srow[off] != drow[off])
                             : (std::memcmp(srow + off, drow + off, static_cast<std::size_t>(bpp)) != 0)) {
                    x1 = col;
                    break;
                }
            }
        }
    }

    if (y1 < y0) return false;
    rw = x1 - x0 + 1;
    rh = y1 - y0 + 1;
    // If most of the frame changed (e.g. scrolling), upload full frame in one contiguous copy.
    if (static_cast<std::size_t>(rw) * static_cast<std::size_t>(rh) * 4U >=
        static_cast<std::size_t>(width_) * static_cast<std::size_t>(height_) * 3U) {
        x = 0;
        y = 0;
        rw = width_;
        rh = height_;
        std::memcpy(shadow, src, total_bytes);
        return true;
    }

    x = x0;
    y = y0;
    const std::size_t copy_bytes = static_cast<std::size_t>(rw) * static_cast<std::size_t>(bpp);
    const std::size_t x_off = static_cast<std::size_t>(x0) * static_cast<std::size_t>(bpp);
    for (int row = y0; row <= y1; ++row) {
        const std::size_t row_off = static_cast<std::size_t>(row) * row_bytes + x_off;
        std::memcpy(shadow + row_off, src + row_off, copy_bytes);
    }
    return true;
}

void Presenter::UploadTextureRect(unsigned target_texture, unsigned format, int bpp, int alignment,
                                  const void* frame_data, int x, int y, int rw, int rh) {
    auto& api = *gl_;
    const auto* src = static_cast<const std::uint8_t*>(frame_data);
    const std::size_t full_row_bytes = static_cast<std::size_t>(width_) * static_cast<std::size_t>(bpp);
    const std::size_t rect_row_bytes = static_cast<std::size_t>(rw) * static_cast<std::size_t>(bpp);
    const std::size_t upload_bytes = rect_row_bytes * static_cast<std::size_t>(rh);
    const std::size_t ring_bytes = full_row_bytes * static_cast<std::size_t>(height_);

    if (EnsureUploadRing(ring_bytes)) {
        const std::size_t slot = upload_slot_index_;
        if (auto* fence = static_cast<GLsync>(upload_fences_[slot])) {
            while (true) {
                const GLenum status = api.glClientWaitSync(fence, GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ULL);
                if (status != GL_TIMEOUT_EXPIRED) break;
            }
            api.glDeleteSync(fence);
            upload_fences_[slot] = nullptr;
        }
        const std::size_t offset = slot * upload_slot_bytes_;
        auto* dst = upload_mapped_ + offset;
        if (x == 0 && rw == width_) {
            std::memcpy(dst, src + static_cast<std::size_t>(y) * full_row_bytes, upload_bytes);
        } else {
            const std::size_t x_off = static_cast<std::size_t>(x) * static_cast<std::size_t>(bpp);
            for (int row = 0; row < rh; ++row) {
                std::memcpy(dst + static_cast<std::size_t>(row) * rect_row_bytes,
                            src + static_cast<std::size_t>(y + row) * full_row_bytes + x_off,
                            rect_row_bytes);
            }
        }
        api.glBindBuffer(GL_PIXEL_UNPACK_BUFFER, upload_pbo_);
        if (alignment != 4) glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
        api.glTextureSubImage2D(target_texture, 0, x, y, rw, rh, format, GL_UNSIGNED_BYTE,
                                reinterpret_cast<const void*>(static_cast<std::uintptr_t>(offset)));
        if (alignment != 4) glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        api.glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
        upload_fences_[slot] = api.glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        upload_slot_index_ = (slot + 1) % kUploadRingSlots;
        return;
    }

    if (alignment != 4) glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
    if (x == 0 && rw == width_) {
        api.glTextureSubImage2D(target_texture, 0, 0, y, rw, rh, format, GL_UNSIGNED_BYTE,
                                src + static_cast<std::size_t>(y) * full_row_bytes);
    } else {
        glPixelStorei(GL_UNPACK_ROW_LENGTH, width_);
        const std::size_t start_off =
            static_cast<std::size_t>(y) * full_row_bytes + static_cast<std::size_t>(x) * static_cast<std::size_t>(bpp);
        api.glTextureSubImage2D(target_texture, 0, x, y, rw, rh, format, GL_UNSIGNED_BYTE, src + start_off);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    }
    if (alignment != 4) glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
}

void Presenter::ReleaseBloomTargets() {
    if (gl_ && SDL_GL_GetCurrentContext() == context_) {
        for (auto& fbo : bloom_framebuffers_) {
            if (fbo && gl_->glDeleteFramebuffers) gl_->glDeleteFramebuffers(1, &fbo);
        }
        for (auto& tex : bloom_textures_) {
            if (tex) glDeleteTextures(1, &tex);
        }
    }
    bloom_textures_.fill(0);
    bloom_framebuffers_.fill(0);
    bloom_width_ = bloom_height_ = 0;
    bloom_valid_ = false;
}

bool Presenter::EnsureBloomTargets() {
    if (bloom_unavailable_ || !bloom_extract_program_ || !bloom_blur_program_ || !gl_) return false;
    const int bw = std::max(1, width_ / 4);
    const int bh = std::max(1, height_ / 4);
    if (bloom_textures_[0] && bloom_textures_[1] && bloom_framebuffers_[0] && bloom_framebuffers_[1] &&
        bloom_width_ == bw && bloom_height_ == bh) {
        return true;
    }

    ReleaseBloomTargets();
    auto& api = *gl_;
    api.glCreateTextures(GL_TEXTURE_2D, 2, bloom_textures_.data());
    api.glCreateFramebuffers(2, bloom_framebuffers_.data());
    bool ok = true;
    for (int i = 0; i < 2; ++i) {
        SetSampling(api, bloom_textures_[i], GL_LINEAR);
        api.glTextureStorage2D(bloom_textures_[i], 1, GL_RGBA16F, bw, bh);
        api.glNamedFramebufferTexture(bloom_framebuffers_[i], GL_COLOR_ATTACHMENT0, bloom_textures_[i], 0);
        if (api.glCheckNamedFramebufferStatus(bloom_framebuffers_[i], GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
            ok = false;
    }
    if (!ok || glGetError() != GL_NO_ERROR) {
        ReleaseBloomTargets();
        while (glGetError() != GL_NO_ERROR) {}
        bloom_unavailable_ = true;
        return false;
    }
    bloom_width_ = bw;
    bloom_height_ = bh;
    bloom_valid_ = false;
    return true;
}

void Presenter::SetOverlays(const std::vector<OverlayCommand>& overlays) {
    overlays_ = overlays;
}

void Presenter::ClearOverlays() noexcept {
    overlays_.clear();
}

void Presenter::SetFogLayer(const FogLayer& fog) noexcept {
    fog_layer_ = fog;
}

void Presenter::ClearFogLayer() noexcept {
    fog_layer_ = {};
}

void Presenter::SetShellBackdrop(const std::uint32_t* rgba, int width, int height) {
    if (!rgba || width <= 0 || height <= 0) {
        ClearShellBackdrop();
        return;
    }
    const std::size_t count = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    if (!backdrop_active_ || pending_backdrop_w_ != width || pending_backdrop_h_ != height ||
        pending_backdrop_rgba_.size() != count ||
        std::memcmp(pending_backdrop_rgba_.data(), rgba, count * sizeof(std::uint32_t)) != 0) {
        pending_backdrop_rgba_.assign(rgba, rgba + count);
        pending_backdrop_w_ = width;
        pending_backdrop_h_ = height;
        pending_backdrop_dirty_ = true;
    }
    backdrop_active_ = true;
}

void Presenter::ClearShellBackdrop() noexcept {
    backdrop_active_ = false;
}

void Presenter::ReleaseMovieFrame() noexcept {
    if (movie_texture_ && context_ && SDL_GL_GetCurrentContext() == context_) {
        glDeleteTextures(1, &movie_texture_);
    }
    movie_texture_ = 0;
    movie_width_ = movie_height_ = 0;
}

void Presenter::SetSubpixelScroll(const SubpixelScroll& scroll) noexcept {
    subpixel_scroll_ = scroll;
}

void Presenter::ClearSubpixelScroll() noexcept {
    subpixel_scroll_ = {};
}

bool Presenter::DrawMovieFrame(const std::uint8_t* bgra, int width, int height,
                               int drawable_width, int drawable_height, std::string* error) {
    if (!gl_ || !program_ || !bgra || width <= 0 || height <= 0 ||
        drawable_width <= 0 || drawable_height <= 0 ||
        SDL_GL_GetCurrentContext() != context_) {
        if (error) *error = "movie frame draw: invalid texture, drawable or OpenGL context";
        return false;
    }
    auto& api = *gl_;
    if (!movie_texture_ || movie_width_ != width || movie_height_ != height) {
        if (movie_texture_) glDeleteTextures(1, &movie_texture_);
        api.glCreateTextures(GL_TEXTURE_2D, 1, &movie_texture_);
        SetSampling(api, movie_texture_, GL_LINEAR);
        api.glTextureStorage2D(movie_texture_, 1, GL_RGBA8, width, height);
        movie_width_ = width;
        movie_height_ = height;
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    api.glTextureSubImage2D(movie_texture_, 0, 0, 0, width, height, GL_BGRA, GL_UNSIGNED_BYTE, bgra);

    const Viewport vp = FitViewport(width, height, drawable_width, drawable_height);
    api.glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(default_framebuffer_));
    api.glBindVertexArray(vertex_array_);
    api.glUseProgram(program_);
    api.glBindTextureUnit(0, movie_texture_);
    api.glBindTextureUnit(1, 0);
    api.glProgramUniform1i(program_, final_mode_location_, 0);
    api.glProgramUniform2f(program_, final_size_location_,
                           static_cast<GLfloat>(width), static_cast<GLfloat>(height));
    api.glProgramUniform1f(program_, final_sharpen_location_, 0.0f);
    api.glProgramUniform1f(program_, final_bloom_location_, 0.0f);
    api.glProgramUniform1i(program_, final_grade_on_location_, 0);
    api.glProgramUniform4f(program_, final_subpixel_rect_location_, 0.0f, 0.0f, 0.0f, 0.0f);
    api.glProgramUniform2f(program_, final_subpixel_shift_location_, 0.0f, 0.0f);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glViewport(vp.x, drawable_height - vp.y - vp.h, vp.w, vp.h);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    api.glBindTextureUnit(0, texture_);
    if (!error && !debug_enabled_) return true;
    const auto code = glGetError();
    if (code == GL_NO_ERROR) return true;
    if (error) *error = "movie frame draw: " + GlError(code);
    return false;
}

void Presenter::RenderOverlays(Viewport viewport, int drawable_height) {
    if (!overlay_program_ || overlays_.empty() || width_ <= 0 || height_ <= 0) return;
    auto& api = *gl_;
    api.glUseProgram(overlay_program_);
    api.glProgramUniform2f(overlay_program_, overlay_frame_size_location_,
                           static_cast<GLfloat>(width_), static_cast<GLfloat>(height_));
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_SCISSOR_TEST);
    const bool subpixel_on = !backdrop_active_ && active_filter_ != Filter::nearest &&
                             subpixel_scroll_.clip_w > 0 && subpixel_scroll_.clip_h > 0 &&
                             (subpixel_scroll_.offset_x != 0.0f || subpixel_scroll_.offset_y != 0.0f);
    for (const auto& cmd : overlays_) {
        const int cx0 = std::clamp(cmd.clip_x, 0, width_);
        const int cy0 = std::clamp(cmd.clip_y, 0, height_);
        const int cx1 = std::clamp(cmd.clip_w > 0 ? cmd.clip_x + cmd.clip_w : width_, cx0, width_);
        const int cy1 = std::clamp(cmd.clip_h > 0 ? cmd.clip_y + cmd.clip_h : height_, cy0, height_);
        if (cx1 <= cx0 || cy1 <= cy0) continue;
        const int sx0 = viewport.x + static_cast<int>(std::floor(static_cast<double>(cx0) * viewport.w / width_));
        const int sx1 = viewport.x + static_cast<int>(std::ceil(static_cast<double>(cx1) * viewport.w / width_));
        const int wy0 = viewport.y + static_cast<int>(std::floor(static_cast<double>(cy0) * viewport.h / height_));
        const int wy1 = viewport.y + static_cast<int>(std::ceil(static_cast<double>(cy1) * viewport.h / height_));
        const int sy0 = drawable_height - wy1;
        const int sw = sx1 - sx0;
        const int sh = wy1 - wy0;
        if (sw <= 0 || sh <= 0) continue;
        glScissor(sx0, sy0, sw, sh);
        float rx = cmd.x;
        float ry = cmd.y;
        float rw = cmd.w;
        float rh = cmd.h;
        if (subpixel_on &&
            cmd.clip_x == subpixel_scroll_.clip_x && cmd.clip_y == subpixel_scroll_.clip_y &&
            cmd.clip_w == subpixel_scroll_.clip_w && cmd.clip_h == subpixel_scroll_.clip_h) {
            rx -= subpixel_scroll_.offset_x;
            ry -= subpixel_scroll_.offset_y;
            if (cmd.kind == OverlayCommand::Kind::Line) {
                rw -= subpixel_scroll_.offset_x;
                rh -= subpixel_scroll_.offset_y;
            }
        }
        api.glProgramUniform1i(overlay_program_, overlay_kind_location_, static_cast<int>(cmd.kind));
        api.glProgramUniform4f(overlay_program_, overlay_rect_location_, rx, ry, rw, rh);
        api.glProgramUniform4f(overlay_program_, overlay_stroke_location_, cmd.r, cmd.g, cmd.b, cmd.a);
        api.glProgramUniform4f(overlay_program_, overlay_fill_location_, cmd.fill_r, cmd.fill_g, cmd.fill_b, cmd.fill_a);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
}

void Presenter::ReleaseFrame() {
    ReleaseUploadRing();
    ReleaseBloomTargets();
    overlays_.clear();
    if (gl_ && SDL_GL_GetCurrentContext() == context_) {
        if (fog_corners_texture_) glDeleteTextures(1, &fog_corners_texture_);
        if (fog_mask_texture_) glDeleteTextures(1, &fog_mask_texture_);
        if (palette_framebuffer_) gl_->glDeleteFramebuffers(1, &palette_framebuffer_);
        if (index_texture_) glDeleteTextures(1, &index_texture_);
        if (xbr_framebuffer_) gl_->glDeleteFramebuffers(1, &xbr_framebuffer_);
        if (xbr_texture_) glDeleteTextures(1, &xbr_texture_);
        if (backdrop_texture_) glDeleteTextures(1, &backdrop_texture_);
        if (movie_texture_) glDeleteTextures(1, &movie_texture_);
        if (texture_) glDeleteTextures(1, &texture_);
    }
    texture_ = xbr_texture_ = xbr_framebuffer_ = index_texture_ = palette_framebuffer_ = 0;
    fog_corners_texture_ = fog_mask_texture_ = 0;
    fog_grid_w_ = fog_grid_h_ = fog_mask_w_ = fog_mask_h_ = 0;
    fog_layer_ = {};
    fog_was_active_ = false;
    backdrop_texture_ = 0;
    backdrop_width_ = backdrop_height_ = 0;
    backdrop_active_ = backdrop_was_active_ = false;
    pending_backdrop_rgba_.clear();
    pending_backdrop_w_ = pending_backdrop_h_ = 0;
    pending_backdrop_dirty_ = false;
    movie_texture_ = 0;
    movie_width_ = movie_height_ = 0;
    subpixel_scroll_ = {};
    cached_fog_corners_.clear();
    shadow_pixels_.clear();
    shadow_bpp_ = 0;
    shadow_valid_ = false;
    xbr_valid_ = false;
    width_ = height_ = 0;
}

bool Presenter::PresentCurrentTexture(Viewport viewport, int drawable_height, bool dirty,
                                      int dx, int dy, int dw, int dh, std::string* error) {
    auto& api = *gl_;
    const auto w = static_cast<GLfloat>(width_);
    const auto h = static_cast<GLfloat>(height_);
    api.glBindVertexArray(vertex_array_);
    api.glBindTextureUnit(0, texture_);

    int mode = 0;
    if (active_filter_ == Filter::xbr) {
        if (!xbr_valid_ || dirty) {
            api.glUseProgram(xbr_program_);
            api.glProgramUniform2f(xbr_program_, xbr_size_location_, w, h);
            api.glBindFramebuffer(GL_FRAMEBUFFER, xbr_framebuffer_);
            glViewport(0, 0, width_ * 2, height_ * 2);
            const bool partial = xbr_valid_ && (dx > 0 || dy > 0 || dw < width_ || dh < height_);
            if (partial) {
                // 2xBR samples up to +/-2 source texels around each pixel.
                const int sx0 = std::max(0, dx - 2) * 2;
                const int sy0 = std::max(0, dy - 2) * 2;
                const int sx1 = std::min(width_, dx + dw + 2) * 2;
                const int sy1 = std::min(height_, dy + dh + 2) * 2;
                glEnable(GL_SCISSOR_TEST);
                glScissor(sx0, sy0, sx1 - sx0, sy1 - sy0);
                glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
                glDisable(GL_SCISSOR_TEST);
            } else {
                glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            }
            api.glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(default_framebuffer_));
            xbr_valid_ = true;
        }
        api.glBindTextureUnit(0, xbr_texture_);
    } else if (active_filter_ == Filter::catmull_rom) {
        mode = 1;
    } else if (active_filter_ == Filter::lanczos) {
        mode = 2;
    }

    const auto& o = has_options_ ? options_ : PresentOptions{};
    const float requested_bloom = std::clamp(o.bloom, 0.0f, 1.0f);
    float active_bloom = 0.0f;
    if (requested_bloom > 0.0f && EnsureBloomTargets()) {
        if (!bloom_valid_ || dirty) {
            const auto bw = static_cast<GLfloat>(bloom_width_);
            const auto bh = static_cast<GLfloat>(bloom_height_);
            glViewport(0, 0, bloom_width_, bloom_height_);
            // Pass 1: quarter-res emissive bright extraction from texture_ -> bloom[0].
            // Bind a linear sampler so all 16 source texels per quarter-res pixel contribute
            // even when texture_ uses GL_NEAREST (prevents 1-pixel spark/laser shimmer).
            api.glUseProgram(bloom_extract_program_);
            api.glProgramUniform2f(bloom_extract_program_, bloom_extract_size_location_, bw, bh);
            api.glBindTextureUnit(0, texture_);
            if (bloom_sampler_) api.glBindSampler(0, bloom_sampler_);
            api.glBindFramebuffer(GL_FRAMEBUFFER, bloom_framebuffers_[0]);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            if (bloom_sampler_) api.glBindSampler(0, 0);
            // Pass 2: horizontal Gaussian blur bloom[0] -> bloom[1].
            api.glUseProgram(bloom_blur_program_);
            api.glProgramUniform2f(bloom_blur_program_, bloom_blur_size_location_, bw, bh);
            api.glProgramUniform2f(bloom_blur_program_, bloom_blur_dir_location_, 1.0f, 0.0f);
            api.glBindTextureUnit(0, bloom_textures_[0]);
            api.glBindFramebuffer(GL_FRAMEBUFFER, bloom_framebuffers_[1]);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            // Pass 3: vertical Gaussian blur bloom[1] -> bloom[0].
            api.glProgramUniform2f(bloom_blur_program_, bloom_blur_dir_location_, 0.0f, 1.0f);
            api.glBindTextureUnit(0, bloom_textures_[1]);
            api.glBindFramebuffer(GL_FRAMEBUFFER, bloom_framebuffers_[0]);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            api.glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(default_framebuffer_));
            bloom_valid_ = true;
        }
        active_bloom = requested_bloom;
    }

    api.glBindTextureUnit(0, active_filter_ == Filter::xbr ? xbr_texture_ : texture_);
    api.glBindTextureUnit(1, active_bloom > 0.0f ? bloom_textures_[0] : 0);
    api.glUseProgram(program_);
    api.glProgramUniform1i(program_, final_mode_location_, mode);
    const GLfloat tex_w = active_filter_ == Filter::xbr ? w * 2.0f : w;
    const GLfloat tex_h = active_filter_ == Filter::xbr ? h * 2.0f : h;
    api.glProgramUniform2f(program_, final_size_location_, tex_w, tex_h);
    const bool allow_sharpen = active_filter_ == Filter::linear || active_filter_ == Filter::xbr;
    const float sharpen = allow_sharpen ? std::clamp(o.sharpen, 0.0f, 1.0f) : 0.0f;
    api.glProgramUniform1f(program_, final_sharpen_location_, sharpen);
    api.glProgramUniform1f(program_, final_bloom_location_, active_bloom);
    const bool grade = o.contrast != 1.0f || o.saturation != 1.0f || o.brightness != 1.0f || o.gamma != 1.0f;
    api.glProgramUniform1i(program_, final_grade_on_location_, grade ? 1 : 0);
    api.glProgramUniform4f(program_, final_grade_location_, o.contrast, o.saturation, o.brightness,
                           o.gamma > 0.0f ? 1.0f / o.gamma : 1.0f);
    const bool subpixel_on = !backdrop_active_ && active_filter_ != Filter::nearest &&
                             subpixel_scroll_.clip_w > 0 && subpixel_scroll_.clip_h > 0 &&
                             (subpixel_scroll_.offset_x != 0.0f || subpixel_scroll_.offset_y != 0.0f);
    if (subpixel_on) {
        const GLfloat rx0 = static_cast<GLfloat>(subpixel_scroll_.clip_x) / w;
        const GLfloat ry0 = static_cast<GLfloat>(subpixel_scroll_.clip_y) / h;
        const GLfloat rx1 = static_cast<GLfloat>(subpixel_scroll_.clip_x + subpixel_scroll_.clip_w) / w;
        const GLfloat ry1 = static_cast<GLfloat>(subpixel_scroll_.clip_y + subpixel_scroll_.clip_h) / h;
        api.glProgramUniform4f(program_, final_subpixel_rect_location_, rx0, ry0, rx1, ry1);
        api.glProgramUniform2f(program_, final_subpixel_shift_location_,
                               subpixel_scroll_.offset_x / w, subpixel_scroll_.offset_y / h);
    } else {
        api.glProgramUniform4f(program_, final_subpixel_rect_location_, 0.0f, 0.0f, 0.0f, 0.0f);
        api.glProgramUniform2f(program_, final_subpixel_shift_location_, 0.0f, 0.0f);
    }
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glViewport(viewport.x, drawable_height - viewport.y - viewport.h, viewport.w, viewport.h);

    if (backdrop_active_) {
        if (pending_backdrop_dirty_ && !pending_backdrop_rgba_.empty()) {
            if (!backdrop_texture_ || backdrop_width_ != pending_backdrop_w_ || backdrop_height_ != pending_backdrop_h_) {
                if (backdrop_texture_) glDeleteTextures(1, &backdrop_texture_);
                api.glCreateTextures(GL_TEXTURE_2D, 1, &backdrop_texture_);
                SetSampling(api, backdrop_texture_, GL_LINEAR);
                api.glTextureStorage2D(backdrop_texture_, 1, GL_RGBA8, pending_backdrop_w_, pending_backdrop_h_);
                backdrop_width_ = pending_backdrop_w_;
                backdrop_height_ = pending_backdrop_h_;
            }
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            api.glTextureSubImage2D(backdrop_texture_, 0, 0, 0, backdrop_width_, backdrop_height_,
                                    GL_RGBA, GL_UNSIGNED_BYTE, pending_backdrop_rgba_.data());
            pending_backdrop_dirty_ = false;
        }
        if (backdrop_texture_) {
            api.glBindTextureUnit(0, backdrop_texture_);
            api.glBindTextureUnit(1, 0);
            api.glProgramUniform1i(program_, final_mode_location_, 0);
            api.glProgramUniform2f(program_, final_size_location_,
                                   static_cast<GLfloat>(backdrop_width_),
                                   static_cast<GLfloat>(backdrop_height_));
            api.glProgramUniform1f(program_, final_sharpen_location_, 0.0f);
            api.glProgramUniform1f(program_, final_bloom_location_, 0.0f);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

            api.glBindTextureUnit(0, active_filter_ == Filter::xbr ? xbr_texture_ : texture_);
            api.glBindTextureUnit(1, active_bloom > 0.0f ? bloom_textures_[0] : 0);
            api.glProgramUniform1i(program_, final_mode_location_, mode);
            api.glProgramUniform2f(program_, final_size_location_, tex_w, tex_h);
            api.glProgramUniform1f(program_, final_sharpen_location_, sharpen);
            api.glProgramUniform1f(program_, final_bloom_location_, active_bloom);
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        }
    }

    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    if (backdrop_active_ && backdrop_texture_) glDisable(GL_BLEND);
    RenderOverlays(viewport, drawable_height);
    // Leave the frame texture bound on unit 0: readers of the last upload expect it.
    api.glBindTextureUnit(1, 0);
    api.glBindTextureUnit(0, texture_);
    if (!error && !debug_enabled_) return true;
    const auto code = glGetError();
    if (code == GL_NO_ERROR) return true;
    if (error) *error = "frame upload/draw: " + GlError(code);
    return false;
}

bool Presenter::Draw(const std::uint32_t* argb, Viewport viewport, int drawable_height, std::string* error) {
    if (!gl_ || !texture_ || !argb || viewport.w <= 0 || viewport.h <= 0 ||
        SDL_GL_GetCurrentContext() != context_) {
        if (error) *error = "frame draw: no usable texture, drawable or current OpenGL context";
        return false;
    }
    int dx{}, dy{}, dw{}, dh{};
    const bool dirty = ComputeDirtyRect(argb, 4, dx, dy, dw, dh);
    if (dirty) UploadTextureRect(texture_, GL_BGRA, 4, 4, argb, dx, dy, dw, dh);
    return PresentCurrentTexture(viewport, drawable_height, dirty, dx, dy, dw, dh, error);
}

bool Presenter::DrawIndexed(const std::uint8_t* indices, const std::uint32_t* palette_argb,
                            Viewport viewport, int drawable_height, std::string* error) {
    if (!gl_ || !texture_ || !palette_program_ || !palette_texture_ || !indices || !palette_argb ||
        viewport.w <= 0 || viewport.h <= 0 || SDL_GL_GetCurrentContext() != context_) {
        if (error) *error = "indexed frame draw: no usable texture, palette or current OpenGL context";
        return false;
    }
    auto& api = *gl_;
    bool force_full_resolve = false;
    if (!index_texture_ || !palette_framebuffer_) {
        api.glCreateTextures(GL_TEXTURE_2D, 1, &index_texture_);
        SetSampling(api, index_texture_, GL_NEAREST);
        api.glTextureStorage2D(index_texture_, 1, GL_R8UI, width_, height_);
        api.glCreateFramebuffers(1, &palette_framebuffer_);
        api.glNamedFramebufferTexture(palette_framebuffer_, GL_COLOR_ATTACHMENT0, texture_, 0);
        const bool complete =
            api.glCheckNamedFramebufferStatus(palette_framebuffer_, GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        const auto code = glGetError();
        if (!index_texture_ || !complete || code != GL_NO_ERROR) {
            if (palette_framebuffer_) api.glDeleteFramebuffers(1, &palette_framebuffer_);
            if (index_texture_) glDeleteTextures(1, &index_texture_);
            palette_framebuffer_ = index_texture_ = 0;
            while (glGetError() != GL_NO_ERROR) {}
            if (error) {
                *error = "GPU palette resolve setup failed";
                if (code != GL_NO_ERROR) *error += ": " + GlError(code);
            }
            return false;
        }
        shadow_valid_ = false;
        force_full_resolve = true;
    }

    int dx{}, dy{}, dw{}, dh{};
    const bool pixels_dirty = ComputeDirtyRect(indices, 1, dx, dy, dw, dh);
    if (pixels_dirty) UploadTextureRect(index_texture_, GL_RED_INTEGER, 1, 1, indices, dx, dy, dw, dh);

    bool palette_dirty = false;
    if (!palette_uploaded_ || std::memcmp(cached_palette_.data(), palette_argb, sizeof(cached_palette_)) != 0) {
        api.glTextureSubImage2D(palette_texture_, 0, 0, 0, 256, 1, GL_BGRA, GL_UNSIGNED_BYTE, palette_argb);
        std::memcpy(cached_palette_.data(), palette_argb, sizeof(cached_palette_));
        palette_uploaded_ = true;
        palette_dirty = true;
    }

    const bool fog_active = fog_layer_.active && fog_layer_.corners && fog_layer_.ui_mask &&
                            fog_layer_.grid_w > 0 && fog_layer_.grid_h > 0 &&
                            fog_layer_.mask_w > 0 && fog_layer_.mask_h == height_;
    bool fog_changed = (fog_active != fog_was_active_);
    fog_was_active_ = fog_active;
    if (fog_active) {
        if (!fog_corners_texture_ || fog_grid_w_ != fog_layer_.grid_w || fog_grid_h_ != fog_layer_.grid_h) {
            if (fog_corners_texture_) glDeleteTextures(1, &fog_corners_texture_);
            api.glCreateTextures(GL_TEXTURE_2D, 1, &fog_corners_texture_);
            SetSampling(api, fog_corners_texture_, GL_LINEAR);
            api.glTextureStorage2D(fog_corners_texture_, 1, GL_R8, fog_layer_.grid_w, fog_layer_.grid_h);
            fog_grid_w_ = fog_layer_.grid_w;
            fog_grid_h_ = fog_layer_.grid_h;
            cached_fog_corners_.clear();
            fog_changed = true;
        }
        const std::array<int, 4> cur_clip{fog_layer_.clip_x, fog_layer_.clip_y, fog_layer_.clip_w, fog_layer_.clip_h};
        if (cached_fog_origin_x_ != fog_layer_.origin_x || cached_fog_origin_y_ != fog_layer_.origin_y ||
            cached_fog_clip_ != cur_clip) {
            cached_fog_origin_x_ = fog_layer_.origin_x;
            cached_fog_origin_y_ = fog_layer_.origin_y;
            cached_fog_clip_ = cur_clip;
            fog_changed = true;
        }
        const std::size_t fog_bytes =
            static_cast<std::size_t>(fog_layer_.grid_w) * static_cast<std::size_t>(fog_layer_.grid_h);
        if (cached_fog_corners_.size() != fog_bytes ||
            std::memcmp(cached_fog_corners_.data(), fog_layer_.corners, fog_bytes) != 0) {
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            api.glTextureSubImage2D(fog_corners_texture_, 0, 0, 0, fog_layer_.grid_w, fog_layer_.grid_h,
                                    GL_RED, GL_UNSIGNED_BYTE, fog_layer_.corners);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            cached_fog_corners_.assign(fog_layer_.corners, fog_layer_.corners + fog_bytes);
            fog_changed = true;
        }
        if (!fog_mask_texture_ || fog_mask_w_ != fog_layer_.mask_w || fog_mask_h_ != fog_layer_.mask_h) {
            if (fog_mask_texture_) glDeleteTextures(1, &fog_mask_texture_);
            api.glCreateTextures(GL_TEXTURE_2D, 1, &fog_mask_texture_);
            SetSampling(api, fog_mask_texture_, GL_NEAREST);
            api.glTextureStorage2D(fog_mask_texture_, 1, GL_R32UI, fog_layer_.mask_w, fog_layer_.mask_h);
            fog_mask_w_ = fog_layer_.mask_w;
            fog_mask_h_ = fog_layer_.mask_h;
            fog_changed = true;
        }
        if (pixels_dirty || fog_changed) {
            api.glTextureSubImage2D(fog_mask_texture_, 0, 0, 0, fog_layer_.mask_w, fog_layer_.mask_h,
                                    GL_RED_INTEGER, GL_UNSIGNED_INT, fog_layer_.ui_mask);
        }
    }

    if (backdrop_active_ != backdrop_was_active_) {
        backdrop_was_active_ = backdrop_active_;
        force_full_resolve = true;
    }
    const bool full_resolve = force_full_resolve || palette_dirty || fog_changed;
    const bool need_resolve = full_resolve || pixels_dirty;
    if (need_resolve) {
        api.glBindVertexArray(vertex_array_);
        api.glUseProgram(palette_program_);
        api.glProgramUniform1i(palette_program_, palette_fog_on_location_, fog_active ? 1 : 0);
        api.glProgramUniform1i(palette_program_, palette_key_zero_location_, backdrop_active_ ? 1 : 0);
        if (fog_active) {
            api.glProgramUniform2f(palette_program_, palette_fog_origin_location_,
                                   fog_layer_.origin_x, fog_layer_.origin_y);
            api.glProgramUniform2f(palette_program_, palette_fog_grid_location_,
                                   static_cast<GLfloat>(fog_layer_.grid_w),
                                   static_cast<GLfloat>(fog_layer_.grid_h));
            api.glProgramUniform4i(palette_program_, palette_fog_clip_location_,
                                   fog_layer_.clip_x, fog_layer_.clip_y,
                                   fog_layer_.clip_x + fog_layer_.clip_w,
                                   fog_layer_.clip_y + fog_layer_.clip_h);
            api.glBindTextureUnit(2, fog_corners_texture_);
            api.glBindTextureUnit(3, fog_mask_texture_);
        }
        api.glBindTextureUnit(0, index_texture_);
        api.glBindTextureUnit(1, palette_texture_);
        api.glBindFramebuffer(GL_FRAMEBUFFER, palette_framebuffer_);
        glViewport(0, 0, width_, height_);
        const bool partial = !full_resolve && (dx > 0 || dy > 0 || dw < width_ || dh < height_);
        if (partial) {
            glEnable(GL_SCISSOR_TEST);
            glScissor(dx, dy, dw, dh);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            glDisable(GL_SCISSOR_TEST);
        } else {
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        }
        api.glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(default_framebuffer_));
        api.glBindTextureUnit(1, 0);
        if (fog_active) {
            api.glBindTextureUnit(2, 0);
            api.glBindTextureUnit(3, 0);
        }
    }

    if (full_resolve) {
        dx = 0;
        dy = 0;
        dw = width_;
        dh = height_;
    }
    return PresentCurrentTexture(viewport, drawable_height, need_resolve, dx, dy, dw, dh, error);
}

bool Presenter::Swap(std::string* error) {
    if (!context_ || SDL_GL_GetCurrentContext() != context_) {
        if (error) *error = "frame swap: OpenGL context is not current";
        return false;
    }
    if (SDL_GL_SwapWindow(window_)) return true;
    if (error) *error = std::string("SDL_GL_SwapWindow: ") + SDL_GetError();
    return false;
}
#else
#define DK_GLES_FUNCTIONS(X) \
    X(glGetString) X(glGetError) X(glGetIntegerv) X(glViewport) X(glClearColor) X(glClear) X(glDisable) \
    X(glGenTextures) X(glDeleteTextures) X(glBindTexture) X(glTexParameteri) X(glPixelStorei) \
    X(glTexImage2D) X(glTexSubImage2D) X(glActiveTexture) X(glCreateShader) X(glShaderSource) \
    X(glCompileShader) X(glGetShaderiv) X(glGetShaderInfoLog) X(glCreateProgram) X(glAttachShader) \
    X(glLinkProgram) X(glGetProgramiv) X(glGetProgramInfoLog) X(glDeleteShader) X(glDeleteProgram) \
    X(glUseProgram) X(glGetAttribLocation) X(glGetUniformLocation) X(glUniform1i) \
    X(glEnableVertexAttribArray) X(glVertexAttribPointer) X(glDrawArrays)

struct GlesFunctions {
#define MEMBER(name) decltype(&::name) name = nullptr;
    DK_GLES_FUNCTIONS(MEMBER)
#undef MEMBER
};

namespace {

constexpr char pending_context[] = "darkreign-gles-context";

bool SetGlesAttributes(int red, int green, int blue, std::string& error) {
    constexpr struct { SDL_GLAttr attribute; int value; } common[]{
        {SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES},
        {SDL_GL_CONTEXT_MAJOR_VERSION, 2},
        {SDL_GL_CONTEXT_MINOR_VERSION, 0},
        {SDL_GL_CONTEXT_FLAGS, 0},
        {SDL_GL_SHARE_WITH_CURRENT_CONTEXT, 0},
        {SDL_GL_DOUBLEBUFFER, 1},
        {SDL_GL_DEPTH_SIZE, 0},
        {SDL_GL_STENCIL_SIZE, 0},
        {SDL_GL_MULTISAMPLEBUFFERS, 0},
        {SDL_GL_MULTISAMPLESAMPLES, 0},
    };
    for (const auto& entry : common) {
        if (!SDL_GL_SetAttribute(entry.attribute, entry.value)) {
            error = std::string("SDL_GL_SetAttribute (GLES): ") + SDL_GetError();
            return false;
        }
    }
    if (!SDL_GL_SetAttribute(SDL_GL_RED_SIZE, red) ||
        !SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, green) ||
        !SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, blue)) {
        error = std::string("SDL_GL_SetAttribute (RGB): ") + SDL_GetError();
        return false;
    }
    return true;
}

SDL_Window* CreateGlesWindow(const char* title, int width, int height, std::uint64_t flags,
                             std::string& error) {
    auto* window = CreateCenteredWindow(title, width, height, flags);
    if (!window) {
        error = std::string("SDL_CreateWindow (GLES): ") + SDL_GetError();
        return nullptr;
    }
    if (auto context = SDL_GL_CreateContext(window)) {
        SDL_SetPointerProperty(SDL_GetWindowProperties(window), pending_context, context);
        return window;
    }
    error = std::string("SDL_GL_CreateContext (GLES): ") + SDL_GetError();
    SDL_DestroyWindow(window);
    return nullptr;
}

GLuint CompileShader(const GlesFunctions& api, GLenum kind, const char* text, std::string& error) {
    const auto shader = api.glCreateShader(kind);
    if (!shader) {
        error = "glCreateShader failed";
        return 0;
    }
    api.glShaderSource(shader, 1, &text, nullptr);
    api.glCompileShader(shader);
    GLint good{};
    api.glGetShaderiv(shader, GL_COMPILE_STATUS, &good);
    if (good) return shader;
    char log[1024]{};
    api.glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
    error = std::string("GLES shader compilation failed: ") + log;
    api.glDeleteShader(shader);
    return 0;
}

std::string GlesError(const char* operation, GLenum code) {
    char value[16]{};
    std::snprintf(value, sizeof(value), "0x%04X", static_cast<unsigned>(code));
    return std::string(operation) + " failed with GLES error " + value;
}

} // namespace

const char* GlesVertexShaderSource() noexcept {
    return "#version 100\n"
           "attribute vec2 a_position;\n"
           "attribute vec2 a_uv;\n"
           "varying vec2 v_uv;\n"
           "void main() {\n"
           "    v_uv = a_uv;\n"
           "    gl_Position = vec4(a_position, 0.0, 1.0);\n"
           "}\n";
}

const char* GlesFragmentShaderSource() noexcept {
    return "#version 100\n"
           "precision mediump float;\n"
           "varying vec2 v_uv;\n"
           "uniform sampler2D u_tex;\n"
           "void main() {\n"
           "    vec4 c = texture2D(u_tex, v_uv);\n"
           "    gl_FragColor = vec4(c.b, c.g, c.r, 1.0);\n"
           "}\n";
}

bool Presenter::RequestAttributes(std::string& error) { return SetGlesAttributes(8, 8, 8, error); }

SDL_Window* Presenter::CreateGlWindow(const char* title, int width, int height,
                                      std::uint64_t flags, std::string& error) {
    if (!RequestAttributes(error)) return nullptr;
    if (auto* window = CreateGlesWindow(title, width, height, flags, error)) return window;
    const auto rgb888_error = error;
    if (SetGlesAttributes(5, 6, 5, error)) {
        if (auto* window = CreateGlesWindow(title, width, height, flags, error)) {
            error.clear();
            return window;
        }
    }
    error = "RGB888: " + rgb888_error + "; RGB565: " + error;
    return nullptr;
}

bool Presenter::Open(SDL_Window* window, std::string& info, std::string& error) {
    if (context_) Close();
    window_ = window;
    const auto window_props = SDL_GetWindowProperties(window);
    context_ = SDL_GetPointerProperty(window_props, pending_context, nullptr);
    SDL_ClearProperty(window_props, pending_context);
    const auto fail = [&]() {
        Close();
        return false;
    };
    if (!context_ || !SDL_GL_MakeCurrent(window_, Context(context_))) {
        error = std::string("SDL_GL_MakeCurrent (GLES): ") + SDL_GetError();
        return fail();
    }

    gles_ = new (std::nothrow) GlesFunctions;
    if (!gles_) {
        error = "Could not allocate GLES function table";
        return fail();
    }
    auto& api = *gles_;
#define LOAD(name)                                                                      \
    api.name = reinterpret_cast<decltype(api.name)>(SDL_GL_GetProcAddress(#name));        \
    if (!api.name) { error = "Missing GLES entry point " #name; return fail(); }
    DK_GLES_FUNCTIONS(LOAD)
#undef LOAD
#undef DK_GLES_FUNCTIONS

    const auto vertex = CompileShader(api, GL_VERTEX_SHADER, GlesVertexShaderSource(), error);
    if (!vertex) return fail();
    const auto fragment = CompileShader(api, GL_FRAGMENT_SHADER, GlesFragmentShaderSource(), error);
    if (!fragment) {
        api.glDeleteShader(vertex);
        return fail();
    }
    program_ = api.glCreateProgram();
    GLint linked{};
    if (program_) {
        api.glAttachShader(program_, vertex);
        api.glAttachShader(program_, fragment);
        api.glLinkProgram(program_);
        api.glGetProgramiv(program_, GL_LINK_STATUS, &linked);
    }
    api.glDeleteShader(vertex);
    api.glDeleteShader(fragment);
    if (!linked) {
        char log[1024]{};
        if (program_) api.glGetProgramInfoLog(program_, sizeof(log), nullptr, log);
        error = std::string("GLES program link failed: ") + log;
        return fail();
    }

    position_location_ = api.glGetAttribLocation(program_, "a_position");
    uv_location_ = api.glGetAttribLocation(program_, "a_uv");
    const auto sampler = api.glGetUniformLocation(program_, "u_tex");
    if (position_location_ < 0 || uv_location_ < 0 || sampler < 0) {
        error = "GLES shader program inputs are unavailable";
        return fail();
    }
    api.glUseProgram(program_);
    api.glUniform1i(sampler, 0);
    api.glDisable(GL_DEPTH_TEST);
    api.glDisable(GL_STENCIL_TEST);
    api.glDisable(GL_BLEND);
    api.glDisable(GL_SCISSOR_TEST);
    api.glDisable(GL_CULL_FACE);
    const auto code = api.glGetError();
    if (code != GL_NO_ERROR) {
        error = GlesError("GLES program setup", code);
        return fail();
    }
    const auto string = [&](GLenum name) {
        const auto* value = api.glGetString(name);
        return value ? reinterpret_cast<const char*>(value) : "(unavailable)";
    };
    if (!SDL_GL_SetSwapInterval(-1)) SDL_GL_SetSwapInterval(1);
    swap_interval_ = QuerySwapInterval();
    int drawable_w{}, drawable_h{};
    SDL_GetWindowSizeInPixels(window_, &drawable_w, &drawable_h);
    info = std::string("GL_VENDOR=") + string(GL_VENDOR) + " GL_RENDERER=" + string(GL_RENDERER) +
           " GL_VERSION=" + string(GL_VERSION) + " drawable=" + std::to_string(drawable_w) +
           "x" + std::to_string(drawable_h) + " swap interval=" + std::to_string(swap_interval_);
    return true;
}

void Presenter::Close() {
    if (context_) {
        if (gles_ && (SDL_GL_GetCurrentContext() == context_ || SDL_GL_MakeCurrent(window_, Context(context_)))) {
            ReleaseFrame();
            if (program_) gles_->glDeleteProgram(program_);
        }
        SDL_GL_DestroyContext(Context(context_));
    }
    delete gles_;
    gles_ = nullptr;
    texture_ = program_ = 0;
    width_ = height_ = swap_interval_ = 0;
    position_location_ = uv_location_ = -1;
    context_ = nullptr;
    window_ = nullptr;
}

bool Presenter::AllocateFrame(int width, int height, bool linear, std::string& error) {
    ReleaseFrame();
    if (!gles_ || SDL_GL_GetCurrentContext() != context_) {
        error = "frame texture allocation: GLES context is not current";
        return false;
    }
    auto& api = *gles_;
    GLint max_size{};
    api.glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_size);
    if (width <= 0 || height <= 0 || width > max_size || height > max_size) {
        error = "Unsupported GLES frame texture size";
        return false;
    }
    const GLint filter = linear ? GL_LINEAR : GL_NEAREST;
    api.glActiveTexture(GL_TEXTURE0);
    api.glGenTextures(1, &texture_);
    api.glBindTexture(GL_TEXTURE_2D, texture_);
    api.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    api.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    api.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    api.glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    api.glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    api.glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    const auto code = api.glGetError();
    if (!texture_ || code != GL_NO_ERROR) {
        error = GlesError("GLES frame texture setup", code);
        ReleaseFrame();
        return false;
    }
    width_ = width;
    height_ = height;
    return true;
}

void Presenter::ReleaseFrame() {
    if (texture_ && gles_ && SDL_GL_GetCurrentContext() == context_) gles_->glDeleteTextures(1, &texture_);
    texture_ = 0;
    width_ = height_ = 0;
}

bool Presenter::Draw(const std::uint32_t* argb, Viewport viewport, int drawable_height, std::string* error) {
    if (!gles_ || !texture_ || !argb || SDL_GL_GetCurrentContext() != context_) {
        if (error) *error = "GLES frame or current context is unavailable";
        return false;
    }
    auto& api = *gles_;
    constexpr GLfloat positions[]{-1, 1, -1, -1, 1, 1, 1, -1};
    constexpr GLfloat uvs[]{0, 0, 0, 1, 1, 0, 1, 1};
    api.glUseProgram(program_);
    api.glActiveTexture(GL_TEXTURE0);
    api.glBindTexture(GL_TEXTURE_2D, texture_);
    api.glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width_, height_, GL_RGBA, GL_UNSIGNED_BYTE, argb);
    api.glClearColor(0, 0, 0, 1);
    api.glClear(GL_COLOR_BUFFER_BIT);
    api.glViewport(viewport.x, drawable_height - viewport.y - viewport.h, viewport.w, viewport.h);
    api.glEnableVertexAttribArray(position_location_);
    api.glEnableVertexAttribArray(uv_location_);
    api.glVertexAttribPointer(position_location_, 2, GL_FLOAT, GL_FALSE, 0, positions);
    api.glVertexAttribPointer(uv_location_, 2, GL_FLOAT, GL_FALSE, 0, uvs);
    api.glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    const auto code = api.glGetError();
    if (code == GL_NO_ERROR) return true;
    if (error) *error = GlesError("GLES frame upload/draw", code);
    return false;
}

bool Presenter::Swap(std::string* error) {
    if (!gles_ || SDL_GL_GetCurrentContext() != context_) {
        if (error) *error = "GLES context is not current for swap";
        return false;
    }
    if (SDL_GL_SwapWindow(window_)) return true;
    if (error) *error = std::string("SDL_GL_SwapWindow: ") + SDL_GetError();
    return false;
}
#endif

void Presenter::SetOptions(const PresentOptions& options) noexcept {
    options_ = options;
    has_options_ = true;
}

} // namespace dk::video_gl
