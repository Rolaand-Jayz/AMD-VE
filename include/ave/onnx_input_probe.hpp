#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace ave {

// The image input of an ONNX model, read straight from the protobuf
// without an ONNX runtime. Used to compile with an explicit input shape
// (by axis position) instead of binding sizes by dim_param name, because
// some published exports label the spatial axes the wrong way round
// (axis 2 called "width" in an NCHW tensor), which silently compiles a
// transposed program.
struct OnnxImageInput {
    std::string name;
    bool nchw = true;                   // false = NHWC
    std::vector<std::string> dimNames;  // "" for fixed axes
    std::vector<std::int64_t> dimValues;  // 0 for symbolic axes

    // True when the dim_param names of the spatial axes contradict their
    // position (e.g. the NCHW height axis is named "width").
    bool spatialAxisNamesSwapped() const;

    // True when both spatial axes are symbolic, i.e. the compile chooses the
    // frame size. Fixed-shape models must keep their own size.
    bool spatialAxesDynamic() const;

    // "@name" plus the four dimensions, in the order migraphx-driver's
    // --input-dim expects, for a frame of width x height.
    std::vector<std::string> driverInputDim(int width, int height, int batch) const;
};

// Parses `bytes` (a serialized ModelProto). Returns nullopt unless the graph
// has exactly one rank-4 non-initializer input with a fixed channel axis of 3
// (NCHW or NHWC). Other inputs are allowed only when they are fixed-shape
// tensors of another rank (scalar control inputs such as strength dials).
std::optional<OnnxImageInput> parseOnnxImageInput(const std::string& bytes, std::string& error);

// Reads and parses a model file. Results are cached per path, size and
// modification time.
std::optional<OnnxImageInput> probeOnnxImageInput(const std::string& path, std::string& error);

}  // namespace ave
