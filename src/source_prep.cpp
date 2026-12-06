#include "ave/source_prep.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <sstream>

#include "ave/encoder_args.hpp"

namespace ave {

namespace {

std::string formatSeconds(double value) {
    std::ostringstream out;
    out << std::fixed << std::setprecision(6) << value;
    return out.str();
}

// A filter option value passes two parsers. The filter's own option parser
// splits on ':' and reads '\\' and '\'' as escapes, so those three are
// backslash-escaped first. The filtergraph parser then takes the result
// inside single quotes, where only a single quote is special: it must close
// the quote, be escaped, and reopen it.
std::string quoteFilterValue(const std::string& value) {
    std::string optionLevel;
    for (const char c : value) {
        if (c == '\\' || c == '\'' || c == ':') {
            optionLevel += '\\';
        }
        optionLevel += c;
    }
    std::string out = "'";
    for (const char c : optionLevel) {
        if (c == '\'') {
            out += "'\\''";
        } else {
            out += c;
        }
    }
    out += "'";
    return out;
}

void appendInputArgs(std::vector<std::string>& args,
                     const std::string& inputPath,
                     const SourcePrepOptions& options) {
    if (options.trimStartSec > 0.0) {
        args.push_back("-ss");
        args.push_back(formatSeconds(options.trimStartSec));
    }
    args.push_back("-i");
    args.push_back(inputPath);
    if (const double kept = options.keptDurationSec(); kept > 0.0) {
        args.push_back("-t");
        args.push_back(formatSeconds(kept));
    }
}

}  // namespace

bool SourcePrepOptions::hasTrim() const {
    return trimStartSec > 0.0 || trimEndSec > trimStartSec;
}

bool SourcePrepOptions::needed() const {
    return hasTrim() || deinterlace || stabilize;
}

double SourcePrepOptions::keptDurationSec() const {
    if (trimEndSec > trimStartSec) {
        return trimEndSec - std::max(0.0, trimStartSec);
    }
    return 0.0;
}

bool buildSourcePrepPlan(const std::string& inputPath,
                         const std::string& outputPath,
                         const std::string& workDir,
                         const SourcePrepOptions& options,
                         SourcePrepPlan& plan,
                         std::string& error) {
    plan = {};
    if (inputPath.empty()) {
        error = "Source preparation needs an input path.";
        return false;
    }
    if (outputPath.empty()) {
        error = "Source preparation needs an output path.";
        return false;
    }
    if (!std::isfinite(options.trimStartSec) || !std::isfinite(options.trimEndSec) ||
        options.trimStartSec < 0.0) {
        error = "Trim range is invalid.";
        return false;
    }
    if (options.trimEndSec > 0.0 && options.trimEndSec <= options.trimStartSec) {
        error = "Trim end must be after trim start.";
        return false;
    }
    if (options.stabilize && workDir.empty()) {
        error = "Stabilisation needs a working directory for its transforms file.";
        return false;
    }

    std::vector<std::string> baseFilters;
    if (options.deinterlace) {
        baseFilters.push_back("bwdif=mode=send_frame:parity=auto:deint=all");
    }

    if (options.stabilize) {
        plan.transformsPath = workDir;
        if (plan.transformsPath.back() != '/') {
            plan.transformsPath += '/';
        }
        plan.transformsPath += "stabilize.trf";

        const int shakiness = std::clamp(options.stabilizeShakiness, 1, 10);
        std::vector<std::string> detect = {"ffmpeg", "-hide_banner", "-nostdin", "-y",
                                           "-progress", "pipe:1", "-nostats"};
        appendInputArgs(detect, inputPath, options);
        std::string chain;
        for (const auto& f : baseFilters) {
            chain += f + ",";
        }
        chain += "vidstabdetect=shakiness=" + std::to_string(shakiness) +
                 ":accuracy=15:result=" + quoteFilterValue(plan.transformsPath);
        detect.insert(detect.end(), {"-map", "0:v:0", "-vf", chain, "-f", "null", "-"});
        plan.passes.push_back(std::move(detect));
    }

    std::vector<std::string> encode = {"ffmpeg", "-hide_banner", "-nostdin", "-y",
                                       "-progress", "pipe:1", "-nostats"};
    appendInputArgs(encode, inputPath, options);
    encode.insert(encode.end(), {"-map", "0:v:0", "-map", "0:a?"});

    std::vector<std::string> filters = baseFilters;
    if (options.stabilize) {
        const int smoothing = std::clamp(options.stabilizeSmoothing, 1, 120);
        filters.push_back("vidstabtransform=input=" + quoteFilterValue(plan.transformsPath) +
                          ":smoothing=" + std::to_string(smoothing) +
                          (options.stabilizeZoomToFill ? ":optzoom=1" : ":optzoom=0:crop=black"));
    }
    if (!filters.empty()) {
        std::string chain;
        for (std::size_t i = 0; i < filters.size(); ++i) {
            if (i > 0) {
                chain += ",";
            }
            chain += filters[i];
        }
        encode.push_back("-vf");
        encode.push_back(chain);
    }
    // FFV1 is lossless and keeps the source pixel format; audio is copied.
    encode.insert(encode.end(), {"-c:v", "ffv1", "-level", "3", "-g", "1",
                                 "-c:a", "copy", outputPath});
    plan.outputPassIndex = plan.passes.size();
    plan.passes.push_back(std::move(encode));

    error.clear();
    return true;
}

std::vector<std::string> buildFinishingPassArgs(const std::string& inputPath,
                                                const std::string& outputPath,
                                                const std::string& videoFilter,
                                                const EncodeSettings& encode) {
    std::vector<std::string> args = {"ffmpeg", "-hide_banner", "-nostdin", "-y",
                                     "-progress", "pipe:1", "-nostats",
                                     "-i", inputPath, "-map", "0:v:0", "-map", "0:a?"};
    // Same encoder arguments the main pipeline passes.
    EncoderRequest request;
    request.codec = encode.codec;
    request.crf = encode.crf;
    request.preset = encode.preset;
    request.profile = encode.profile;
    request.threads = encode.threads;
    const EncoderArgs encoder = buildEncoderArgs(request);
    args.insert(args.end(), encoder.global.begin(), encoder.global.end());
    const std::string chain = appendPixelFilters(videoFilter, encoder.pixelFilters);
    if (!chain.empty()) {
        args.push_back("-vf");
        args.push_back(chain);
    }
    args.insert(args.end(), encoder.codec.begin(), encoder.codec.end());
    args.insert(args.end(), {"-c:a", "copy", outputPath});
    return args;
}

bool parseFfmpegProgressSeconds(const std::string& line, double& seconds) {
    // FFmpeg reports both keys in microseconds (out_time_ms is misnamed).
    for (const char* key : {"out_time_us=", "out_time_ms="}) {
        const std::string prefix(key);
        if (line.rfind(prefix, 0) == 0) {
            const std::string value = line.substr(prefix.size());
            char* end = nullptr;
            const long long micros = std::strtoll(value.c_str(), &end, 10);
            if (end == value.c_str() || micros < 0) {
                return false;
            }
            seconds = static_cast<double>(micros) / 1'000'000.0;
            return true;
        }
    }
    return false;
}

}  // namespace ave
