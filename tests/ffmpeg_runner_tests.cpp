#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <system_error>
#include <thread>

#include "ave/ffmpeg_runner.hpp"
#include "ave/job.hpp"
#include "ave/types.hpp"

namespace {

using ave::EnhancementStage;
using ave::FfmpegRunner;
using ave::StageKind;
using ave::VideoJob;

void check(bool condition, const char* message) {
    if (condition) {
        return;
    }
    std::cerr << "ffmpeg_runner_tests failed: " << message << '\n';
    std::abort();
}

EnhancementStage stage(const StageKind kind) {
    EnhancementStage value;
    value.kind = kind;
    return value;
}

void testUnsafeEncodeTokensAreRejected() {
    FfmpegRunner runner;

    VideoJob job;
    job.inputPath = "input.mp4";
    job.outputPath = "output.mp4";
    job.encode.codec = "libx264;rm";

    std::string error;
    const bool ok = runner.encode(job, {}, nullptr, error);
    check(!ok, "unsafe ffmpeg codec tokens should be rejected before execution");
    check(error.find("Invalid FFmpeg codec token") != std::string::npos,
          "unsafe codec rejection should mention the codec token validation failure");
}

void testStereo3dRequiresAiBackend() {
    FfmpegRunner runner;
    std::string availabilityError;
    if (!runner.isAvailable(availabilityError)) {
        std::cout << "Skipping ffmpeg_runner_tests: " << availabilityError << '\n';
        return;
    }

    VideoJob job;
    job.inputPath = "missing-input.mp4";
    job.outputPath = "unused-output.mp4";

    std::string error;
    const bool ok = runner.encode(job, {stage(StageKind::Stereo3D)}, nullptr, error);
    check(!ok, "stereo_3d without an AI backend should fail");
    check(error.find("requires an AI backend with an available model") != std::string::npos,
          "stereo_3d failure should explain that FFmpeg fallback is unsupported");
}

std::uintmax_t sizeOf(const std::filesystem::path& path) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    return ec ? 0 : size;
}

// A job whose stages FFmpeg runs itself (no AI backend) honours the pause and
// cancel flags: paused, the output stops growing; cancelled, encode() returns.
void testPauseAndCancelReachFfmpegPasses() {
    FfmpegRunner runner;
    std::string availabilityError;
    if (!runner.isAvailable(availabilityError)) {
        std::cout << "Skipping pause/cancel test: " << availabilityError << '\n';
        return;
    }
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "ave_ffmpeg_runner_pause_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    const fs::path input = dir / "in.mkv";
    const fs::path output = dir / "out.mkv";
    // Two minutes of test pattern: far more than the test lets it encode.
    const std::string make =
        "ffmpeg -y -hide_banner -loglevel error -f lavfi -i testsrc2=size=640x360:rate=30 "
        "-t 120 -c:v libx264 -preset ultrafast -threads 2 '" + input.string() + "'";
    if (std::system(make.c_str()) != 0) {
        std::cout << "Skipping pause/cancel test: could not create a test video\n";
        fs::remove_all(dir, ec);
        return;
    }

    std::atomic<bool> cancel{false};
    std::atomic<bool> pause{false};
    VideoJob job;
    job.inputPath = input.string();
    job.outputPath = output.string();
    job.encode.codec = "libx264";
    job.encode.preset = "medium";
    job.encode.threads = 1;  // slow enough to still be running when paused
    job.cancelFlag = &cancel;
    job.pauseFlag = &pause;

    std::atomic<bool> finished{false};
    bool ok = true;
    std::string error;
    std::thread worker([&]() {
        ok = runner.encode(job, {stage(StageKind::Sharpen)}, nullptr, error);
        finished.store(true);
    });

    using namespace std::chrono_literals;
    const auto waitFor = [&](auto condition, std::chrono::milliseconds limit) {
        const auto deadline = std::chrono::steady_clock::now() + limit;
        while (!condition() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(50ms);
        }
        return condition();
    };

    const bool started = waitFor([&]() { return sizeOf(output) > 0 || finished.load(); }, 20s);
    if (started && !finished.load()) {
        pause.store(true);
        std::this_thread::sleep_for(1500ms);  // the pause is seen with the next progress line
        const auto pausedSize = sizeOf(output);
        std::this_thread::sleep_for(1500ms);
        const bool heldStill = sizeOf(output) == pausedSize && !finished.load();
        cancel.store(true);
        const bool returned = waitFor([&]() { return finished.load(); }, 10s);
        if (!returned) {
            pause.store(false);
        }
        worker.join();
        check(heldStill, "a paused FFmpeg pass should stop writing its output");
        check(returned, "cancelling a paused FFmpeg pass should end the encode");
        check(!ok, "a cancelled encode should not report success");
    } else {
        cancel.store(true);
        worker.join();
        check(started, "the encode should have started writing within the time limit");
    }
    fs::remove_all(dir, ec);
}

}  // namespace

int main() {
    testUnsafeEncodeTokensAreRejected();
    testStereo3dRequiresAiBackend();
    testPauseAndCancelReachFfmpegPasses();
    return 0;
}
