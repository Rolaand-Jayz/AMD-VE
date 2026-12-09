#pragma once

#include <optional>
#include <string>
#include <vector>

namespace ave {

// What the user asked the final encode to be.
struct EncoderRequest {
    std::string codec = "libx264";  // ffmpeg -c:v name
    int crf = 18;                   // constant-quality value on the codec's own scale
    std::string preset;             // codec preset; empty = codec default
    std::string profile;            // codec profile; empty = codec default
    int threads = 0;                // 0 = ffmpeg default
};

// ffmpeg arguments for one encoder, split by where they go on the command line.
struct EncoderArgs {
    // Before the first -i (e.g. the VAAPI device).
    std::vector<std::string> global;
    // Filters that must end the -vf chain (pixel format and, for GPU encoders,
    // the upload to GPU memory). Empty when the encoder takes software frames as-is.
    std::string pixelFilters;
    // From -c:v onwards: codec, quality, preset, profile, threads.
    std::vector<std::string> codec;
};

bool isVaapiEncoder(const std::string& codec);
bool isAmfEncoder(const std::string& codec);
inline bool isHardwareEncoder(const std::string& codec) {
    return isVaapiEncoder(codec) || isAmfEncoder(codec);
}

// The VAAPI render node of the AMD GPU with the most video memory, or the
// AVE_VAAPI_DEVICE override. nullopt when there is none.
std::optional<std::string> vaapiRenderNode();

// Builds the arguments for `request`. Software encoders get x264-style
// -crf/-preset; VAAPI and AMF encoders get constant-QP rate control on the
// same quality scale, plus the upload to GPU memory VAAPI needs.
EncoderArgs buildEncoderArgs(const EncoderRequest& request);

// Joins arguments into a shell-quoted string with a trailing space.
std::string joinShellArgs(const std::vector<std::string>& args);

// Appends `encoderFilters` to an existing -vf chain ("" or "null" counts as empty).
std::string appendPixelFilters(const std::string& chain, const std::string& encoderFilters);

}  // namespace ave
