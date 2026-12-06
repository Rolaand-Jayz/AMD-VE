#include "ave/encoder_args.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>

namespace ave {

namespace {

bool endsWith(const std::string& s, const std::string& suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool startsWith(const std::string& s, const std::string& prefix) {
    return s.compare(0, prefix.size(), prefix) == 0;
}

std::string readFirstLine(const std::filesystem::path& p) {
    std::ifstream in(p);
    std::string line;
    std::getline(in, line);
    return line;
}

// AV1 hardware encoders take QP on a 0-255 scale; the app's AV1 quality
// slider uses the 0-63 CRF scale of SVT-AV1.
int av1Qp(int crf) { return std::clamp(crf * 4, 0, 255); }

bool wantsTenBit(const std::string& profile) {
    return profile.find("10") != std::string::npos;
}

}  // namespace

bool isVaapiEncoder(const std::string& codec) { return endsWith(codec, "_vaapi"); }

bool isAmfEncoder(const std::string& codec) { return endsWith(codec, "_amf"); }

std::optional<std::string> vaapiRenderNode() {
    if (const char* env = std::getenv("AVE_VAAPI_DEVICE"); env != nullptr && *env != '\0') {
        return std::string(env);
    }
    static std::once_flag once;
    static std::optional<std::string> cached;
    std::call_once(once, [] {
        namespace fs = std::filesystem;
        std::error_code ec;
        std::uintmax_t bestVram = 0;
        for (const auto& entry : fs::directory_iterator("/sys/class/drm", ec)) {
            const std::string name = entry.path().filename().string();
            if (!startsWith(name, "renderD")) continue;
            const fs::path device = entry.path() / "device";
            if (readFirstLine(device / "vendor") != "0x1002") continue;  // AMD
            std::uintmax_t vram = 0;
            try {
                vram = std::stoull(readFirstLine(device / "mem_info_vram_total"));
            } catch (...) {
                vram = 0;
            }
            // The discrete GPU has far more video memory than an iGPU's carve-out.
            if (!cached.has_value() || vram > bestVram) {
                bestVram = vram;
                cached = "/dev/dri/" + name;
            }
        }
    });
    return cached;
}

EncoderArgs buildEncoderArgs(const EncoderRequest& request) {
    EncoderArgs out;
    const std::string& codec = request.codec.empty() ? std::string("libx264") : request.codec;
    auto add = [&](std::initializer_list<std::string> args) {
        out.codec.insert(out.codec.end(), args.begin(), args.end());
    };
    add({"-c:v", codec});

    if (isVaapiEncoder(codec)) {
        if (const auto node = vaapiRenderNode()) {
            out.global = {"-vaapi_device", *node};
        }
        out.pixelFilters = wantsTenBit(request.profile) ? "format=p010,hwupload" : "format=nv12,hwupload";
        const bool av1 = startsWith(codec, "av1");
        const int qp = av1 ? av1Qp(request.crf) : std::clamp(request.crf, 0, 51);
        add({"-rc_mode", "CQP", "-qp", std::to_string(qp)});
        if (!request.profile.empty() && !av1) {
            add({"-profile:v", request.profile});
        }
        return out;  // the GPU does the work: no CPU thread count
    }

    if (isAmfEncoder(codec)) {
        const bool av1 = startsWith(codec, "av1");
        const int qp = av1 ? av1Qp(request.crf) : std::clamp(request.crf, 0, 51);
        static const char* const kAmfQualities[] = {"speed", "balanced", "quality", "high_quality"};
        const bool knownQuality = std::any_of(std::begin(kAmfQualities), std::end(kAmfQualities),
                                              [&](const char* q) { return request.preset == q; });
        add({"-quality", knownQuality ? request.preset : std::string("quality"),
             "-rc", "cqp", "-qp_i", std::to_string(qp), "-qp_p", std::to_string(qp)});
        if (startsWith(codec, "h264")) {
            add({"-qp_b", std::to_string(qp)});
        }
        if (!request.profile.empty()) {
            add({"-profile:v", request.profile});
        }
        return out;
    }

    if (startsWith(codec, "prores")) {
        // Quality comes from the profile (422 HQ, 422, LT, Proxy, 4444).
        if (!request.profile.empty()) add({"-profile:v", request.profile});
    } else if (codec == "ffv1") {
        add({"-level", "3"});
    } else {
        add({"-crf", std::to_string(request.crf)});
        if (!request.preset.empty()) add({"-preset", request.preset});
        if (!request.profile.empty()) add({"-profile:v", request.profile});
    }
    if (request.threads > 0) {
        add({"-threads", std::to_string(request.threads)});
    }
    return out;
}

std::string joinShellArgs(const std::vector<std::string>& args) {
    std::string out;
    for (const auto& a : args) {
        // POSIX single quotes; an embedded ' becomes '\''.
        out += '\'';
        for (const char c : a) {
            if (c == '\'') {
                out += "'\\''";
            } else {
                out += c;
            }
        }
        out += '\'';
        out += ' ';
    }
    return out;
}

std::string appendPixelFilters(const std::string& chain, const std::string& encoderFilters) {
    if (encoderFilters.empty()) return chain;
    if (chain.empty() || chain == "null") return encoderFilters;
    return chain + "," + encoderFilters;
}

}  // namespace ave
