#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

#include "ave/source_prep.hpp"

namespace {

void check(bool condition, const char* message) {
    if (condition) {
        return;
    }
    std::cerr << "source_prep_tests failed: " << message << '\n';
    std::abort();
}

bool contains(const std::vector<std::string>& args, const std::string& value) {
    return std::find(args.begin(), args.end(), value) != args.end();
}

std::string after(const std::vector<std::string>& args, const std::string& flag) {
    const auto it = std::find(args.begin(), args.end(), flag);
    if (it == args.end() || std::next(it) == args.end()) {
        return {};
    }
    return *std::next(it);
}

void testNeeded() {
    ave::SourcePrepOptions o;
    check(!o.needed(), "default options need no prep");
    o.trimStartSec = 1.0;
    check(o.needed() && o.hasTrim(), "trim start needs prep");
    o = {};
    o.trimEndSec = 4.0;
    check(o.hasTrim(), "trim end alone is a trim");
    check(o.keptDurationSec() == 4.0, "kept duration from zero start");
    o = {};
    o.deinterlace = true;
    check(o.needed() && !o.hasTrim(), "deinterlace needs prep without trim");
}

void testTrimOnlyPlan() {
    ave::SourcePrepOptions o;
    o.trimStartSec = 2.5;
    o.trimEndSec = 7.5;
    ave::SourcePrepPlan plan;
    std::string error;
    check(ave::buildSourcePrepPlan("in.mp4", "out.mkv", "", o, plan, error), "trim plan builds");
    check(plan.passes.size() == 1, "trim is a single pass");
    const auto& args = plan.passes[0];
    check(args.front() == "ffmpeg", "argv starts with ffmpeg");
    check(after(args, "-ss") == "2.500000", "seek to trim start");
    check(after(args, "-t") == "5.000000", "duration is end - start");
    check(after(args, "-c:v") == "ffv1", "lossless intermediate");
    check(!contains(args, "-vf"), "no filters for trim only");
    check(args.back() == "out.mkv", "output path last");
    check(plan.outputPassIndex == 0, "output pass index");
}

void testStabilizePlan() {
    ave::SourcePrepOptions o;
    o.deinterlace = true;
    o.stabilize = true;
    o.stabilizeSmoothing = 30;
    ave::SourcePrepPlan plan;
    std::string error;
    check(ave::buildSourcePrepPlan("in.mp4", "out.mkv", "/tmp/w", o, plan, error),
          "stabilise plan builds");
    check(plan.passes.size() == 2, "stabilise uses two passes");
    check(plan.outputPassIndex == 1, "second pass writes output");
    check(plan.transformsPath == "/tmp/w/stabilize.trf", "transforms path in work dir");
    const std::string detect = after(plan.passes[0], "-vf");
    check(detect.find("bwdif") == 0, "deinterlace runs before detection");
    check(detect.find("vidstabdetect") != std::string::npos, "detect pass");
    const std::string transform = after(plan.passes[1], "-vf");
    check(transform.find("vidstabtransform=input='/tmp/w/stabilize.trf'") != std::string::npos,
          "transform reads detect output");
    check(transform.find("smoothing=30") != std::string::npos, "smoothing applied");
    check(!contains(plan.passes[1], "-ss"), "no seek without trim");
}

// A work folder whose name has characters FFmpeg's filter parsers treat as
// special still gives both passes the same transforms file.
void testStabilizePathEscaping() {
    ave::SourcePrepOptions o;
    o.stabilize = true;
    ave::SourcePrepPlan plan;
    std::string error;
    check(ave::buildSourcePrepPlan("in.mp4", "out.mkv", "/tmp/it's a:b\\c", o, plan, error),
          "stabilise plan builds for an awkward folder name");
    const std::string expected = "'/tmp/it\\'\\''s a\\:b\\\\c/stabilize.trf'";
    check(after(plan.passes[0], "-vf").find("result=" + expected) != std::string::npos,
          "detect pass escapes the transforms path for both parsers");
    check(after(plan.passes[1], "-vf").find("vidstabtransform=input=" + expected)
              != std::string::npos,
          "transform pass escapes the transforms path the same way");
}

void testInvalid() {
    ave::SourcePrepOptions o;
    o.trimStartSec = 5.0;
    o.trimEndSec = 3.0;
    ave::SourcePrepPlan plan;
    std::string error;
    check(!ave::buildSourcePrepPlan("in.mp4", "out.mkv", "", o, plan, error), "end before start");
    o = {};
    o.stabilize = true;
    check(!ave::buildSourcePrepPlan("in.mp4", "out.mkv", "", o, plan, error),
          "stabilise without work dir");
}

void testProgressParse() {
    double s = 0.0;
    check(ave::parseFfmpegProgressSeconds("out_time_us=2500000", s) && s == 2.5, "out_time_us");
    check(ave::parseFfmpegProgressSeconds("out_time_ms=1000000", s) && s == 1.0, "out_time_ms");
    check(!ave::parseFfmpegProgressSeconds("frame=12", s), "other keys ignored");
    check(!ave::parseFfmpegProgressSeconds("out_time_us=N/A", s), "N/A ignored");
}

void testFinishingPass() {
    ave::EncodeSettings enc;
    enc.codec = "libx265";
    enc.crf = 20;
    enc.preset = "slow";
    enc.profile = "main10";
    const auto args = ave::buildFinishingPassArgs("in.mkv", "out.mp4", "noise=c0s=10:c0f=t+u", enc);
    check(after(args, "-vf") == "noise=c0s=10:c0f=t+u", "finishing filter applied");
    check(after(args, "-c:v") == "libx265", "finishing codec");
    check(after(args, "-crf") == "20", "finishing crf");
    check(after(args, "-profile:v") == "main10", "finishing profile");
    check(after(args, "-c:a") == "copy", "audio copied");
    check(args.back() == "out.mp4", "finishing output last");
    const auto plain = ave::buildFinishingPassArgs("in.mkv", "out.mp4", "", enc);
    check(!contains(plain, "-vf"), "no filter when empty");
}

}  // namespace

int main() {
    testNeeded();
    testTrimOnlyPlan();
    testStabilizePlan();
    testStabilizePathEscaping();
    testInvalid();
    testProgressParse();
    testFinishingPass();
    std::cout << "source_prep_tests passed\n";
    return 0;
}
