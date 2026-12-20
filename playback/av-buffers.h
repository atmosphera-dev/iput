// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QSize>

extern "C" {
#include <libavutil/frame.h>
}

#include <cstddef>
#include <memory>
#include <optional>
#include <span>

namespace iput::preview {

// Preview media limits. These bound what FFmpeg may report before any buffer is sized.
constexpr int maxVideoDimension = 16384;
constexpr int maxVideoBytes = 512 * 1024 * 1024;
constexpr int maxAudioSamples = 1 << 20;
constexpr int maxAudioRate = 768000;
constexpr int maxAudioChannels = 64;
constexpr int pcmMarginFrames = 32;
constexpr int scaledFrameTailChunk = 64;

// Immutable-after-fill byte storage shared between the decoder and the renderer.
// The block is 64-byte aligned; callers include any FFmpeg padding they need.
class AlignedBytes {
public:
    AlignedBytes() = default;

    static AlignedBytes allocate(size_t size);

    bool isEmpty() const { return !m_block || m_block->size == 0; }
    size_t size() const { return m_block ? m_block->size : 0; }
    const char *constData() const { return m_block ? m_block->aligned : nullptr; }
    // Published storage is immutable while any copy retains it.
    char *data() {
        if (!m_block || m_block.use_count() != 1)
            return nullptr;
        return m_block->aligned;
    }
    bool operator==(const AlignedBytes &other) const;
    bool operator!=(const AlignedBytes &other) const { return !(*this == other); }

private:
    struct Block {
        char *base = nullptr;
        char *aligned = nullptr;
        size_t size = 0;
        ~Block();
    };
    std::shared_ptr<Block> m_block;
};

struct ScaledFrame {
    AlignedBytes pixels;
    QSize size;
    int bytesPerLine = 0;
    bool isNull() const { return pixels.isEmpty(); }
};

// A destination for one scaled RGB32 frame: padded stride, one extra 64-byte chunk past
// the last row, FFmpeg input padding and a 64-byte aligned base. Only the preview decode
// path writes through the buffer's data pointer.
ScaledFrame allocateScaledFrame(QSize size);

struct PcmBuffer {
    AlignedBytes samples;
    int capacity = 0;
    int channels = 0;
    float *data() { return reinterpret_cast<float *>(samples.data()); }
    std::span<const float> frames(size_t produced) const {
        if (samples.isEmpty() || channels < 1 || produced > size_t(capacity))
            return {};
        return {reinterpret_cast<const float *>(samples.constData()), produced * size_t(channels)};
    }
};

// Interleaved float PCM storage for one resampler call: capacity frames, a margin and
// FFmpeg tail padding, with a 64-byte aligned base.
PcmBuffer allocatePcm(int samples, int channels);

struct VideoSize {
    int width = 0;
    int height = 0;
};

struct SampleCount {
    int samples = 0;
    int rate = 0;
    int channels = 0;
};

std::optional<VideoSize> validatedVideoSize(const AVFrame *frame);
std::optional<SampleCount> validatedSampleCount(const AVFrame *frame);
std::optional<int> validatedPcmCapacity(int capacity);
std::optional<size_t> validatedProducedFrames(int produced, int capacity);

} // namespace iput::preview
