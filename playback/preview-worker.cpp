// SPDX-License-Identifier: GPL-3.0-or-later
#include "preview-worker.h"
#include "av-owners.h"
#include "preview-audio.h"
#include "preview-logic.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <limits>
#include <memory>
#include <numeric>
#include <utility>
#include <vector>

namespace iput::preview {
namespace {
using namespace Qt::StringLiterals;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
constexpr qint64 usPerMs = 1000;
constexpr auto renderAheadUs = 3000;
constexpr auto audioAheadUs = 200000;

qint64 audioTime(qint64 frames) {
    return av_rescale(frames, AV_TIME_BASE, PreviewAudio::rate);
}

int audioFrames(qint64 microseconds) {
    return int(av_rescale(microseconds, PreviewAudio::rate, AV_TIME_BASE));
}

struct VideoFrame {
    qint64 time;
    qint64 end;
    PreviewFrame frame;
};

struct AudioFrame {
    qint64 time;
    int offset = 0;
    PcmBuffer pcm;
    size_t produced = 0;
    int frames() const { return int(produced); }
};

class Session {
public:
    Session(std::unique_ptr<QFile> file, const PlaybackRequest &request,
            const std::atomic<bool> &cancelled, std::weak_ptr<PreviewAudio> output)
        : m_file(std::move(file)), m_cancelled(cancelled), m_media(request.media),
          m_output(std::move(output)) {}

    ~Session() = default;

    bool open(bool video);
    bool jump(qint64 ms, quint64 serial);
    PlaybackSnapshot advance(const PlaybackRequest &request);
    PlaybackSnapshot snapshot() const;
    bool idle() const { return m_error || m_ended || (m_ready && !m_playing); }

private:
    bool openStream(AVMediaType type, CodecContext &codec, AVStream *&stream);
    bool interrupted() const { return m_cancelled.load(std::memory_order_relaxed); }
    static int read(void *arg, uint8_t *buffer, int bytes);
    static int64_t seekFile(void *arg, int64_t offset, int whence);
    static int nestedOpen(AVFormatContext *, AVIOContext **, const char *, int, AVDictionary **) {
        return AVERROR(EPERM);
    }
    qint64 frameTime(const AVStream *stream, qint64 fallback) const;
    bool decode(AVCodecContext *codec, const AVPacket *packet);
    void bufferedDecode();
    PrerollAction preroll() const;
    bool decodeVideo();
    bool decodeAudio();
    bool configureResampler(const SampleCount &input);
    void feedAudio();
    void updateClock();
    std::optional<AudioState> audioState() const;
    void playAudio(bool play);
    bool fail(const char *operation, int code);

    std::unique_ptr<QFile> m_file;
    const std::atomic<bool> &m_cancelled;
    const quint64 m_media;
    quint64 m_seek = 0;
    std::weak_ptr<PreviewAudio> m_output;
    std::optional<AudioFormat> m_audioFormat;
    bool m_audioAvailable = false;
    QString m_audioUnavailableReason, m_audioOutputError;
    IOContext m_io;
    FormatContext m_format;
    PacketPtr m_packet;
    FramePtr m_frame;
    CodecContext m_video;
    CodecContext m_audio;
    AVStream *m_videoStream = nullptr;
    AVStream *m_audioStream = nullptr;
    SwsContextPtr m_scale;
    SwrContextPtr m_resample;
    ChannelLayoutPtr m_inputLayout;
    AVSampleFormat m_inputFormat = AV_SAMPLE_FMT_NONE;
    int m_inputRate = 0;
    int m_rotation = 0;
    qint64 m_origin = 0;
    qint64 m_duration = 0;
    qint64 m_position = 0;
    qint64 m_start = 0;
    qint64 m_audioEnd = 0;
    qint64 m_videoEnd = 0;
    qint64 m_audioTail = 0;
    qint64 m_lastAudioClock = -1;
    Clock::time_point m_tick = Clock::now();
    quint64 m_audioFrameCount = 0;
    bool m_audioSeen = false;
    bool m_videoSeen = false;
    bool m_frameDecoded = false; // File-lifetime validity, never reset by a seek.
    bool m_stillReady = false;
    bool m_ready = false;
    bool m_eof = false;
    bool m_ended = false;
    bool m_error = false;
    bool m_playing = false;
    std::deque<VideoFrame> m_videoFrames;
    std::deque<AudioFrame> m_audioFrames;
    PreviewFrame m_picture;
    QString m_resolution;
};

int Session::read(void *arg, uint8_t *buffer, int bytes) {
    auto &self = *static_cast<Session *>(arg);
    if (self.interrupted())
        return AVERROR_EXIT;
    const auto size = self.m_file->read(reinterpret_cast<char *>(buffer), bytes);
    if (self.interrupted())
        return AVERROR_EXIT;
    return size > 0 ? int(size) : size == 0 ? AVERROR_EOF : AVERROR(EIO);
}

int64_t Session::seekFile(void *arg, int64_t offset, int whence) {
    auto &self = *static_cast<Session *>(arg);
    if (self.interrupted())
        return AVERROR_EXIT;
    whence &= ~AVSEEK_FORCE;
    if (whence == AVSEEK_SIZE) {
        const auto size = self.m_file->size();
        return self.interrupted() ? AVERROR_EXIT : size;
    }
    if (whence != SEEK_SET && whence != SEEK_CUR && whence != SEEK_END)
        return AVERROR(EINVAL);
    const auto base = whence == SEEK_CUR   ? self.m_file->pos()
                      : whence == SEEK_END ? self.m_file->size()
                                           : 0;
    if (self.interrupted())
        return AVERROR_EXIT;
    if (base < 0 || offset < -base || offset > std::numeric_limits<qint64>::max() - base)
        return AVERROR(EINVAL);
    const bool ok = self.m_file->seek(offset + base);
    if (self.interrupted())
        return AVERROR_EXIT;
    return ok ? offset + base : AVERROR(EIO);
}

bool Session::openStream(AVMediaType type, CodecContext &codec, AVStream *&stream) {
    int best = av_find_best_stream(m_format.get(), type, -1, -1, nullptr, 0);
    if (type == AVMEDIA_TYPE_VIDEO && best >= 0 &&
        (m_format->streams[best]->disposition & AV_DISPOSITION_ATTACHED_PIC)) {
        best = -1;
        for (unsigned i = 0; i < m_format->nb_streams; ++i) {
            const auto *s = m_format->streams[i];
            if (s->codecpar->codec_type == type &&
                !(s->disposition & AV_DISPOSITION_ATTACHED_PIC)) {
                best = int(i);
                break;
            }
        }
    }
    if (best < 0)
        return false;
    stream = m_format->streams[best];
    const auto *decoder = avcodec_find_decoder(stream->codecpar->codec_id);
    if (!decoder)
        return false;
    codec.reset(avcodec_alloc_context3(decoder));
    if (!codec)
        return false;
    codec->pkt_timebase = stream->time_base;
    if (type == AVMEDIA_TYPE_VIDEO)
        codec->thread_count = 2;
    if (avcodec_parameters_to_context(codec.get(), stream->codecpar) < 0 ||
        avcodec_open2(codec.get(), decoder, nullptr) < 0) {
        codec.reset();
        return false;
    }
    return true;
}

bool Session::open(bool video) {
    if (!m_file || !QDir::isAbsolutePath(m_file->fileName()) || !QFileInfo(*m_file).isFile() ||
        interrupted() || !m_file->open(QIODevice::ReadOnly) || interrupted() ||
        m_file->isSequential() || interrupted())
        return false;
    constexpr int bufferBytes = 32768;
    m_io = makeIOContext(bufferBytes, this, read, seekFile);
    if (!m_io)
        return false;
    m_format.reset(avformat_alloc_context());
    if (!m_format)
        return false;
    m_format->pb = m_io.get();
    m_format->flags |= AVFMT_FLAG_CUSTOM_IO;
    m_format->io_open = nestedOpen;
    m_format->interrupt_callback = {
        [](void *p) -> int { return static_cast<Session *>(p)->interrupted(); }, this};
    auto *opened = m_format.release();
    if (avformat_open_input(&opened, nullptr, nullptr, nullptr) < 0) {
        if (opened)
            m_format.reset(opened);
        return false;
    }
    m_format.reset(opened);
    if (interrupted() || avformat_find_stream_info(m_format.get(), nullptr) < 0 || interrupted())
        return false;
    m_origin = m_format->start_time == AV_NOPTS_VALUE ? 0 : m_format->start_time;
    m_duration = std::max<qint64>(0, m_format->duration);
    if (video && !openStream(AVMEDIA_TYPE_VIDEO, m_video, m_videoStream))
        return false;
    if (openStream(AVMEDIA_TYPE_AUDIO, m_audio, m_audioStream))
        m_audioFormat = AudioFormat{m_audio->sample_rate, m_audio->ch_layout.nb_channels};
    if (!m_video && !m_audio)
        return false;
    if (m_video) {
        const auto *matrix = av_packet_side_data_get(m_videoStream->codecpar->coded_side_data,
                                                     m_videoStream->codecpar->nb_coded_side_data,
                                                     AV_PKT_DATA_DISPLAYMATRIX);
        if (matrix && matrix->size >= 9 * sizeof(int32_t)) {
            const double degrees =
                -av_display_rotation_get(reinterpret_cast<const int32_t *>(matrix->data));
            if (std::isfinite(degrees))
                m_rotation = int(std::lround(degrees / 90)) * 90;
        }
    }
    m_frame.reset(av_frame_alloc());
    m_packet.reset(av_packet_alloc());
    return m_frame && m_packet;
}

bool Session::jump(qint64 ms, quint64 serial) {
    m_seek = serial;
    playAudio(false);
    if (auto output = m_output.lock())
        output->clear(m_media);
    const auto target = clampPreviewSeek(ms, m_duration / usPerMs) * usPerMs;
    // At the very end, decode the last visible frame rather than seeking beyond it.
    m_start =
        target >= m_duration && target > 0 ? target - std::min<qint64>(target, 50000) : target;
    m_position = target;
    if (interrupted())
        return false;
    const int status = av_seek_frame(m_format.get(), -1, m_start + m_origin, AVSEEK_FLAG_BACKWARD);
    if (interrupted())
        return false;
    if (status < 0)
        return fail("av_seek_frame", status);
    // Seeking also restarts codecs that reached their drained (AVERROR_EOF) state.
    if (m_audio)
        avcodec_flush_buffers(m_audio.get());
    if (m_video)
        avcodec_flush_buffers(m_video.get());
    m_resample.reset();
    m_audioFrames.clear();
    m_videoFrames.clear();
    m_audioEnd = m_videoEnd = m_audioTail = m_start;
    m_lastAudioClock = -1;
    m_videoSeen = m_audioSeen = m_stillReady = false;
    m_playing = m_ready = m_eof = m_ended = m_error = false;
    m_tick = Clock::now();
    return true;
}

qint64 Session::frameTime(const AVStream *stream, qint64 fallback) const {
    const auto stamp = m_frame->best_effort_timestamp;
    return stamp == AV_NOPTS_VALUE
               ? fallback
               : av_rescale_q(stamp, stream->time_base, AV_TIME_BASE_Q) - m_origin;
}

bool Session::decodeVideo() {
    const auto validated = validatedVideoSize(m_frame.get());
    if (!validated)
        return fail("validatedVideoSize", AVERROR_INVALIDDATA);
    auto period = av_rescale_q(m_frame->duration, m_videoStream->time_base, AV_TIME_BASE_Q);
    if (period <= 0) {
        const auto rate = av_guess_frame_rate(m_format.get(), m_videoStream, m_frame.get());
        period = rate.num > 0 ? av_rescale_q(1, av_inv_q(rate), AV_TIME_BASE_Q) : 40000;
    }
    const auto time = frameTime(m_videoStream, m_videoEnd);
    const auto end = time + std::max<qint64>(period, 1);
    if (end <= m_start && m_start > 0)
        return true;

    const auto width = validated->width, height = validated->height;
    m_resolution = u"%1x%2"_s.arg(width).arg(height);
    const auto sar = av_guess_sample_aspect_ratio(m_format.get(), m_videoStream, m_frame.get());
    const auto displayWidth = width * (sar.num > 0 && sar.den > 0 ? av_q2d(sar) : 1.0);
    const auto scale = std::min({1.0, 1280.0 / displayWidth, 720.0 / height});
    const QSize size(std::max(1, int(std::lround(displayWidth * scale))),
                     std::max(1, int(std::lround(height * scale))));
    auto *updated = sws_getCachedContext(
        m_scale.release(), width, height, AVPixelFormat(m_frame->format), size.width(),
        size.height(), AV_PIX_FMT_RGB32, SWS_BILINEAR, nullptr, nullptr, nullptr);
    m_scale.reset(updated);
    if (!m_scale)
        return fail("sws_getCachedContext", AVERROR(ENOMEM));
    auto scaled = allocateScaledFrame(size);
    if (scaled.isNull() || scaled.size != size)
        return fail("allocateScaledFrame", AVERROR(ENOMEM));
    auto *scaledData = reinterpret_cast<uint8_t *>(scaled.pixels.data());
    if (!scaledData)
        return fail("scaled frame writable data", AVERROR(EINVAL));
    int stride[4] = {scaled.bytesPerLine};
    uint8_t *output[4] = {scaledData, nullptr, nullptr, nullptr};
    const int scaledLines =
        sws_scale(m_scale.get(), m_frame->data, m_frame->linesize, 0, height, output, stride);
    if (scaledLines != size.height())
        return fail("sws_scale", scaledLines < 0 ? scaledLines : AVERROR_INVALIDDATA);
    PreviewFrame picture;
    picture.pixels = std::move(scaled.pixels);
    picture.size = size;
    picture.bytesPerLine = scaled.bytesPerLine;
    picture.rotation = m_rotation;
    m_videoSeen = true;
    m_videoEnd = std::max(m_videoEnd, end);
    m_videoFrames.push_back({std::max(time, m_start), end, std::move(picture)});
    return true;
}

bool Session::configureResampler(const SampleCount &input) {
    const auto fmt = AVSampleFormat(m_frame->format);
    const auto rate = input.rate;
    if (m_resample && m_inputLayout && m_inputFormat == fmt && m_inputRate == rate &&
        av_channel_layout_compare(m_inputLayout.get(), &m_frame->ch_layout) == 0)
        return true;
    m_resample.reset();
    m_inputLayout = makeChannelLayout();
    if (!m_inputLayout)
        return fail("makeChannelLayout", AVERROR(ENOMEM));
    const AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
    if (fmt == AV_SAMPLE_FMT_NONE || !av_channel_layout_check(&m_frame->ch_layout))
        return fail("audio frame format/layout", AVERROR_INVALIDDATA);
    int status = av_channel_layout_copy(m_inputLayout.get(), &m_frame->ch_layout);
    if (status < 0)
        return fail("av_channel_layout_copy", status);
    SwrContext *allocated = nullptr;
    status = swr_alloc_set_opts2(&allocated, &stereo, AV_SAMPLE_FMT_FLT, PreviewAudio::rate,
                                 m_inputLayout.get(), fmt, rate, 0, nullptr);
    m_resample.reset(allocated);
    if (status < 0)
        return fail("swr_alloc_set_opts2", status);
    if (!m_resample)
        return fail("swr_alloc_set_opts2", AVERROR(ENOMEM));
    status = swr_init(m_resample.get());
    if (status < 0) {
        m_resample.reset();
        return fail("swr_init", status);
    }
    m_inputFormat = fmt;
    m_inputRate = rate;
    return true;
}

bool Session::decodeAudio() {
    const auto input = validatedSampleCount(m_frame.get());
    if (!input)
        return fail("validatedSampleCount", AVERROR_INVALIDDATA);
    const auto time = frameTime(m_audioStream, m_audioEnd);
    const auto duration = av_rescale(input->samples, AV_TIME_BASE, input->rate);
    const auto end = time + duration;
    if (end <= m_start)
        return true;
    ++m_audioFrameCount;
    m_audioSeen = true;
    m_audioEnd = std::max(m_audioEnd, end);
    if (!m_audioAvailable)
        return true;
    if (!configureResampler(*input))
        return false;
    const auto delay = swr_get_delay(m_resample.get(), AV_TIME_BASE);
    const int samples = swr_get_out_samples(m_resample.get(), input->samples);
    const auto capacity = validatedPcmCapacity(samples);
    if (!capacity)
        return fail("swr_get_out_samples", samples < 0 ? samples : AVERROR_INVALIDDATA);
    auto pcm = allocatePcm(*capacity, PreviewAudio::channels);
    if (pcm.samples.isEmpty() || pcm.capacity != *capacity)
        return fail("allocatePcm", AVERROR(ENOMEM));
    auto *output = reinterpret_cast<uint8_t *>(pcm.data());
    if (!output)
        return fail("PCM writable data", AVERROR(EINVAL));
    const int produced =
        swr_convert(m_resample.get(), &output, pcm.capacity,
                    const_cast<const uint8_t **>(m_frame->extended_data), input->samples);
    const auto producedFrames = validatedProducedFrames(produced, pcm.capacity);
    if (!producedFrames)
        return fail("swr_convert", produced < 0 ? produced : AVERROR_INVALIDDATA);
    if (*producedFrames)
        m_audioFrames.push_back(AudioFrame{time - delay, 0, std::move(pcm), *producedFrames});
    return true;
}

bool Session::decode(AVCodecContext *codec, const AVPacket *packet) {
    const int sent = avcodec_send_packet(codec, packet);
    // Sending the drain marker to an already drained decoder is also normal EOF.
    if (!packet && sent == AVERROR_EOF)
        return true;
    if (sent < 0)
        return fail(codec == m_video.get() ? "avcodec_send_packet(video)"
                                           : "avcodec_send_packet(audio)",
                    sent);
    while (!interrupted()) {
        const int status = avcodec_receive_frame(codec, m_frame.get());
        if (status == AVERROR(EAGAIN) || status == AVERROR_EOF)
            return true;
        if (status < 0)
            return fail(codec == m_video.get() ? "avcodec_receive_frame(video)"
                                               : "avcodec_receive_frame(audio)",
                        status);
        const bool ok = codec == m_video.get() ? decodeVideo() : decodeAudio();
        av_frame_unref(m_frame.get());
        if (!ok)
            return false;
        // Include valid preroll frames discarded before the seek target.
        if (codec == (m_video ? m_video.get() : m_audio.get()))
            m_frameDecoded = true;
    }
    return false;
}

bool Session::fail(const char *operation, int code) {
    char error[AV_ERROR_MAX_STRING_SIZE]{};
    av_strerror(code, error, sizeof(error));
    if (!m_error && !interrupted())
        qWarning("iput preview: %s failed: %s (%d)", operation, error, code);
    m_error = true;
    return false;
}

PrerollAction Session::preroll() const {
    if (!m_video || m_videoSeen)
        return PrerollAction::NormalPlayback;
    const auto audio = audioState();
    const auto queued = std::accumulate(
        m_audioFrames.begin(), m_audioFrames.end(), audio ? qint64(audio->queued) : qint64(0),
        [](qint64 total, const auto &frame) { return total + frame.frames() - frame.offset; });
    return previewPreroll(true, false, audioTime(queued));
}

void Session::bufferedDecode() {
    for (int i = 0; i < 32 && !m_eof && !m_error && !interrupted(); ++i) {
        const auto startup = m_ready ? PrerollAction::NormalPlayback : preroll();
        if (m_videoFrames.size() >= 12 || startup == PrerollAction::StartClockOnAudio ||
            (startup == PrerollAction::NormalPlayback && m_audioFrames.size() >= 24) ||
            (!m_video && m_audioEnd - m_position > audioAheadUs))
            break;
        const int status = av_read_frame(m_format.get(), m_packet.get());
        if (interrupted())
            return;
        if (status == AVERROR_EOF) {
            m_error = (m_video && !decode(m_video.get(), nullptr)) ||
                      (m_audio && !decode(m_audio.get(), nullptr));
            m_eof = true;
            break;
        }
        if (status < 0) {
            fail("av_read_frame", status);
            break;
        }
        if (m_video && m_packet->stream_index == m_videoStream->index)
            m_error = !decode(m_video.get(), m_packet.get());
        if (m_audio && m_packet->stream_index == m_audioStream->index)
            m_error = !decode(m_audio.get(), m_packet.get());
        av_packet_unref(m_packet.get());
    }
}

std::optional<AudioState> Session::audioState() const {
    if (auto output = m_output.lock())
        return output->state(m_media);
    return {};
}

void Session::playAudio(bool play) {
    if (auto output = m_output.lock())
        output->play(m_media, play);
}

void Session::feedAudio() {
    if (!m_audioAvailable)
        return;
    auto output = m_output.lock();
    if (!output)
        return;
    while (!m_audioFrames.empty() && !interrupted()) {
        const auto state = output->state(m_media);
        if (!state || state->queued >= PreviewAudio::capacity)
            break;
        auto &frame = m_audioFrames.front();
        const size_t queued = state->queued;
        const auto front = frame.time + audioTime(frame.offset);
        if (!queued && front - m_position > 20000)
            break; // A track can start late or contain a timestamp discontinuity.
        if (!queued)
            m_audioTail = std::max(m_audioTail, m_position);
        const auto delta = front - m_audioTail;
        if (delta > 2000) {
            const int frames = audioFrames(std::min<qint64>(delta, audioAheadUs));
            const size_t count = frames > 0 ? output->feed(m_media, {}, size_t(frames)) : 0;
            m_audioTail += audioTime(qint64(count));
            if (count == 0)
                break;
            continue;
        }
        if (delta < -2000)
            frame.offset +=
                std::min(frame.frames() - frame.offset,
                         audioFrames(std::min<qint64>(-delta, audioTime(frame.frames()))));
        const auto pcm =
            frame.pcm.frames(frame.produced).subspan(size_t(frame.offset) * PreviewAudio::channels);
        const size_t count = pcm.empty() ? 0 : output->feed(m_media, pcm);
        frame.offset += int(count);
        m_audioTail += audioTime(qint64(count));
        if (frame.offset == frame.frames())
            m_audioFrames.pop_front();
        else if (count == 0)
            break;
    }
}

void Session::updateClock() {
    const auto now = Clock::now();
    const auto elapsed =
        std::chrono::duration_cast<std::chrono::microseconds>(now - m_tick).count();
    m_tick = now;
    if (!m_playing)
        return;
    const auto audio = audioState();
    if (audio && audio->available && m_audioTail > m_start) {
        // SDL has removed at most one further device period from the ring.
        const auto audioClock = m_audioTail - audioTime(qint64(audio->queued + audio->period));
        if (audio->queued || audioClock != m_lastAudioClock) {
            m_position = std::max(m_position, audioClock);
            m_lastAudioClock = audioClock;
            return;
        }
    }
    m_position += elapsed;
}

PlaybackSnapshot Session::advance(const PlaybackRequest &request) {
    if (m_audioFormat) {
        const auto audio = audioState();
        if (!audio) {
            // Let the session configure the device before decoding PCM.
            auto pending = snapshot();
            pending.seek = request.seek;
            return pending;
        }
        m_audioAvailable = audio->available;
        if (!m_audioAvailable) {
            m_audioUnavailableReason = u"No audio output is available"_s;
            if (!m_video) {
                m_audioOutputError = m_audioUnavailableReason + u": "_s + audio->error;
                m_error = true;
                m_seek = request.seek;
                return snapshot();
            }
        }
    }
    if (m_seek != request.seek && !jump(request.seekMs, request.seek))
        m_error = true;
    if (!m_ended && !m_error) {
        updateClock();
        if (auto output = m_output.lock())
            output->setGain(m_media, request.gain);
        if (!request.play) {
            playAudio(false);
            m_playing = false;
        }
        if (!m_ready || request.play) {
            bufferedDecode();
            if (interrupted())
                return {};
            feedAudio();
            // Fill the initial still even if the next frame is later than the seek target.
            while (!m_videoFrames.empty() &&
                   (previewFrameDelay(m_videoFrames.front().time, m_position) <= renderAheadUs ||
                    !m_ready)) {
                m_picture = std::move(m_videoFrames.front().frame);
                m_videoFrames.pop_front();
                m_stillReady = true;
                if (!m_ready)
                    break;
            }
            if (!m_ready &&
                ((m_eof && m_frameDecoded) ||
                 (m_video ? m_stillReady || preroll() == PrerollAction::StartClockOnAudio
                          : m_audioSeen))) {
                m_ready = true;
                m_tick = Clock::now();
            }
            if (!m_playing && request.play && m_ready) {
                m_tick = Clock::now();
                playAudio(true);
                m_playing = true;
            }
        }
        if (m_eof && !m_frameDecoded && !m_error)
            fail("EOF without a decoded frame", AVERROR_INVALIDDATA);
        const auto decodedEnd = std::max(m_audioEnd, m_videoEnd);
        const auto audio = audioState();
        if (m_eof && m_videoFrames.empty() && m_audioFrames.empty() && (!audio || !audio->queued) &&
            m_position >= decodedEnd) {
            m_ended = true;
            if (m_duration > 0)
                m_position = m_duration;
        }
    }
    if (m_ended || m_error) {
        playAudio(false);
        m_playing = false;
    }
    return snapshot();
}

PlaybackSnapshot Session::snapshot() const {
    const auto pos = m_position / usPerMs;
    return {m_media,
            m_seek,
            !m_audioOutputError.isEmpty() ? m_audioOutputError
            : m_error                     ? u"Could not decode this file"_s
                                          : QString(),
            m_resolution,
            m_duration > 0 ? std::min(pos, m_duration / usPerMs) : pos,
            m_duration / usPerMs,
            m_audioFrameCount,
            m_ready && !m_error,
            m_ended,
            m_picture,
            m_audioFormat,
            m_audioUnavailableReason};
}

} // namespace

struct PreviewWorker::State {
    explicit State(PlaybackRequest first) : request(std::move(first)) {}

    void publish(PlaybackSnapshot result) {
        const std::scoped_lock lock(mutex);
        if (!cancelled && result.media == request.media && result.seek == request.seek)
            snapshot = std::move(result);
    }

    std::mutex mutex;
    std::condition_variable changed;
    std::atomic<bool> cancelled = false;
    std::atomic<bool> finished = false;
    quint64 revision = 1;
    PlaybackRequest request;
    std::optional<PlaybackSnapshot> snapshot;
};

PreviewWorker::PreviewWorker(PlaybackRequest request, OpenMediaFile openMedia,
                             const std::shared_ptr<PreviewAudio> &output)
    : m_state(std::make_shared<State>(std::move(request))),
      m_thread(run, m_state, std::move(openMedia), std::weak_ptr(output)) {}

PreviewWorker::~PreviewWorker() {
    cancel();
    if (m_thread.joinable())
        m_thread.join();
}

void PreviewWorker::cancel() {
    {
        const std::scoped_lock lock(m_state->mutex);
        m_state->cancelled = true;
    }
    m_state->changed.notify_one();
}

void PreviewWorker::request(const PlaybackRequest &request) {
    {
        const std::scoped_lock lock(m_state->mutex);
        m_state->request = request;
        ++m_state->revision;
    }
    m_state->changed.notify_one();
}

std::optional<PlaybackSnapshot> PreviewWorker::takeSnapshot() {
    const std::scoped_lock lock(m_state->mutex);
    return std::exchange(m_state->snapshot, std::nullopt);
}

bool PreviewWorker::finished() const {
    return m_state->finished.load(std::memory_order_acquire);
}

void PreviewWorker::run(std::shared_ptr<State> state, OpenMediaFile openMedia,
                        std::weak_ptr<PreviewAudio> output) {
    struct FinishSignal {
        State &state;
        ~FinishSignal() { state.finished.store(true, std::memory_order_release); }
    } finishSignal{*state};
    const bool completed = containBoundary("preview worker", [&] {
        std::unique_ptr<Session> session;
        quint64 revision = 0;
        for (;;) {
            PlaybackRequest request;
            {
                std::unique_lock lock(state->mutex);
                const auto changed = [&] {
                    return state->cancelled || revision != state->revision;
                };
                if (!session || session->idle())
                    state->changed.wait(lock, changed);
                else
                    state->changed.wait_for(lock, 5ms, changed);
                if (state->cancelled)
                    return;
                request = state->request;
                revision = state->revision;
            }
            if (!session) {
                auto file =
                    openMedia ? openMedia(request.path) : std::make_unique<QFile>(request.path);
                if (state->cancelled)
                    return;
                session =
                    std::make_unique<Session>(std::move(file), request, state->cancelled, output);
                if (!session->open(request.video)) {
                    // Report against the latest seek, including seeks during open.
                    const std::scoped_lock lock(state->mutex);
                    if (!state->cancelled)
                        state->snapshot = PlaybackSnapshot{request.media, state->request.seek,
                                                           u"Could not open this file"_s};
                    return;
                }
            }
            if (state->cancelled)
                return;
            auto snapshot = session->advance(request);
            if (state->cancelled)
                return;
            state->publish(std::move(snapshot));
        }
    });
    if (completed)
        return;
    try {
        const std::scoped_lock lock(state->mutex);
        if (!state->cancelled)
            state->snapshot = PlaybackSnapshot{state->request.media, state->request.seek,
                                               u"Could not play this file"_s};
    } catch (...) {
    }
}

} // namespace iput::preview
