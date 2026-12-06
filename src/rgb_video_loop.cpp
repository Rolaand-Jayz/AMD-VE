#include "ave/rgb_video_loop.hpp"

#include <thread>
#include <optional>
#include <mutex>
#include <deque>
#include <cstdlib>
#include <condition_variable>
#include <iostream>
#include <string>

#include "ave/process_loop.hpp"

namespace ave {
namespace {

bool openDecodeSource(const RgbVideoLoopOptions& options,
                      frame_io::VideoFrameSource& decodeSource,
                      std::string& error,
                      RgbVideoSourceLoopResult& result) {
    frame_io::RgbVideoFrameSourceOptions decodeOptions;
    decodeOptions.preferredMode = options.preferredSourceMode;
    decodeOptions.allowFallback = options.allowSourceFallback;
    decodeOptions.pipe.durationSec = options.processOptions.previewDurationSec;
    decodeOptions.pipe.stdioBufferBytes = options.sourceStdioBufferBytes;
    decodeOptions.pipe.pipeBytes = options.sourcePipeBytes;
    if (!decodeSource.open(options.inputVideo,
                           options.inputWidth,
                           options.inputHeight,
                           decodeOptions,
                           error)) {
        result.stageResult = StageResult::Error;
        return false;
    }

    result.sourceOpened = true;
    result.activeSourceMode = decodeSource.activeMode();
    if (options.preferredSourceMode == frame_io::RgbVideoSourceMode::RawPipe) {
        return true;
    }

    if (result.activeSourceMode == options.preferredSourceMode) {
        if (result.activeSourceMode == frame_io::RgbVideoSourceMode::VulkanTransfer) {
            std::cout << '[' << options.backendTag
                      << "] using Vulkan-transfer frame source for host RGB staging."
                      << std::endl;
        } else if (result.activeSourceMode == frame_io::RgbVideoSourceMode::VulkanHardware) {
            std::cout << '[' << options.backendTag
                      << "] using preserved Vulkan hardware frames at the backend boundary."
                      << std::endl;
        }
    } else {
        std::cout << '[' << options.backendTag
                  << "] requested alternate frame source, but fell back to raw FFmpeg pipe decode."
                  << std::endl;
    }
    return true;
}

std::int64_t effectiveTotalFrameCount(const RgbVideoLoopOptions& options,
                                      const std::int64_t maxFrames) {
    return maxFrames > 0 ? maxFrames : options.totalFrames;
}

void maybeEmitLoopProgress(const RgbVideoLoopOptions& options,
                           const RgbVideoSourceLoopIteration& iteration,
                           const FrameProgressCb& progressCb,
                           const int frameIdx,
                           const std::int64_t effectiveTotal) {
    if (!progressCb) {
        return;
    }

    std::string progressMessage = iteration.progressMessage;
    if (progressMessage.empty()) {
        progressMessage = "frame " + std::to_string(frameIdx);
        if (effectiveTotal > 0) {
            progressMessage += "/" + std::to_string(effectiveTotal);
        }
    }
    progressCb(computeProcessingProgress(frameIdx, effectiveTotal),
               options.progressLabel + ": " + progressMessage);
}

void maybeEmitLoopPreview(const RgbVideoLoopOptions& options,
                          const RgbVideoSourceLoopIteration& iteration,
                          const int frameIdx) {
    if (iteration.previewRgb == nullptr || options.processOptions.framePreviewCb == nullptr ||
        iteration.previewWidth <= 0 || iteration.previewHeight <= 0) {
        return;
    }

    const int pvInterval = options.processOptions.previewFrameInterval > 0
        ? options.processOptions.previewFrameInterval
        : 15;
    if (pvInterval == 1 || frameIdx % pvInterval == 1) {
        options.processOptions.framePreviewCb(
            iteration.previewRgb, iteration.previewWidth, iteration.previewHeight);
    }
}

void maybeLogFrameCount(const RgbVideoLoopOptions& options, const int frameIdx) {
    if (frameIdx % 30 != 0) {
        return;
    }

    std::cout << '[' << options.backendTag << "] Processed " << frameIdx
              << " frames"
              << (options.totalFrames > 0
                      ? " / " + std::to_string(options.totalFrames)
                      : "")
              << std::endl;
}

}  // namespace

RgbVideoSourceLoopResult runVideoFrameSourceLoop(const RgbVideoLoopOptions& options,
                                                 const VideoFrameSourceProcessor& processor,
                                                 const FrameProgressCb& progressCb,
                                                 std::string& error) {
    RgbVideoSourceLoopResult result;
    if (!processor) {
        error = "Video frame source loop requires a frame processor callback.";
        result.stageResult = StageResult::Error;
        return result;
    }

    frame_io::VideoFrameSource decodeSource;
    if (!openDecodeSource(options, decodeSource, error, result)) {
        return result;
    }
    const auto inputFrameBytes = static_cast<std::size_t>(options.inputWidth) *
                                 static_cast<std::size_t>(options.inputHeight) * 3u;
    const auto maxFrames =
        computePreviewFrameLimit(options.processOptions.previewDurationSec,
                                 options.fps,
                                 options.fallbackFps);

    frame_io::VideoFramePacket inputFrame;
    inputFrame.rgb24.reserve(inputFrameBytes);
    bool cancelled = false;
    int frameIdx = 0;

    while (true) {
        if (maxFrames > 0 && static_cast<std::int64_t>(frameIdx) >= maxFrames) {
            break;
        }
        if (waitForProcessingResumeOrCancel(options.processOptions,
                                            options.backendTag,
                                            frameIdx)) {
            cancelled = true;
            break;
        }

        const auto readStart = std::chrono::steady_clock::now();
        const auto readStatus = decodeSource.readFrame(inputFrame, error);
        result.readTime += std::chrono::steady_clock::now() - readStart;
        if (readStatus == frame_io::RgbVideoFrameReadStatus::Error) {
            decodeSource.close();
            result.stageResult = StageResult::Error;
            return result;
        }
        if (readStatus == frame_io::RgbVideoFrameReadStatus::EndOfStream) {
            break;
        }

        RgbVideoSourceLoopIteration iteration;
        if (!processor(inputFrame, frameIdx, iteration, error)) {
            decodeSource.close();
            result.stageResult = StageResult::Error;
            return result;
        }

        ++frameIdx;
        const auto effectiveTotal = effectiveTotalFrameCount(options, maxFrames);
        maybeEmitLoopPreview(options, iteration, frameIdx);
        maybeEmitLoopProgress(options, iteration, progressCb, frameIdx, effectiveTotal);
        maybeLogFrameCount(options, frameIdx);
    }

    decodeSource.close();

    if (cancelled) {
        error = "Processing cancelled by user at frame " + std::to_string(frameIdx);
        result.stageResult = StageResult::Cancelled;
        return result;
    }
    if (frameIdx == 0) {
        error = !options.noFramesError.empty()
            ? options.noFramesError
            : "No frames decoded from " + options.inputVideo;
        result.stageResult = StageResult::Error;
        return result;
    }

    result.stageResult = StageResult::Processed;
    result.frameCount = frameIdx;
    return result;
}

namespace {

// Decodes source frames on its own thread, a couple of frames ahead of the
// processor, so decoding overlaps the GPU work on the previous frame instead
// of waiting in line with it. Frames come out in order; each packet owns its
// pixels (or its own reference to the decoder's frame), so the one being
// processed and the ones waiting never share storage.
class DecodeAhead {
  public:
    DecodeAhead(frame_io::VideoFrameSource& source, const std::int64_t maxFrames)
        : source_(source), maxFrames_(maxFrames), thread_([this]() { run(); }) {}

    ~DecodeAhead() { stop(); }

    DecodeAhead(const DecodeAhead&) = delete;
    DecodeAhead& operator=(const DecodeAhead&) = delete;

    // Blocks until the next frame is decoded. `packet` receives it and its
    // previous storage goes back to the decoder thread for reuse.
    frame_io::RgbVideoFrameReadStatus next(frame_io::VideoFramePacket& packet, std::string& error) {
        std::unique_lock<std::mutex> lock(mutex_);
        cv_.wait(lock, [this]() { return !ready_.empty() || finished_; });
        if (ready_.empty()) {
            // The decoder thread ended without a final status (stop()).
            return frame_io::RgbVideoFrameReadStatus::EndOfStream;
        }
        Item item = std::move(ready_.front());
        ready_.pop_front();
        if (item.status == frame_io::RgbVideoFrameReadStatus::FrameReady) {
            std::swap(packet, item.packet);
            spare_.push_back(std::move(item.packet));
        } else {
            error = std::move(item.error);
        }
        lock.unlock();
        cv_.notify_all();
        return item.status;
    }

    // Ends the decoder thread; a read already in progress is allowed to
    // finish first. Safe to call more than once.
    void stop() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopRequested_ = true;
        }
        cv_.notify_all();
        if (thread_.joinable()) {
            thread_.join();
        }
    }

  private:
    struct Item {
        frame_io::RgbVideoFrameReadStatus status = frame_io::RgbVideoFrameReadStatus::EndOfStream;
        frame_io::VideoFramePacket packet;
        std::string error;
    };

    void run() {
        std::int64_t produced = 0;
        while (true) {
            Item item;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                cv_.wait(lock, [this]() { return ready_.size() < kDepth || stopRequested_; });
                if (stopRequested_ || (maxFrames_ > 0 && produced >= maxFrames_)) {
                    break;
                }
                if (!spare_.empty()) {
                    item.packet = std::move(spare_.back());
                    spare_.pop_back();
                }
            }
            item.status = source_.readFrame(item.packet, item.error);
            const bool last = item.status != frame_io::RgbVideoFrameReadStatus::FrameReady;
            ++produced;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                ready_.push_back(std::move(item));
            }
            cv_.notify_all();
            if (last) {
                break;
            }
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            finished_ = true;
        }
        cv_.notify_all();
    }

    static constexpr std::size_t kDepth = 2;

    frame_io::VideoFrameSource& source_;
    const std::int64_t maxFrames_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<Item> ready_;
    std::vector<frame_io::VideoFramePacket> spare_;
    bool stopRequested_ = false;
    bool finished_ = false;
    std::thread thread_;  // last: starts in the constructor, after the rest exists
};

// AVE_DECODE_AHEAD=0 decodes each frame on the processing thread, as before.
bool decodeAheadEnabled() {
    const char* env = std::getenv("AVE_DECODE_AHEAD");
    if (env == nullptr) {
        return true;
    }
    const std::string value(env);
    return !(value == "0" || value == "off" || value == "false" || value == "no");
}

}  // namespace

RgbVideoSourceLoopResult runVideoFrameEncodeLoop(const RgbVideoLoopOptions& options,
                                                 frame_io::IRgbVideoFrameSink& sink,
                                                 const VideoFrameEncodeProcessor& processor,
                                                 const FrameProgressCb& progressCb,
                                                 std::string& error,
                                                 const VideoFrameEncodeFlush& flush) {
    RgbVideoSourceLoopResult result;
    if (!processor) {
        error = "Video frame encode loop requires a frame processor callback.";
        result.stageResult = StageResult::Error;
        return result;
    }

    frame_io::VideoFrameSource decodeSource;
    if (!openDecodeSource(options, decodeSource, error, result)) {
        return result;
    }

    const auto maxFrames =
        computePreviewFrameLimit(options.processOptions.previewDurationSec,
                                 options.fps,
                                 options.fallbackFps);

    frame_io::VideoFramePacket inputFrame;
    std::vector<std::uint8_t> outputFrame;
    bool haveOutputBuffer = false;
    bool cancelled = false;
    int frameIdx = 0;       // frames handed to the processor
    int submittedIdx = 0;   // frames handed to the sink; behind frameIdx when the
                            // processor works one frame behind

    // Hands the picture in outputFrame to the sink as the next frame in order.
    const auto submitOutput = [&](const RgbVideoSourceLoopIteration& iteration) {
        const int completedFrame = submittedIdx + 1;
        const auto effectiveTotal = effectiveTotalFrameCount(options, maxFrames);
        maybeEmitLoopPreview(options, iteration, completedFrame);
        const auto submitStart = std::chrono::steady_clock::now();
        const bool submitted = sink.submitFrame(submittedIdx, std::move(outputFrame), error);
        result.sinkWaitTime += std::chrono::steady_clock::now() - submitStart;
        if (!submitted) {
            return false;
        }
        haveOutputBuffer = false;
        submittedIdx = completedFrame;
        maybeEmitLoopProgress(options, iteration, progressCb, submittedIdx, effectiveTotal);
        maybeLogFrameCount(options, submittedIdx);
        return true;
    };

    const auto acquireOutput = [&]() {
        const auto acquireStart = std::chrono::steady_clock::now();
        const bool acquired = sink.acquireBuffer(outputFrame, error);
        result.sinkWaitTime += std::chrono::steady_clock::now() - acquireStart;
        haveOutputBuffer = acquired;
        return acquired;
    };

    // Stopped (joined) before every decodeSource.close() below, so the
    // decoder thread is never inside the source while it closes.
    std::optional<DecodeAhead> decodeAhead;
    if (decodeAheadEnabled()) {
        decodeAhead.emplace(decodeSource, maxFrames);
    }
    const auto closeSource = [&]() {
        if (decodeAhead.has_value()) {
            decodeAhead->stop();
        }
        decodeSource.close();
    };

    while (true) {
        if (maxFrames > 0 && static_cast<std::int64_t>(frameIdx) >= maxFrames) {
            break;
        }
        if (waitForProcessingResumeOrCancel(options.processOptions,
                                            options.backendTag,
                                            frameIdx)) {
            cancelled = true;
            break;
        }

        const auto readStart = std::chrono::steady_clock::now();
        // With decode-ahead, read time is how long the frame kept us waiting.
        const auto readStatus = decodeAhead.has_value()
            ? decodeAhead->next(inputFrame, error)
            : decodeSource.readFrame(inputFrame, error);
        result.readTime += std::chrono::steady_clock::now() - readStart;
        if (readStatus == frame_io::RgbVideoFrameReadStatus::Error) {
            closeSource();
            result.stageResult = StageResult::Error;
            return result;
        }
        if (readStatus == frame_io::RgbVideoFrameReadStatus::EndOfStream) {
            break;
        }

        if (!haveOutputBuffer && !acquireOutput()) {
            closeSource();
            result.stageResult = StageResult::Error;
            return result;
        }

        RgbVideoSourceLoopIteration iteration;
        if (!processor(inputFrame, outputFrame, frameIdx, iteration, error)) {
            closeSource();
            result.stageResult = StageResult::Error;
            return result;
        }
        ++frameIdx;

        // A processor working one frame behind has nothing to show for its
        // first frame; the buffer stays ours for the next call.
        if (iteration.outputReady && !submitOutput(iteration)) {
            closeSource();
            result.stageResult = StageResult::Error;
            return result;
        }
    }

    closeSource();

    if (cancelled) {
        error = "Processing cancelled by user at frame " + std::to_string(submittedIdx);
        result.stageResult = StageResult::Cancelled;
        return result;
    }

    // The input has ended: collect the pictures the processor still holds.
    while (flush && submittedIdx < frameIdx) {
        if (!haveOutputBuffer && !acquireOutput()) {
            result.stageResult = StageResult::Error;
            return result;
        }
        RgbVideoSourceLoopIteration iteration;
        if (!flush(outputFrame, iteration, error)) {
            result.stageResult = StageResult::Error;
            return result;
        }
        if (!iteration.outputReady) {
            break;
        }
        if (!submitOutput(iteration)) {
            result.stageResult = StageResult::Error;
            return result;
        }
    }
    if (submittedIdx < frameIdx) {
        error = "The frame processor kept " + std::to_string(frameIdx - submittedIdx)
              + " frame(s) back at the end of the stream.";
        result.stageResult = StageResult::Error;
        return result;
    }

    if (frameIdx == 0) {
        error = !options.noFramesError.empty()
            ? options.noFramesError
            : "No frames decoded from " + options.inputVideo;
        result.stageResult = StageResult::Error;
        return result;
    }

    result.stageResult = StageResult::Processed;
    result.frameCount = frameIdx;
    return result;
}

RgbVideoSourceLoopResult runRgbVideoSourceLoop(const RgbVideoLoopOptions& options,
                                               const RgbVideoSourceProcessor& processor,
                                               const FrameProgressCb& progressCb,
                                               std::string& error) {
    if (!processor) {
        error = "RGB video source loop requires a frame processor callback.";
        return RgbVideoSourceLoopResult{StageResult::Error, 0};
    }

    frame_io::VideoFramePacketMaterializer materializer;
    return runVideoFrameSourceLoop(
        options,
        [&](const frame_io::VideoFramePacket& inputFrame,
            const int frameIdx,
            RgbVideoSourceLoopIteration& iteration,
            std::string& loopError) {
            const std::vector<std::uint8_t>* rgbFrame = nullptr;
            if (!materializer.resolveRgb24(inputFrame, rgbFrame, loopError) || rgbFrame == nullptr) {
                return false;
            }
            return processor(*rgbFrame, frameIdx, iteration, loopError);
        },
        progressCb,
        error);
}

RgbVideoLoopResult runRgbVideoLoop(const RgbVideoLoopOptions& options,
                                   const RgbVideoFrameProcessor& processor,
                                   const FrameProgressCb& progressCb,
                                   std::string& error) {
    RgbVideoLoopResult result;
    if (!processor) {
        error = "RGB video loop requires a frame processor callback.";
        result.stageResult = StageResult::Error;
        return result;
    }

    frame_io::RgbVideoFrameWriter writer;
    if (!writer.open(options.outputVideo,
                     options.outputWidth,
                     options.outputHeight,
                     AVRational{
                         static_cast<int>(
                             options.fps > 0.0 ? options.fps + 0.5 : options.fallbackFps + 0.5),
                         1},
                     error)) {
        result.stageResult = StageResult::Error;
        return result;
    }

    const auto outputFrameBytes = static_cast<std::size_t>(options.outputWidth) *
                                  static_cast<std::size_t>(options.outputHeight) * 3u;
    frame_io::SyncRgbVideoFrameSink sink(writer, outputFrameBytes);
    frame_io::VideoFramePacketMaterializer materializer;

    const auto sourceResult = runVideoFrameEncodeLoop(
        options,
        sink,
        [&](const frame_io::VideoFramePacket& inputFrame,
            std::vector<std::uint8_t>& rgbOut,
            const int frameIdx,
            RgbVideoSourceLoopIteration& iteration,
            std::string& loopError) {
            const std::vector<std::uint8_t>* rgbFrame = nullptr;
            if (!materializer.resolveRgb24(inputFrame, rgbFrame, loopError) || rgbFrame == nullptr) {
                return false;
            }
            if (rgbOut.size() != outputFrameBytes) {
                rgbOut.resize(outputFrameBytes);
            }
            if (!processor(*rgbFrame, rgbOut, frameIdx, loopError)) {
                return false;
            }
            iteration.previewRgb = rgbOut.data();
            iteration.previewWidth = options.outputWidth;
            iteration.previewHeight = options.outputHeight;
            return true;
        },
        progressCb,
        error);

    writer.close();

    result.stageResult = sourceResult.stageResult;
    result.frameCount = sourceResult.frameCount;
    if (result.stageResult == StageResult::Processed && progressCb) {
        progressCb(1.0f,
                   options.progressLabel + " complete — "
                       + std::to_string(result.frameCount) + " frames.");
    }
    return result;
}

}  // namespace ave
