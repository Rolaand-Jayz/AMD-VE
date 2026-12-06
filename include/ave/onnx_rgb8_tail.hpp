#pragma once

#include <filesystem>
#include <optional>
#include <string>

namespace ave {

// Name of the graph output a model carries once the packed 8-bit tail has
// been appended.
inline constexpr const char* kOnnxRgb8OutputName = "ave_rgb8_output";

// Appends a "pack to RGB bytes" tail to an image model so the GPU returns
// finished pixels instead of floats the CPU has to convert:
//
//   float [N,3,H,W] in 0..1  ->  uint8 [N,H,W,3]
//
// with the same rounding the CPU conversion uses (clamp, times 255, round
// half up). The copy back from the GPU is a quarter of the bytes of a
// float32 result and half of a float16 one, and nothing is left to convert.
//
// `modelBytes` is a serialized ONNX ModelProto. Returns the new model, or
// nullopt with `reason` set when the model does not qualify: not exactly one
// output, output not float32 [N,3,H,W], not exactly one float32 [N,3,H,W]
// image input, opset below 13, or already packed.
std::optional<std::string> appendOnnxRgb8OutputTail(const std::string& modelBytes,
                                                    std::string& reason);

// File form: reads `source`, writes the packed model to `dest`. Returns false
// with `reason` set when the model does not qualify or a file cannot be read
// or written; `dest` is not left behind in that case.
bool writeOnnxWithRgb8Output(const std::filesystem::path& source,
                             const std::filesystem::path& dest,
                             std::string& reason);

}  // namespace ave
