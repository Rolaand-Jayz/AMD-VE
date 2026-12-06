#pragma once

#include <string>
#include <vector>

#include "ave/job.hpp"

namespace ave {

// ─────────────────────────────────────────────────────────────────
// Source preparation
// ─────────────────────────────────────────────────────────────────
// Some edits have to happen before the enhancement pipeline sees the
// video: trimming to an in/out range, deinterlacing, and stabilisation.
// They are done by FFmpeg into a lossless FFV1/MKV intermediate that the
// pipeline then uses as its input, so every backend gets them the same way.
//
// This header only builds the FFmpeg argument lists (so they can be unit
// tested and run by any process runner, e.g. QProcess in the GUI). Each
// pass is a complete argv starting with "ffmpeg".
// ─────────────────────────────────────────────────────────────────

struct SourcePrepOptions {
    double trimStartSec = 0.0;   ///< Start of the kept range (0 = from the beginning).
    double trimEndSec = 0.0;     ///< End of the kept range (0 or <= start = to the end).
    bool deinterlace = false;    ///< Run bwdif (one output frame per input frame).
    bool stabilize = false;      ///< Two-pass vid.stab stabilisation.
    int stabilizeSmoothing = 15; ///< vidstabtransform smoothing (frames each side).
    int stabilizeShakiness = 5;  ///< vidstabdetect shakiness 1..10.
    bool stabilizeZoomToFill = true; ///< Zoom so no black borders show.

    /// True when the trim range is narrower than the whole file.
    bool hasTrim() const;
    /// True when any preparation pass is needed at all.
    bool needed() const;
    /// Length of the kept range, or 0 when it runs to the end of the file.
    double keptDurationSec() const;
};

struct SourcePrepPlan {
    /// FFmpeg argv lists to run in order (1 pass, or 2 when stabilising).
    std::vector<std::vector<std::string>> passes;
    /// Path of the vid.stab transforms file written by pass 1 (empty if unused).
    std::string transformsPath;
    /// Index of the pass that writes the final intermediate (reports progress).
    std::size_t outputPassIndex = 0;
};

/// Build the FFmpeg passes that turn `inputPath` into `outputPath` (an .mkv)
/// with the requested trim / deinterlace / stabilisation applied.
/// `workDir` holds the stabilisation transforms file.
/// Returns false with `error` set when the options are invalid.
bool buildSourcePrepPlan(const std::string& inputPath,
                         const std::string& outputPath,
                         const std::string& workDir,
                         const SourcePrepOptions& options,
                         SourcePrepPlan& plan,
                         std::string& error);

/// Build the FFmpeg argv for a finishing pass: apply `videoFilter` (may be
/// empty) to `inputPath` and encode it to `outputPath` with `encode`,
/// copying audio. Used after the enhancement pipeline for effects that must
/// come last (e.g. grain).
std::vector<std::string> buildFinishingPassArgs(const std::string& inputPath,
                                                const std::string& outputPath,
                                                const std::string& videoFilter,
                                                const EncodeSettings& encode);

/// Parse one line of FFmpeg `-progress` output. Returns the processed
/// time in seconds when the line is an `out_time_us=`/`out_time_ms=` entry.
bool parseFfmpegProgressSeconds(const std::string& line, double& seconds);

}  // namespace ave
