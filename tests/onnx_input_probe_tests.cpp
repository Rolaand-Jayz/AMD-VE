// Assertions must stay active in Release test builds.
#undef NDEBUG

#include <cassert>
#include <cstdint>
#include <string>
#include <vector>

#include "ave/onnx_input_probe.hpp"

namespace {

// ── Tiny protobuf writer for building test models ──────────────────
std::string varint(std::uint64_t v) {
    std::string out;
    while (v >= 0x80) {
        out.push_back(static_cast<char>((v & 0x7F) | 0x80));
        v >>= 7;
    }
    out.push_back(static_cast<char>(v));
    return out;
}
std::string fieldBytes(std::uint32_t field, const std::string& payload) {
    return varint((static_cast<std::uint64_t>(field) << 3) | 2) + varint(payload.size()) + payload;
}
std::string fieldVarint(std::uint32_t field, std::uint64_t v) {
    return varint(static_cast<std::uint64_t>(field) << 3) + varint(v);
}

// dims: value > 0 = fixed, otherwise the name is used as dim_param.
std::string valueInfo(const std::string& name,
                      const std::vector<std::pair<std::int64_t, std::string>>& dims) {
    std::string shape;
    for (const auto& [value, param] : dims) {
        shape += fieldBytes(1, value > 0 ? fieldVarint(1, static_cast<std::uint64_t>(value))
                                         : fieldBytes(2, param));
    }
    const std::string tensor = fieldVarint(1, 1) + fieldBytes(2, shape);  // elem_type FLOAT
    return fieldBytes(1, name) + fieldBytes(2, fieldBytes(1, tensor));
}
std::string initializer(const std::string& name) {
    return fieldVarint(1, 4) + fieldBytes(8, name) + fieldBytes(9, std::string(16, '\0'));
}
std::string model(const std::string& graph) {
    // ir_version, producer_name, graph
    return fieldVarint(1, 8) + fieldBytes(2, "test") + fieldBytes(7, graph);
}

void testSwappedNchwInput() {
    // Published ESRGAN exports: NCHW data, axes named [batch, 3, width, height].
    const std::string graph =
        fieldBytes(1, "node-placeholder") +
        fieldBytes(5, initializer("conv.weight")) +
        fieldBytes(11, valueInfo("input", {{0, "batch_size"}, {3, ""}, {0, "width"}, {0, "height"}})) +
        fieldBytes(11, valueInfo("conv.weight", {{64, ""}, {3, ""}, {3, ""}, {3, ""}}));
    std::string error;
    const auto in = ave::parseOnnxImageInput(model(graph), error);
    assert(in.has_value());
    assert(in->name == "input");
    assert(in->nchw);
    assert(in->spatialAxesDynamic());
    assert(in->spatialAxisNamesSwapped());
    // Shape is bound by position: N, C, H, W for a 960x540 frame.
    const auto dims = in->driverInputDim(960, 540, 1);
    assert((dims == std::vector<std::string>{"@input", "1", "3", "540", "960"}));
}

void testCorrectlyNamedInput() {
    const std::string graph =
        fieldBytes(11, valueInfo("lq", {{0, "batch_size"}, {3, ""}, {0, "height"}, {0, "width"}}));
    std::string error;
    const auto in = ave::parseOnnxImageInput(model(graph), error);
    assert(in.has_value());
    assert(!in->spatialAxisNamesSwapped());
}

void testNhwcAndFixedBatch() {
    const std::string graph =
        fieldBytes(11, valueInfo("img", {{1, ""}, {0, "h"}, {0, "w"}, {3, ""}}));
    std::string error;
    const auto in = ave::parseOnnxImageInput(model(graph), error);
    assert(in.has_value());
    assert(!in->nchw);
    assert(!in->spatialAxisNamesSwapped());
    const auto dims = in->driverInputDim(640, 360, 4);  // fixed batch 1 wins
    assert((dims == std::vector<std::string>{"@img", "1", "360", "640", "3"}));
}

void testFixedShapeIsNotDynamic() {
    const std::string graph =
        fieldBytes(11, valueInfo("input.1", {{1, ""}, {3, ""}, {64, ""}, {64, ""}}));
    std::string error;
    const auto in = ave::parseOnnxImageInput(model(graph), error);
    assert(in.has_value());
    assert(!in->spatialAxesDynamic());
}

void testImageInputWithControlInputs() {
    // Models with built-in strength dials: one image plus [1] scalar inputs.
    const std::string graph =
        fieldBytes(11, valueInfo("input", {{1, ""}, {3, ""}, {0, "height"}, {0, "width"}})) +
        fieldBytes(11, valueInfo("denoise_strength", {{1, ""}})) +
        fieldBytes(11, valueInfo("deblur_strength", {{1, ""}}));
    std::string error;
    const auto in = ave::parseOnnxImageInput(model(graph), error);
    assert(in.has_value());
    assert(in->name == "input");
    assert(in->spatialAxesDynamic());
    const auto dims = in->driverInputDim(960, 540, 1);
    assert((dims == std::vector<std::string>{"@input", "1", "3", "540", "960"}));

    // A control input with a symbolic size cannot be bound by position.
    const std::string symbolic =
        fieldBytes(11, valueInfo("input", {{1, ""}, {3, ""}, {0, "height"}, {0, "width"}})) +
        fieldBytes(11, valueInfo("strength", {{0, "n"}}));
    error.clear();
    assert(!ave::parseOnnxImageInput(model(symbolic), error).has_value());
    assert(!error.empty());
}

void testRejectsMultipleInputsAndGarbage() {
    const std::string graph =
        fieldBytes(11, valueInfo("img0", {{1, ""}, {3, ""}, {0, "h"}, {0, "w"}})) +
        fieldBytes(11, valueInfo("img1", {{1, ""}, {3, ""}, {0, "h"}, {0, "w"}}));
    std::string error;
    assert(!ave::parseOnnxImageInput(model(graph), error).has_value());
    assert(!error.empty());

    error.clear();
    assert(!ave::parseOnnxImageInput(std::string("\xff\xff\xff", 3), error).has_value());
    assert(!error.empty());
}

}  // namespace

int main() {
    testSwappedNchwInput();
    testCorrectlyNamedInput();
    testNhwcAndFixedBatch();
    testFixedShapeIsNotDynamic();
    testImageInputWithControlInputs();
    testRejectsMultipleInputsAndGarbage();
    return 0;
}
