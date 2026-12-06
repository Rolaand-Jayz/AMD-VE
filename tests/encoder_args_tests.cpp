// Assertions must stay active in Release test builds.
#undef NDEBUG

#include <cassert>
#include <cstdlib>
#include <string>
#include <vector>

#include "ave/encoder_args.hpp"

namespace {

std::string after(const std::vector<std::string>& args, const std::string& key) {
    for (std::size_t i = 0; i + 1 < args.size(); ++i) {
        if (args[i] == key) return args[i + 1];
    }
    return {};
}

bool has(const std::vector<std::string>& args, const std::string& key) {
    for (const auto& a : args) {
        if (a == key) return true;
    }
    return false;
}

void testSoftwareEncoderKeepsCrfAndPreset() {
    ave::EncoderRequest r;
    r.codec = "libx265";
    r.crf = 20;
    r.preset = "slow";
    r.profile = "main10";
    r.threads = 6;
    const auto a = ave::buildEncoderArgs(r);
    assert(a.global.empty());
    assert(a.pixelFilters.empty());
    assert(after(a.codec, "-c:v") == "libx265");
    assert(after(a.codec, "-crf") == "20");
    assert(after(a.codec, "-preset") == "slow");
    assert(after(a.codec, "-profile:v") == "main10");
    assert(after(a.codec, "-threads") == "6");
}

void testVaapiUsesConstantQpAndUpload() {
    setenv("AVE_VAAPI_DEVICE", "/dev/dri/renderD999", 1);
    ave::EncoderRequest r;
    r.codec = "hevc_vaapi";
    r.crf = 22;
    r.preset = "medium";  // no VAAPI equivalent: dropped
    r.threads = 6;        // the GPU encodes: dropped
    const auto a = ave::buildEncoderArgs(r);
    assert((a.global == std::vector<std::string>{"-vaapi_device", "/dev/dri/renderD999"}));
    assert(a.pixelFilters == "format=nv12,hwupload");
    assert(after(a.codec, "-rc_mode") == "CQP");
    assert(after(a.codec, "-qp") == "22");
    assert(!has(a.codec, "-crf") && !has(a.codec, "-preset") && !has(a.codec, "-threads"));

    r.profile = "main10";
    assert(ave::buildEncoderArgs(r).pixelFilters == "format=p010,hwupload");

    r.codec = "av1_vaapi";
    r.crf = 28;  // SVT-AV1 scale 0-63 → VAAPI AV1 QP 0-255
    r.profile.clear();
    assert(after(ave::buildEncoderArgs(r).codec, "-qp") == "112");
    unsetenv("AVE_VAAPI_DEVICE");
}

void testAmfUsesConstantQp() {
    ave::EncoderRequest r;
    r.codec = "h264_amf";
    r.crf = 18;
    r.preset = "balanced";
    const auto a = ave::buildEncoderArgs(r);
    assert(after(a.codec, "-quality") == "balanced");
    assert(after(a.codec, "-rc") == "cqp");
    assert(after(a.codec, "-qp_i") == "18" && after(a.codec, "-qp_p") == "18");
    assert(!has(a.codec, "-crf") && !has(a.codec, "-preset"));

    r.preset = "medium";  // not an AMF quality level
    assert(after(ave::buildEncoderArgs(r).codec, "-quality") == "quality");
}

void testProresUsesProfileOnly() {
    ave::EncoderRequest r;
    r.codec = "prores_ks";
    r.profile = "3";
    const auto a = ave::buildEncoderArgs(r);
    assert(after(a.codec, "-profile:v") == "3");
    assert(!has(a.codec, "-crf") && !has(a.codec, "-preset"));
}

void testShellJoinAndFilterChain() {
    assert(ave::joinShellArgs({"-c:v", "it's"}) == "'-c:v' 'it'\\''s' ");
    assert(ave::appendPixelFilters("", "format=nv12,hwupload") == "format=nv12,hwupload");
    assert(ave::appendPixelFilters("null", "format=nv12,hwupload") == "format=nv12,hwupload");
    assert(ave::appendPixelFilters("scale=1920:1080", "format=nv12,hwupload") ==
           "scale=1920:1080,format=nv12,hwupload");
    assert(ave::appendPixelFilters("scale=1920:1080", "") == "scale=1920:1080");
}

}  // namespace

int main() {
    testSoftwareEncoderKeepsCrfAndPreset();
    testVaapiUsesConstantQpAndUpload();
    testAmfUsesConstantQp();
    testProresUsesProfileOnly();
    testShellJoinAndFilterChain();
    return 0;
}
