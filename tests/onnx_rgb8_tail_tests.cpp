// Tests for the packed 8-bit output tail (ave/onnx_rgb8_tail.hpp).
// With two arguments it instead writes the packed form of a real model:
//   onnx_rgb8_tail_tests <source.onnx> <packed.onnx>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

#include "ave/onnx_rgb8_tail.hpp"

namespace {

void check(bool condition, const std::string& message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << std::endl;
        std::exit(1);
    }
}

void putVarint(std::string& out, std::uint64_t value) {
    while (value >= 0x80u) {
        out.push_back(static_cast<char>((value & 0x7Fu) | 0x80u));
        value >>= 7;
    }
    out.push_back(static_cast<char>(value));
}
void putInt(std::string& out, std::uint32_t field, std::uint64_t value) {
    putVarint(out, static_cast<std::uint64_t>(field) << 3);
    putVarint(out, value);
}
void putBytes(std::string& out, std::uint32_t field, const std::string& bytes) {
    putVarint(out, (static_cast<std::uint64_t>(field) << 3) | 2u);
    putVarint(out, bytes.size());
    out.append(bytes);
}

struct Dim {
    std::int64_t value = -1;
    std::string name;
};

std::string valueInfo(const std::string& name, std::uint64_t elemType, const std::vector<Dim>& dims) {
    std::string shape;
    for (const auto& dim : dims) {
        std::string d;
        if (dim.value >= 0) {
            putInt(d, 1, static_cast<std::uint64_t>(dim.value));
        } else {
            putBytes(d, 2, dim.name);
        }
        putBytes(shape, 1, d);
    }
    std::string tensor;
    putInt(tensor, 1, elemType);
    putBytes(tensor, 2, shape);
    std::string type;
    putBytes(type, 1, tensor);
    std::string info;
    putBytes(info, 1, name);
    putBytes(info, 2, type);
    return info;
}

// A one-node model: output = Identity(input).
std::string model(std::uint64_t opset, std::uint64_t elemType, const std::vector<Dim>& outDims,
                  int outputCount = 1, const std::vector<Dim>& secondInput = {}) {
    std::string node;
    putBytes(node, 1, "input");
    putBytes(node, 2, "output");
    putBytes(node, 4, "Identity");
    std::string graph;
    putBytes(graph, 1, node);
    putBytes(graph, 2, "g");
    putBytes(graph, 11, valueInfo("input", elemType, outDims));
    if (!secondInput.empty()) {
        putBytes(graph, 11, valueInfo("second", elemType, secondInput));
    }
    for (int i = 0; i < outputCount; ++i) {
        putBytes(graph, 12, valueInfo(i == 0 ? "output" : "extra", elemType, outDims));
    }
    std::string opsetImport;
    putInt(opsetImport, 2, opset);
    std::string bytes;
    putInt(bytes, 1, 8);  // ir_version
    putBytes(bytes, 8, opsetImport);
    putBytes(bytes, 7, graph);
    return bytes;
}

const std::vector<Dim> kImage = {{1, ""}, {3, ""}, {-1, "height"}, {-1, "width"}};

void testAddsTheTail() {
    std::string reason;
    const std::string source = model(17, 1, kImage);
    const auto packed = ave::appendOnnxRgb8OutputTail(source, reason);
    check(packed.has_value(), "a float32 [N,3,H,W] model should qualify: " + reason);
    check(packed->size() > source.size(), "packed model should be larger than its source");
    for (const char* expected : {ave::kOnnxRgb8OutputName, "Transpose", "Clip", "Cast", "Identity",
                                 "height", "width"}) {
        check(packed->find(expected) != std::string::npos,
              std::string("packed model should mention ") + expected);
    }
    // The old output stays as an inner value but is no longer the graph output:
    // packing again finds the packed output and refuses.
    std::string again;
    check(!ave::appendOnnxRgb8OutputTail(*packed, again).has_value() &&
              again.find("already") != std::string::npos,
          "a packed model should not be packed twice: " + again);
}

void testRefusesModelsThatDoNotQualify() {
    std::string reason;
    check(!ave::appendOnnxRgb8OutputTail(model(12, 1, kImage), reason).has_value() &&
              reason.find("opset") != std::string::npos,
          "opset 12 should be refused: " + reason);
    check(!ave::appendOnnxRgb8OutputTail(model(17, 10, kImage), reason).has_value() &&
              reason.find("float32") != std::string::npos,
          "a float16 output should be refused: " + reason);
    check(!ave::appendOnnxRgb8OutputTail(
               model(17, 1, {{1, ""}, {1, ""}, {-1, "h"}, {-1, "w"}}), reason).has_value(),
          "a 1-channel output should be refused");
    check(!ave::appendOnnxRgb8OutputTail(
               model(17, 1, {{1, ""}, {-1, "c"}, {-1, "h"}, {-1, "w"}}), reason).has_value(),
          "an output with an unknown channel count should be refused");
    check(!ave::appendOnnxRgb8OutputTail(model(17, 1, {{3, ""}, {-1, "h"}, {-1, "w"}}), reason)
               .has_value(),
          "a rank-3 output should be refused");
    check(!ave::appendOnnxRgb8OutputTail(model(17, 1, kImage, 2), reason).has_value() &&
              reason.find("outputs") != std::string::npos,
          "two outputs should be refused: " + reason);
    check(!ave::appendOnnxRgb8OutputTail(model(17, 1, kImage, 1, kImage), reason).has_value() &&
              reason.find("exactly one") != std::string::npos,
          "a model with two image inputs should be refused: " + reason);
    check(ave::appendOnnxRgb8OutputTail(model(17, 1, kImage, 1, {{1, ""}}), reason).has_value(),
          "a scalar control input beside the image should be fine: " + reason);
    check(!ave::appendOnnxRgb8OutputTail("\xff\xff\xff not a model", reason).has_value(),
          "garbage should be refused");
    check(!ave::appendOnnxRgb8OutputTail("", reason).has_value(), "an empty file should be refused");
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 3) {
        std::string reason;
        if (!ave::writeOnnxWithRgb8Output(argv[1], argv[2], reason)) {
            std::cerr << reason << std::endl;
            return 2;
        }
        std::cout << "wrote " << argv[2] << std::endl;
        return 0;
    }
    testAddsTheTail();
    testRefusesModelsThatDoNotQualify();
    std::cout << "onnx_rgb8_tail_tests passed" << std::endl;
    return 0;
}
