#include "ave/onnx_rgb8_tail.hpp"

#include "onnx_wire.hpp"

#include <cstdint>
#include <cstring>
#include <fstream>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <vector>

namespace ave {

namespace {

using namespace onnx_wire;

// ── ONNX pieces ──────────────────────────────────────────────────
constexpr std::uint64_t kOnnxFloat = 1;
constexpr std::uint64_t kOnnxUint8 = 2;
constexpr std::uint64_t kOnnxInt32 = 6;
constexpr std::uint64_t kAttributeInt = 2;
constexpr std::uint64_t kAttributeInts = 7;

std::string intAttribute(std::string_view name, std::int64_t value) {
    std::string attribute;
    putBytesField(attribute, 1, name);
    putVarintField(attribute, 3, static_cast<std::uint64_t>(value));
    putVarintField(attribute, 20, kAttributeInt);
    return attribute;
}

std::string intsAttribute(std::string_view name, const std::vector<std::int64_t>& values) {
    std::string attribute;
    putBytesField(attribute, 1, name);
    for (const auto value : values) {
        putVarintField(attribute, 8, static_cast<std::uint64_t>(value));
    }
    putVarintField(attribute, 20, kAttributeInts);
    return attribute;
}

std::string node(std::string_view opType,
                 const std::vector<std::string_view>& inputs,
                 std::string_view output,
                 const std::vector<std::string>& attributes = {}) {
    std::string proto;
    for (const auto input : inputs) {
        putBytesField(proto, 1, input);
    }
    putBytesField(proto, 2, output);
    putBytesField(proto, 3, std::string(output) + "_node");
    putBytesField(proto, 4, opType);
    for (const auto& attribute : attributes) {
        putBytesField(proto, 5, attribute);
    }
    return proto;
}

template <typename T>
std::string scalarInitializer(std::string_view name, std::uint64_t dataType, T value) {
    std::string proto;
    putVarintField(proto, 2, dataType);
    putBytesField(proto, 8, name);
    char raw[sizeof(T)];
    std::memcpy(raw, &value, sizeof(T));  // ONNX raw_data is little-endian, as is every target
    putBytesField(proto, 9, std::string_view(raw, sizeof(T)));
    return proto;
}

struct OutputInfo {
    std::string name;
    std::uint64_t elemType = 0;
    std::vector<std::string> dims;      // serialized TensorShapeProto.Dimension, in order
    std::vector<std::int64_t> dimValue; // -1 = symbolic or unknown
};

bool parseOutputInfo(std::string_view valueInfo, OutputInfo& info) {
    std::vector<Field> fields;
    if (!readFields(valueInfo, fields)) {
        return false;
    }
    for (const auto& field : fields) {
        if (field.number == 1 && field.wireType == kLengthDelimited) {
            info.name = std::string(field.payload);
        } else if (field.number == 2 && field.wireType == kLengthDelimited) {
            std::vector<Field> typeFields;
            if (!readFields(field.payload, typeFields)) {
                return false;
            }
            for (const auto& typeField : typeFields) {
                if (typeField.number != 1 || typeField.wireType != kLengthDelimited) {
                    continue;  // not a tensor type
                }
                std::vector<Field> tensorFields;
                if (!readFields(typeField.payload, tensorFields)) {
                    return false;
                }
                for (const auto& tensorField : tensorFields) {
                    if (tensorField.number == 1 && tensorField.wireType == kVarint) {
                        info.elemType = tensorField.varint;
                    } else if (tensorField.number == 2 && tensorField.wireType == kLengthDelimited) {
                        std::vector<Field> shapeFields;
                        if (!readFields(tensorField.payload, shapeFields)) {
                            return false;
                        }
                        for (const auto& dim : shapeFields) {
                            if (dim.number != 1 || dim.wireType != kLengthDelimited) {
                                continue;
                            }
                            std::vector<Field> dimFields;
                            if (!readFields(dim.payload, dimFields)) {
                                return false;
                            }
                            std::int64_t value = -1;
                            for (const auto& dimField : dimFields) {
                                if (dimField.number == 1 && dimField.wireType == kVarint) {
                                    value = static_cast<std::int64_t>(dimField.varint);
                                }
                            }
                            info.dims.emplace_back(dim.payload);
                            info.dimValue.push_back(value);
                        }
                    }
                }
            }
        }
    }
    return true;
}

}  // namespace

std::optional<std::string> appendOnnxRgb8OutputTail(const std::string& modelBytes,
                                                    std::string& reason) {
    std::vector<Field> modelFields;
    if (!readFields(modelBytes, modelFields)) {
        reason = "The file is not a readable ONNX model.";
        return std::nullopt;
    }

    const Field* graph = nullptr;
    for (const auto& field : modelFields) {
        if (field.number == 7 && field.wireType == kLengthDelimited) {
            graph = &field;
        }
    }
    std::int64_t opset = -1;
    if (!readDefaultOpset(modelFields, opset)) {
        reason = "The ONNX opset list is malformed.";
        return std::nullopt;
    }
    if (graph == nullptr) {
        reason = "The ONNX model has no graph.";
        return std::nullopt;
    }
    if (opset < 13) {
        reason = "The model uses ONNX opset " + std::to_string(opset)
               + "; the packed 8-bit output needs opset 13 or newer.";
        return std::nullopt;
    }

    std::vector<Field> graphFields;
    if (!readFields(graph->payload, graphFields)) {
        reason = "The ONNX graph is malformed.";
        return std::nullopt;
    }
    std::vector<const Field*> outputs;
    for (const auto& field : graphFields) {
        if (field.number == 12 && field.wireType == kLengthDelimited) {
            outputs.push_back(&field);
        }
    }
    if (outputs.size() != 1u) {
        reason = "The model has " + std::to_string(outputs.size())
               + " outputs; the packed 8-bit output needs exactly one.";
        return std::nullopt;
    }
    OutputInfo output;
    if (!parseOutputInfo(outputs.front()->payload, output) || output.name.empty()) {
        reason = "The model output description is malformed.";
        return std::nullopt;
    }
    if (output.name == kOnnxRgb8OutputName) {
        reason = "The model already has the packed 8-bit output.";
        return std::nullopt;
    }
    if (output.elemType != kOnnxFloat) {
        reason = "The model output is not float32.";
        return std::nullopt;
    }
    if (output.dims.size() != 4u || output.dimValue[1] != 3) {
        reason = "The model output is not a 3-channel [N,3,H,W] image.";
        return std::nullopt;
    }

    // Only plain picture-in, picture-out models: one float32 [N,3,H,W] image
    // input (scalar controls beside it are fine). That leaves out frame
    // interpolation and other models that take several images or stacked
    // frames, whose callers expect the float output.
    std::unordered_set<std::string> initializerNames;
    for (const auto& field : graphFields) {
        if (field.number != 5 || field.wireType != kLengthDelimited) {
            continue;
        }
        std::vector<Field> tensorFields;
        if (!readFields(field.payload, tensorFields)) {
            reason = "An ONNX initializer is malformed.";
            return std::nullopt;
        }
        for (const auto& tensorField : tensorFields) {
            if (tensorField.number == 8 && tensorField.wireType == kLengthDelimited) {
                initializerNames.emplace(tensorField.payload);
            }
        }
    }
    int imageInputs = 0;
    bool imageInputIsRgb = false;
    for (const auto& field : graphFields) {
        if (field.number != 11 || field.wireType != kLengthDelimited) {
            continue;
        }
        OutputInfo input;
        if (!parseOutputInfo(field.payload, input)) {
            reason = "A model input description is malformed.";
            return std::nullopt;
        }
        if (initializerNames.count(input.name) != 0u || input.dims.size() != 4u) {
            continue;
        }
        ++imageInputs;
        imageInputIsRgb = input.elemType == kOnnxFloat && input.dimValue[1] == 3;
    }
    if (imageInputs != 1 || !imageInputIsRgb) {
        reason = "The model does not take exactly one float32 [N,3,H,W] image.";
        return std::nullopt;
    }

    // out -> clamp 0..1 -> x32768 -> int32 -> (n*255 + 16384) / 32768 -> uint8 -> NHWC.
    // The x32768 step is exact in half and single precision alike, and the
    // integer steps round n*255/32768 half up, so the bytes match the CPU
    // conversion's clamp(v*255)+0.5 for any value a half-float can hold down
    // to 1/16; darker values can differ by one step in rare cases, because
    // their fraction below 1/32768 is cut off.
    const std::string p = "ave_rgb8_";
    std::string addedNodes;
    const auto addNode = [&addedNodes](const std::string& proto) {
        putBytesField(addedNodes, 1, proto);
    };
    addNode(node("Clip", {output.name, p + "zero", p + "one"}, p + "clamped"));
    addNode(node("Mul", {p + "clamped", p + "scale"}, p + "scaled"));
    addNode(node("Cast", {p + "scaled"}, p + "fixed",
                 {intAttribute("to", static_cast<std::int64_t>(kOnnxInt32))}));
    addNode(node("Mul", {p + "fixed", p + "k255"}, p + "times255"));
    addNode(node("Add", {p + "times255", p + "half"}, p + "biased"));
    addNode(node("Div", {p + "biased", p + "divisor"}, p + "level"));
    addNode(node("Cast", {p + "level"}, p + "bytes",
                 {intAttribute("to", static_cast<std::int64_t>(kOnnxUint8))}));
    addNode(node("Transpose", {p + "bytes"}, kOnnxRgb8OutputName,
                 {intsAttribute("perm", {0, 2, 3, 1})}));

    std::string addedInitializers;
    const auto addInitializer = [&addedInitializers](const std::string& proto) {
        putBytesField(addedInitializers, 5, proto);
    };
    addInitializer(scalarInitializer<float>(p + "zero", kOnnxFloat, 0.0f));
    addInitializer(scalarInitializer<float>(p + "one", kOnnxFloat, 1.0f));
    addInitializer(scalarInitializer<float>(p + "scale", kOnnxFloat, 32768.0f));
    addInitializer(scalarInitializer<std::int32_t>(p + "k255", kOnnxInt32, 255));
    addInitializer(scalarInitializer<std::int32_t>(p + "half", kOnnxInt32, 16384));
    addInitializer(scalarInitializer<std::int32_t>(p + "divisor", kOnnxInt32, 32768));

    std::string shape;
    for (const std::size_t index : {0u, 2u, 3u, 1u}) {
        putBytesField(shape, 1, output.dims[index]);
    }
    std::string tensorType;
    putVarintField(tensorType, 1, kOnnxUint8);
    putBytesField(tensorType, 2, shape);
    std::string type;
    putBytesField(type, 1, tensorType);
    std::string newOutput;
    putBytesField(newOutput, 1, kOnnxRgb8OutputName);
    putBytesField(newOutput, 2, type);

    std::string newGraph;
    newGraph.reserve(graph->payload.size() + addedNodes.size() + addedInitializers.size() + 256u);
    for (const auto& field : graphFields) {
        if (&field == outputs.front()) {
            continue;  // replaced below
        }
        newGraph.append(field.raw);
    }
    newGraph.append(addedNodes);
    newGraph.append(addedInitializers);
    putBytesField(newGraph, 12, newOutput);

    std::string newModel;
    newModel.reserve(modelBytes.size() + newGraph.size() - graph->payload.size() + 16u);
    for (const auto& field : modelFields) {
        if (&field == graph) {
            putBytesField(newModel, 7, newGraph);
        } else {
            newModel.append(field.raw);
        }
    }
    return newModel;
}

bool writeOnnxWithRgb8Output(const std::filesystem::path& source,
                             const std::filesystem::path& dest,
                             std::string& reason) {
    std::ifstream in(source, std::ios::binary);
    if (!in) {
        reason = "Cannot read " + source.string() + '.';
        return false;
    }
    std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto packed = appendOnnxRgb8OutputTail(bytes, reason);
    if (!packed.has_value()) {
        return false;
    }
    std::ofstream out(dest, std::ios::binary | std::ios::trunc);
    out.write(packed->data(), static_cast<std::streamsize>(packed->size()));
    out.close();
    if (!out) {
        std::error_code ec;
        std::filesystem::remove(dest, ec);
        reason = "Cannot write " + dest.string() + '.';
        return false;
    }
    return true;
}

}  // namespace ave
