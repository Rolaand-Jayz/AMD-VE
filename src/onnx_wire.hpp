#pragma once

// Protobuf wire format, just what the ONNX rewrites in this directory need:
// split a message into its top-level fields, and write fields back out.
// Internal to src/; not part of the public headers.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ave::onnx_wire {

inline constexpr std::uint32_t kVarint = 0;
inline constexpr std::uint32_t kFixed64 = 1;
inline constexpr std::uint32_t kLengthDelimited = 2;
inline constexpr std::uint32_t kFixed32 = 5;

struct Field {
    std::uint32_t number = 0;
    std::uint32_t wireType = 0;
    std::uint64_t varint = 0;       // kVarint
    std::string_view payload;       // kLengthDelimited: the content; fixed: the raw bytes
    std::string_view raw;           // tag + value, as found
};

inline bool readVarint(std::string_view data, std::size_t& pos, std::uint64_t& value) {
    value = 0;
    for (int shift = 0; shift < 64; shift += 7) {
        if (pos >= data.size()) {
            return false;
        }
        const auto byte = static_cast<std::uint8_t>(data[pos++]);
        value |= static_cast<std::uint64_t>(byte & 0x7Fu) << shift;
        if ((byte & 0x80u) == 0u) {
            return true;
        }
    }
    return false;
}

// Splits one message into its top-level fields. False on malformed input.
inline bool readFields(std::string_view message, std::vector<Field>& fields) {
    fields.clear();
    std::size_t pos = 0;
    while (pos < message.size()) {
        const std::size_t start = pos;
        std::uint64_t tag = 0;
        if (!readVarint(message, pos, tag)) {
            return false;
        }
        Field field;
        field.number = static_cast<std::uint32_t>(tag >> 3);
        field.wireType = static_cast<std::uint32_t>(tag & 0x7u);
        switch (field.wireType) {
            case kVarint:
                if (!readVarint(message, pos, field.varint)) {
                    return false;
                }
                break;
            case kFixed64:
            case kFixed32: {
                const std::size_t size = field.wireType == kFixed64 ? 8u : 4u;
                if (message.size() - pos < size) {
                    return false;
                }
                field.payload = message.substr(pos, size);
                pos += size;
                break;
            }
            case kLengthDelimited: {
                std::uint64_t size = 0;
                if (!readVarint(message, pos, size) || message.size() - pos < size) {
                    return false;
                }
                field.payload = message.substr(pos, static_cast<std::size_t>(size));
                pos += static_cast<std::size_t>(size);
                break;
            }
            default:
                return false;
        }
        field.raw = message.substr(start, pos - start);
        fields.push_back(field);
    }
    return true;
}

inline void putVarint(std::string& out, std::uint64_t value) {
    while (value >= 0x80u) {
        out.push_back(static_cast<char>((value & 0x7Fu) | 0x80u));
        value >>= 7;
    }
    out.push_back(static_cast<char>(value));
}

inline void putTag(std::string& out, std::uint32_t number, std::uint32_t wireType) {
    putVarint(out, (static_cast<std::uint64_t>(number) << 3) | wireType);
}

inline void putVarintField(std::string& out, std::uint32_t number, std::uint64_t value) {
    putTag(out, number, kVarint);
    putVarint(out, value);
}

inline void putBytesField(std::string& out, std::uint32_t number, std::string_view bytes) {
    putTag(out, number, kLengthDelimited);
    putVarint(out, bytes.size());
    out.append(bytes);
}

// The ai.onnx opset a serialized ModelProto declares, or -1 when it declares
// none. False when the opset list is malformed.
inline bool readDefaultOpset(const std::vector<Field>& modelFields, std::int64_t& opset) {
    opset = -1;
    for (const auto& field : modelFields) {
        if (field.number != 8 || field.wireType != kLengthDelimited) {
            continue;
        }
        std::vector<Field> opsetFields;
        if (!readFields(field.payload, opsetFields)) {
            return false;
        }
        std::string_view domain;
        std::int64_t version = -1;
        for (const auto& opsetField : opsetFields) {
            if (opsetField.number == 1 && opsetField.wireType == kLengthDelimited) {
                domain = opsetField.payload;
            } else if (opsetField.number == 2 && opsetField.wireType == kVarint) {
                version = static_cast<std::int64_t>(opsetField.varint);
            }
        }
        if (domain.empty() || domain == "ai.onnx") {
            opset = version;
        }
    }
    return true;
}

}  // namespace ave::onnx_wire
