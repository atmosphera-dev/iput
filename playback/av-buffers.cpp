// SPDX-License-Identifier: GPL-3.0-or-later
#include "av-buffers.h"

extern "C" {
#include <libavcodec/avcodec.h>
}

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <limits>

namespace iput::preview {
namespace {

constexpr size_t alignment = 64;

size_t roundUp(size_t value, size_t multiple) {
    return ((value + multiple - 1) / multiple) * multiple;
}

bool validVideoDimensions(int width, int height) {
    if (width < 1 || height < 1 || width > maxVideoDimension || height > maxVideoDimension)
        return false;
    const int64_t bytes = int64_t(width) * int64_t(height) * 4;
    return bytes <= maxVideoBytes;
}

bool validPcmArguments(int samples, int channels) {
    return samples >= 1 && samples <= maxAudioSamples && channels >= 1 &&
           channels <= maxAudioChannels;
}

} // namespace

AlignedBytes::Block::~Block() {
    std::free(base);
}

AlignedBytes AlignedBytes::allocate(size_t size) {
    if (size == 0 || size > std::numeric_limits<size_t>::max() - alignment)
        return {};
    const size_t bytes = roundUp(size, alignment);
    auto block = std::make_shared<Block>();
    block->base = static_cast<char *>(std::aligned_alloc(alignment, bytes));
    if (!block->base)
        return {};
    block->aligned = block->base;
    block->size = size;
    AlignedBytes result;
    result.m_block = std::move(block);
    return result;
}

bool AlignedBytes::operator==(const AlignedBytes &other) const {
    if (size() != other.size())
        return false;
    if (m_block == other.m_block)
        return true;
    return isEmpty() || std::memcmp(constData(), other.constData(), size()) == 0;
}

ScaledFrame allocateScaledFrame(QSize size) {
    ScaledFrame frame;
    if (!validVideoDimensions(size.width(), size.height()))
        return frame;
    const int64_t tightStride = int64_t(size.width()) * 4;
    if (tightStride > std::numeric_limits<int>::max())
        return frame;
    frame.bytesPerLine = int(roundUp(size_t(tightStride), 64));
    const int64_t visible = int64_t(frame.bytesPerLine) * size.height();
    constexpr int64_t tail = scaledFrameTailChunk + AV_INPUT_BUFFER_PADDING_SIZE;
    if (visible < 1 || visible > maxVideoBytes - tail)
        return frame;
    frame.pixels = AlignedBytes::allocate(size_t(visible) + size_t(tail));
    if (frame.pixels.isEmpty())
        return ScaledFrame{};
    std::memset(frame.pixels.data() + visible, 0, size_t(tail));
    frame.size = size;
    return frame;
}

PcmBuffer allocatePcm(int samples, int channels) {
    PcmBuffer buffer;
    if (!validPcmArguments(samples, channels))
        return buffer;
    const int64_t frames = int64_t(samples) + pcmMarginFrames;
    const int64_t floats = frames * channels;
    const int64_t bytes = floats * int64_t(sizeof(float));
    if (bytes > std::numeric_limits<int>::max())
        return buffer;
    const size_t marginBytes = bytes - size_t(samples) * size_t(channels) * sizeof(float);
    buffer.samples = AlignedBytes::allocate(size_t(bytes) + AV_INPUT_BUFFER_PADDING_SIZE);
    if (buffer.samples.isEmpty())
        return PcmBuffer{};
    const size_t zeroed = marginBytes + AV_INPUT_BUFFER_PADDING_SIZE;
    std::memset(buffer.samples.data() + size_t(samples) * size_t(channels) * sizeof(float), 0,
                zeroed);
    buffer.capacity = samples;
    buffer.channels = channels;
    return buffer;
}

std::optional<VideoSize> validatedVideoSize(const AVFrame *frame) {
    if (!frame || !validVideoDimensions(frame->width, frame->height))
        return {};
    return VideoSize{frame->width, frame->height};
}

std::optional<SampleCount> validatedSampleCount(const AVFrame *frame) {
    if (!frame)
        return {};
    const int samples = frame->nb_samples;
    const int rate = frame->sample_rate;
    const int channels = frame->ch_layout.nb_channels;
    if (samples < 1 || samples > maxAudioSamples || rate < 1 || rate > maxAudioRate ||
        channels < 1 || channels > maxAudioChannels)
        return {};
    return SampleCount{samples, rate, channels};
}

std::optional<int> validatedPcmCapacity(int capacity) {
    if (capacity < 1 || capacity > maxAudioSamples)
        return {};
    return capacity;
}

std::optional<size_t> validatedProducedFrames(int produced, int capacity) {
    if (capacity < 1 || produced < 0 || produced > capacity)
        return {};
    return size_t(produced);
}

} // namespace iput::preview
