#include "adv_mp4.h"

#include "audio_backend.h"
#include "video.h"

#ifdef _WIN32
#include <windows.h>
#include <objbase.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>

#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace dk::adv {
namespace {

template <class T>
class ComPtr {
public:
    ComPtr() = default;
    ~ComPtr() { reset(); }
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;

    T** put() noexcept {
        reset();
        return &ptr_;
    }
    T* get() const noexcept { return ptr_; }
    T* operator->() const noexcept { return ptr_; }
    explicit operator bool() const noexcept { return ptr_ != nullptr; }

    void reset() noexcept {
        if (ptr_) {
            ptr_->Release();
            ptr_ = nullptr;
        }
    }

private:
    T* ptr_ = nullptr;
};

std::wstring widen(const char* text) {
    const int length = MultiByteToWideChar(CP_ACP, 0, text, -1, nullptr, 0);
    if (length <= 0) return {};
    std::wstring wide(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_ACP, 0, text, -1, wide.data(), length);
    wide.resize(static_cast<std::size_t>(length - 1));
    return wide;
}

struct VideoLayout {
    int coded_w = 0;
    int coded_h = 0;
    int crop_x = 0;
    int crop_y = 0;
    int disp_w = 0;
    int disp_h = 0;
    std::int32_t stride = 0;
};

constexpr DWORD kAllStreams = static_cast<DWORD>(MF_SOURCE_READER_ALL_STREAMS);
constexpr DWORD kFirstVideoStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
constexpr DWORD kFirstAudioStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM);

bool read_video_layout(IMFSourceReader* reader, VideoLayout& out) {
    ComPtr<IMFMediaType> type;
    if (FAILED(reader->GetCurrentMediaType(kFirstVideoStream, type.put())) || !type)
        return false;
    UINT32 w = 0, h = 0;
    if (FAILED(MFGetAttributeSize(type.get(), MF_MT_FRAME_SIZE, &w, &h)) || w == 0 || h == 0)
        return false;
    out.coded_w = static_cast<int>(w);
    out.coded_h = static_cast<int>(h);
    out.crop_x = 0;
    out.crop_y = 0;
    out.disp_w = out.coded_w;
    out.disp_h = out.coded_h;

    MFVideoArea aperture{};
    UINT32 cb = 0;
    if (SUCCEEDED(type->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE,
                                reinterpret_cast<UINT8*>(&aperture), sizeof(aperture), &cb)) &&
        cb == sizeof(aperture) && aperture.Area.cx > 0 && aperture.Area.cy > 0) {
        const int ox = std::clamp<int>(aperture.OffsetX.value, 0, out.coded_w - 1);
        const int oy = std::clamp<int>(aperture.OffsetY.value, 0, out.coded_h - 1);
        const int aw = std::min<int>(aperture.Area.cx, out.coded_w - ox);
        const int ah = std::min<int>(aperture.Area.cy, out.coded_h - oy);
        if (aw > 0 && ah > 0) {
            out.crop_x = ox;
            out.crop_y = oy;
            out.disp_w = aw;
            out.disp_h = ah;
        }
    }

    UINT32 stride_u32 = 0;
    if (SUCCEEDED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride_u32)) && stride_u32 != 0) {
        out.stride = static_cast<std::int32_t>(stride_u32);
    } else {
        LONG default_stride = 0;
        if (SUCCEEDED(MFGetStrideForBitmapInfoHeader(MFVideoFormat_RGB32.Data1, w, &default_stride)) &&
            default_stride != 0) {
            out.stride = static_cast<std::int32_t>(default_stride);
        } else {
            out.stride = out.coded_w * 4;
        }
    }
    return true;
}

bool unpack_rgb32_frame(IMFSample* sample, const VideoLayout& layout, std::vector<std::uint8_t>& dst) {
    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(sample->ConvertToContiguousBuffer(buffer.put())) || !buffer) return false;
    BYTE* src = nullptr;
    DWORD max_len = 0, cur_len = 0;
    if (FAILED(buffer->Lock(&src, &max_len, &cur_len)) || !src) return false;

    const std::size_t dst_row_bytes = static_cast<std::size_t>(layout.disp_w) * 4U;
    dst.resize(dst_row_bytes * static_cast<std::size_t>(layout.disp_h));
    const std::size_t abs_stride = static_cast<std::size_t>(layout.stride < 0 ? -layout.stride : layout.stride);
    const std::size_t x_off = static_cast<std::size_t>(layout.crop_x) * 4U;
    bool ok = true;

    for (int y = 0; y < layout.disp_h; ++y) {
        const int src_row = layout.stride >= 0
            ? (layout.crop_y + y)
            : (layout.coded_h - 1 - (layout.crop_y + y));
        if (src_row < 0 || src_row >= layout.coded_h) {
            ok = false;
            break;
        }
        const std::size_t src_off = static_cast<std::size_t>(src_row) * abs_stride + x_off;
        if (src_off + dst_row_bytes > static_cast<std::size_t>(cur_len)) {
            ok = false;
            break;
        }
        std::memcpy(dst.data() + static_cast<std::size_t>(y) * dst_row_bytes,
                    src + src_off, dst_row_bytes);
    }

    buffer->Unlock();
    return ok;
}

} // namespace

bool PlayMp4(const char* path, bool (*interrupted)()) {
    const DWORD attributes = GetFileAttributesA(path);
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY)) return false;

    const HRESULT com_hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool com_owned = SUCCEEDED(com_hr);
    if (FAILED(com_hr) && com_hr != RPC_E_CHANGED_MODE) return false;

    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) {
        if (com_owned) CoUninitialize();
        return false;
    }

    struct Cleanup {
        bool com_owned = false;
        bool audio_started = false;
        ~Cleanup() {
            if (audio_started) audio::end_movie_audio();
            Video_ReleaseMovieFrame();
            MFShutdown();
            if (com_owned) CoUninitialize();
        }
    } cleanup{com_owned, false};

    ComPtr<IMFAttributes> reader_attrs;
    if (FAILED(MFCreateAttributes(reader_attrs.put(), 1)) || !reader_attrs) return false;
    reader_attrs->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);

    const auto wide = widen(path);
    if (wide.empty()) return false;

    ComPtr<IMFSourceReader> reader;
    if (FAILED(MFCreateSourceReaderFromURL(wide.c_str(), reader_attrs.get(), reader.put())) || !reader)
        return false;

    // Select only the first video and first audio streams.
    reader->SetStreamSelection(kAllStreams, FALSE);
    if (FAILED(reader->SetStreamSelection(kFirstVideoStream, TRUE)))
        return false;

    ComPtr<IMFMediaType> video_req;
    if (FAILED(MFCreateMediaType(video_req.put())) || !video_req) return false;
    video_req->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    video_req->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    if (FAILED(reader->SetCurrentMediaType(kFirstVideoStream, nullptr, video_req.get())))
        return false;

    VideoLayout layout{};
    if (!read_video_layout(reader.get(), layout)) return false;

    // Optional PCM audio stream routed through the engine's SDL3 mixer.
    bool has_audio = false;
    int audio_stride = 4;
    if (SUCCEEDED(reader->SetStreamSelection(kFirstAudioStream, TRUE))) {
        ComPtr<IMFMediaType> native_audio;
        UINT32 native_channels = 2;
        if (SUCCEEDED(reader->GetNativeMediaType(kFirstAudioStream, 0, native_audio.put())) &&
            native_audio) {
            native_audio->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &native_channels);
        }
        const UINT32 target_channels = native_channels == 1 ? 1U : 2U;

        ComPtr<IMFMediaType> audio_req;
        if (SUCCEEDED(MFCreateMediaType(audio_req.put())) && audio_req) {
            audio_req->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
            audio_req->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
            audio_req->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
            audio_req->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, target_channels);
            if (SUCCEEDED(reader->SetCurrentMediaType(kFirstAudioStream, nullptr, audio_req.get()))) {
                ComPtr<IMFMediaType> actual_audio;
                if (SUCCEEDED(reader->GetCurrentMediaType(kFirstAudioStream, actual_audio.put())) &&
                    actual_audio) {
                    UINT32 rate = 0, ch = 0, bits = 0;
                    actual_audio->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
                    actual_audio->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &ch);
                    actual_audio->GetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, &bits);
                    if (rate >= 8000 && rate <= 192000 && (ch == 1 || ch == 2) && bits == 16) {
                        if (audio::begin_movie_audio(static_cast<int>(rate), static_cast<int>(ch), 16)) {
                            has_audio = true;
                            cleanup.audio_started = true;
                            audio_stride = static_cast<int>(ch * 2);
                        }
                    }
                }
            }
        }
        if (!has_audio) {
            reader->SetStreamSelection(kFirstAudioStream, FALSE);
        }
    }

    bool audio_eos = !has_audio;
    LONGLONG last_audio_ts = 0;
    const auto pump_audio = [&](LONGLONG target_ts) {
        constexpr LONGLONG kAudioLead100ns = 3'500'000; // 350 ms lookahead
        while (has_audio && !audio_eos && last_audio_ts < target_ts + kAudioLead100ns) {
            DWORD flags = 0;
            LONGLONG sample_ts = 0;
            ComPtr<IMFSample> sample;
            if (FAILED(reader->ReadSample(kFirstAudioStream, 0, nullptr, &flags, &sample_ts, sample.put()))) {
                audio_eos = true;
                break;
            }
            if (flags & MF_SOURCE_READERF_ENDOFSTREAM) {
                audio_eos = true;
                audio::finish_movie_audio();
                break;
            }
            if (!sample) continue;
            ComPtr<IMFMediaBuffer> buf;
            if (FAILED(sample->ConvertToContiguousBuffer(buf.put())) || !buf) continue;
            BYTE* ptr = nullptr;
            DWORD max_len = 0, cur_len = 0;
            if (FAILED(buf->Lock(&ptr, &max_len, &cur_len)) || !ptr) continue;
            const std::size_t aligned_len = (static_cast<std::size_t>(cur_len) / static_cast<std::size_t>(audio_stride)) *
                                            static_cast<std::size_t>(audio_stride);
            constexpr std::size_t kMaxChunk = 65536;
            const std::size_t max_chunk = (kMaxChunk / static_cast<std::size_t>(audio_stride)) *
                                          static_cast<std::size_t>(audio_stride);
            bool queued_ok = true;
            for (std::size_t off = 0; off < aligned_len; off += max_chunk) {
                const std::size_t chunk = std::min(max_chunk, aligned_len - off);
                if (!audio::queue_movie_audio(ptr + off, chunk)) {
                    queued_ok = false;
                    break;
                }
            }
            buf->Unlock();
            if (!queued_ok) {
                audio_eos = true;
                break;
            }
            LONGLONG dur = 0;
            sample->GetSampleDuration(&dur);
            last_audio_ts = sample_ts + dur;
        }
    };

    using Clock = std::chrono::steady_clock;
    Clock::time_point start_time{};
    LONGLONG first_video_ts = 0;
    bool have_first_frame = false;
    bool user_skipped = false;
    std::vector<std::uint8_t> frame_bgra;

    // Pre-roll audio slightly before presenting frame 0.
    pump_audio(0);

    for (;;) {
        if (interrupted && interrupted()) {
            user_skipped = true;
            break;
        }

        DWORD flags = 0;
        LONGLONG sample_ts = 0;
        ComPtr<IMFSample> sample;
        if (FAILED(reader->ReadSample(kFirstVideoStream, 0, nullptr, &flags, &sample_ts, sample.put())))
            break;

        if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
            if (!read_video_layout(reader.get(), layout)) break;
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
        if (!sample) continue;

        if (!unpack_rgb32_frame(sample.get(), layout, frame_bgra)) continue;

        if (!have_first_frame) {
            first_video_ts = sample_ts;
            start_time = Clock::now();
            have_first_frame = true;
        }

        const LONGLONG rel_100ns = std::max<LONGLONG>(0, sample_ts - first_video_ts);
        const auto target_time = start_time + std::chrono::nanoseconds(rel_100ns * 100LL);

        pump_audio(sample_ts);

        while (Clock::now() < target_time) {
            if (interrupted && interrupted()) {
                user_skipped = true;
                break;
            }
            const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(target_time - Clock::now()).count();
            if (remaining > 2) SDL_Delay(2);
            else SDL_Delay(1);
        }
        if (user_skipped) break;

        if (!Video_PresentMovieFrame(frame_bgra.data(), layout.disp_w, layout.disp_h)) break;
    }

    // Drain any short trailing audio if the movie finished naturally.
    if (have_first_frame && !user_skipped && has_audio) {
        if (!audio_eos) audio::finish_movie_audio();
        const auto drain_start = SDL_GetTicks();
        while (SDL_GetTicks() - drain_start < 1500 && audio::movie_audio_pending()) {
            if (interrupted && interrupted()) break;
            SDL_Delay(2);
        }
    }

    return have_first_frame;
}

} // namespace dk::adv

#else

namespace dk::adv {
bool PlayMp4(const char*, bool (*)()) { return false; }
} // namespace dk::adv

#endif
