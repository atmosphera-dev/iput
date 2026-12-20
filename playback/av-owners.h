// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

extern "C" {
#include <SDL.h>
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#include <cstdint>
#include <memory>

namespace iput::preview {

struct FormatContextDeleter {
    void operator()(AVFormatContext *context) const noexcept {
        if (context)
            avformat_close_input(&context);
    }
};
using FormatContext = std::unique_ptr<AVFormatContext, FormatContextDeleter>;

struct CodecContextDeleter {
    void operator()(AVCodecContext *context) const noexcept {
        if (context)
            avcodec_free_context(&context);
    }
};
using CodecContext = std::unique_ptr<AVCodecContext, CodecContextDeleter>;

struct FrameDeleter {
    void operator()(AVFrame *frame) const noexcept {
        if (frame)
            av_frame_free(&frame);
    }
};
using FramePtr = std::unique_ptr<AVFrame, FrameDeleter>;

struct PacketDeleter {
    void operator()(AVPacket *packet) const noexcept {
        if (packet)
            av_packet_free(&packet);
    }
};
using PacketPtr = std::unique_ptr<AVPacket, PacketDeleter>;

struct SwsContextDeleter {
    void operator()(SwsContext *context) const noexcept {
        if (context)
            sws_freeContext(context);
    }
};
using SwsContextPtr = std::unique_ptr<SwsContext, SwsContextDeleter>;

struct SwrContextDeleter {
    void operator()(SwrContext *context) const noexcept {
        if (context)
            swr_free(&context);
    }
};
using SwrContextPtr = std::unique_ptr<SwrContext, SwrContextDeleter>;

struct ChannelLayoutDeleter {
    void operator()(AVChannelLayout *layout) const noexcept {
        if (layout) {
            av_channel_layout_uninit(layout);
            delete layout;
        }
    }
};
using ChannelLayoutPtr = std::unique_ptr<AVChannelLayout, ChannelLayoutDeleter>;

inline ChannelLayoutPtr makeChannelLayout() {
    return ChannelLayoutPtr(new AVChannelLayout{});
}

struct IOContextDeleter {
    void operator()(AVIOContext *context) const noexcept {
        if (context) {
            av_freep(&context->buffer);
            avio_context_free(&context);
        }
    }
};
using IOContext = std::unique_ptr<AVIOContext, IOContextDeleter>;

inline IOContext makeIOContext(int bufferBytes, void *opaque, int (*read)(void *, uint8_t *, int),
                               int64_t (*seek)(void *, int64_t, int)) {
    auto *buffer = static_cast<uint8_t *>(av_malloc(size_t(bufferBytes)));
    if (!buffer)
        return {};
    auto *context = avio_alloc_context(buffer, bufferBytes, 0, opaque, read, nullptr, seek);
    if (!context) {
        av_free(buffer);
        return {};
    }
    return IOContext(context);
}

struct SdlDeviceDeleter {
    void operator()(Uint32 *device) const noexcept {
        if (device) {
            if (*device)
                SDL_CloseAudioDevice(*device);
            delete device;
        }
    }
};
using SdlDevice = std::unique_ptr<Uint32, SdlDeviceDeleter>;

inline SdlDevice makeSdlDevice(Uint32 device) {
    if (!device)
        return {};
    return SdlDevice(new Uint32(device));
}

inline Uint32 sdlDeviceId(const SdlDevice &device) {
    return device ? *device : 0;
}

} // namespace iput::preview
