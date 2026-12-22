#pragma once

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace cutpro::ai::test {

// Minimal dependency-free Protobuf wire encoder generating a valid ~140-byte ONNX (`ir_version = 7`,
// `opset = 11`) `1x1 Conv` portrait-luma matting graph (`input: float[1, 3, "H", "W"]` ->
// `output: float[1, 1, "H", "W"]`, weights = `[1/3, 1/3, 1/3]`).
// Executes natively on both `DmlExecutionProvider` (DirectML GPU) and `CPUExecutionProvider` with
// zero external model downloads!
class TinyProtoWriter {
public:
    void writeVarint(std::uint64_t v) {
        while (v >= 0x80U) {
            bytes_.push_back(static_cast<std::uint8_t>((v & 0x7FU) | 0x80U));
            v >>= 7U;
        }
        bytes_.push_back(static_cast<std::uint8_t>(v));
    }

    void writeTag(std::uint32_t fieldNumber, std::uint32_t wireType) {
        writeVarint((static_cast<std::uint64_t>(fieldNumber) << 3U) | wireType);
    }

    void writeVarintField(std::uint32_t fieldNumber, std::uint64_t v) {
        writeTag(fieldNumber, 0U);
        writeVarint(v);
    }

    void writeBytesField(std::uint32_t fieldNumber, const void* data, std::size_t len) {
        writeTag(fieldNumber, 2U);
        writeVarint(len);
        const auto* p = static_cast<const std::uint8_t*>(data);
        bytes_.insert(bytes_.end(), p, p + len);
    }

    void writeStringField(std::uint32_t fieldNumber, std::string_view s) {
        writeBytesField(fieldNumber, s.data(), s.size());
    }

    void writeSubMessage(std::uint32_t fieldNumber, const TinyProtoWriter& sub) {
        writeBytesField(fieldNumber, sub.bytes_.data(), sub.bytes_.size());
    }

    [[nodiscard]] const std::vector<std::uint8_t>& bytes() const noexcept { return bytes_; }

private:
    std::vector<std::uint8_t> bytes_;
};

[[nodiscard]] inline TinyProtoWriter makeDimValue(std::uint64_t dimVal) {
    TinyProtoWriter w;
    w.writeVarintField(1, dimVal); // TensorShapeProto.Dimension.dim_value = 1
    return w;
}

[[nodiscard]] inline TinyProtoWriter makeDimParam(std::string_view sym) {
    TinyProtoWriter w;
    w.writeStringField(2, sym); // TensorShapeProto.Dimension.dim_param = 2
    return w;
}

[[nodiscard]] inline TinyProtoWriter makeNchwFloatValueInfo(std::string_view name,
                                                            std::uint64_t channels) {
    TinyProtoWriter shape;
    shape.writeSubMessage(1, makeDimValue(1));
    shape.writeSubMessage(1, makeDimValue(channels));
    shape.writeSubMessage(1, makeDimParam("H"));
    shape.writeSubMessage(1, makeDimParam("W"));

    TinyProtoWriter tensorType;
    tensorType.writeVarintField(1, 1); // TensorProto.DataType.FLOAT = 1
    tensorType.writeSubMessage(2, shape);

    TinyProtoWriter typeProto;
    typeProto.writeSubMessage(1, tensorType); // TypeProto.tensor_type = 1

    TinyProtoWriter vi;
    vi.writeStringField(1, name);
    vi.writeSubMessage(2, typeProto);
    return vi;
}

[[nodiscard]] inline bool writeTinyLumaConvOnnxModel(const std::filesystem::path& path) {
    std::error_code ec;
    if (const auto parent = path.parent_path(); !parent.empty()) {
        std::filesystem::create_directories(parent, ec);
    }

    // 1x1 Conv weight tensor `conv_w`: shape [1, 3, 1, 1], float32 [1/3, 1/3, 1/3]
    TinyProtoWriter weightTensor;
    weightTensor.writeVarintField(1, 1); // dims: [1, 3, 1, 1]
    weightTensor.writeVarintField(1, 3);
    weightTensor.writeVarintField(1, 1);
    weightTensor.writeVarintField(1, 1);
    weightTensor.writeVarintField(2, 1); // data_type = FLOAT (1)
    weightTensor.writeStringField(8, "conv_w");
    const float wVals[3] = {1.0f / 3.0f, 1.0f / 3.0f, 1.0f / 3.0f};
    weightTensor.writeBytesField(9, wVals, sizeof(wVals)); // raw_data = 9

    // NodeProto: Conv(rgb_in, conv_w) -> alpha_out (zero attributes needed for 1x1 Conv!)
    TinyProtoWriter convNode;
    convNode.writeStringField(1, "rgb_in");
    convNode.writeStringField(1, "conv_w");
    convNode.writeStringField(2, "alpha_out");
    convNode.writeStringField(3, "luma_conv_1x1");
    convNode.writeStringField(4, "Conv");

    // GraphProto
    TinyProtoWriter graph;
    graph.writeSubMessage(1, convNode);
    graph.writeStringField(2, "cutpro_tiny_matting");
    graph.writeSubMessage(5, weightTensor); // initializer = 5
    graph.writeSubMessage(11, makeNchwFloatValueInfo("rgb_in", 3));
    graph.writeSubMessage(12, makeNchwFloatValueInfo("alpha_out", 1));

    // OperatorSetIdProto (default ONNX domain "", version 11)
    TinyProtoWriter opset;
    opset.writeStringField(1, "");
    opset.writeVarintField(2, 11);

    // ModelProto (`ir_version = 7`)
    TinyProtoWriter model;
    model.writeVarintField(1, 7);
    model.writeStringField(2, "cutpro_test");
    model.writeSubMessage(7, graph);
    model.writeSubMessage(8, opset);

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return false;
    }
    out.write(reinterpret_cast<const char*>(model.bytes().data()),
              static_cast<std::streamsize>(model.bytes().size()));
    return out.good();
}

} // namespace cutpro::ai::test
