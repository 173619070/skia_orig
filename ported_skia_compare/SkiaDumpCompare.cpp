#include "SkiaPlanDumpIO.h"

#include <cstdint>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {

using skia_port::FillRule;
using skia_port::Mat3;
using skia_port::PatchBufferData;
using skia_port::RectF;
using skia_port::StrokeCap;
using skia_port::StrokeJoin;
using skia_port::TessCapturePlan;
using skia_port::TessDrawCommand;
using skia_port::TessInputPathInfo;
using skia_port::TessNodePaintInfo;
using skia_port::TessNodeStyleInfo;
using skia_port::TessPassPlan;
using skia_port::TessProgramInfo;
using skia_port::Vec2;

struct OrderedFields {
    std::vector<std::pair<std::string, std::string>> items;
    std::unordered_map<std::string, std::string> lookup;
};

struct ParsedPathSignature {
    OrderedFields header;
    std::vector<OrderedFields> entries;
};

static void print_usage() {
    std::cerr << "Usage: SkiaDumpCompare <lhsDump> <rhsDump>\n";
}

static uint32_t float_bits(float value) {
    uint32_t bits = 0;
    static_assert(sizeof(bits) == sizeof(value), "float_bits size mismatch");
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

static std::string hex_u32(uint32_t value) {
    std::ostringstream oss;
    oss << "0x" << std::hex << std::nouppercase << std::setfill('0') << std::setw(8) << value;
    return oss.str();
}

static std::string hex_f32(float value) {
    return hex_u32(float_bits(value));
}

static std::string format_bool(bool value) {
    return value ? "1" : "0";
}

static std::string format_u32(uint32_t value) {
    return std::to_string(value);
}

static std::string format_i32(int32_t value) {
    return std::to_string(value);
}

static std::string format_enum(uint32_t value) {
    return std::to_string(value);
}

static std::string format_vec2(const Vec2& value) {
    return hex_f32(value.x) + "," + hex_f32(value.y);
}

static std::string format_rectf(const RectF& value) {
    return hex_f32(value.left) + "," + hex_f32(value.top) + "," +
           hex_f32(value.right) + "," + hex_f32(value.bottom);
}

static std::string format_mat3(const Mat3& value) {
    std::ostringstream oss;
    for (int i = 0; i < 9; ++i) {
        if (i > 0) {
            oss << ",";
        }
        oss << hex_f32(value.v[i]);
    }
    return oss.str();
}

static std::string plan_context(size_t index, const TessCapturePlan& plan) {
    std::ostringstream oss;
    oss << "shape=" << index
        << " nodeTag=" << plan.node.nodeTag
        << " nodeId=" << plan.node.nodeId
        << " nodeIndex=" << plan.node.nodeIndex
        << " contourIndex=" << plan.node.contourIndex;
    return oss.str();
}

static std::string pathsig_context(const OrderedFields& entry) {
    auto get = [&](const char* key) -> std::string {
        if (const auto it = entry.lookup.find(key); it != entry.lookup.end()) {
            return it->second;
        }
        return "";
    };

    std::ostringstream oss;
    oss << "entry=" << get("entry")
        << " role=" << get("role")
        << " nodeTag=" << get("nodeTag")
        << " nodeId=" << get("nodeId")
        << " nodeIndex=" << get("nodeIndex")
        << " contourIndex=" << get("contourIndex");
    return oss.str();
}

static std::string diff_message(const std::string& kind,
                                const std::string& context,
                                const std::string& field,
                                const std::string& lhsValue,
                                const std::string& rhsValue) {
    std::ostringstream oss;
    oss << "[compare] different " << kind << " at " << context
        << " field=" << field
        << " lhs=" << lhsValue
        << " rhs=" << rhsValue;
    return oss.str();
}

static bool read_text_file(const std::string& path, std::string* outText, std::string* error) {
    if (!outText) {
        if (error) {
            *error = "outText is null";
        }
        return false;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        if (error) {
            *error = "failed to open file: " + path;
        }
        return false;
    }
    std::ostringstream oss;
    oss << in.rdbuf();
    *outText = oss.str();
    return true;
}

static bool parse_key_value_line(const std::string& line,
                                 std::string* outKey,
                                 std::string* outValue) {
    const size_t sep = line.find('=');
    if (sep == std::string::npos) {
        return false;
    }
    *outKey = line.substr(0, sep);
    *outValue = line.substr(sep + 1);
    return true;
}

static void add_field(OrderedFields* fields, std::string key, std::string value) {
    if (!fields) {
        return;
    }
    fields->items.emplace_back(key, value);
    fields->lookup[fields->items.back().first] = fields->items.back().second;
}

static bool parse_path_signature(const std::string& text,
                                 ParsedPathSignature* outSignature,
                                 std::string* error) {
    if (!outSignature) {
        if (error) {
            *error = "outSignature is null";
        }
        return false;
    }

    std::istringstream input(text);
    std::string line;
    bool headerDone = false;
    OrderedFields currentEntry;
    ParsedPathSignature parsed;
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line == "---") {
            if (!headerDone) {
                headerDone = true;
            } else if (!currentEntry.items.empty()) {
                parsed.entries.push_back(std::move(currentEntry));
                currentEntry = {};
            }
            continue;
        }
        if (line.empty()) {
            continue;
        }

        std::string key;
        std::string value;
        if (!parse_key_value_line(line, &key, &value)) {
            if (error) {
                *error = "invalid path signature line: " + line;
            }
            return false;
        }
        if (!headerDone) {
            add_field(&parsed.header, std::move(key), std::move(value));
        } else {
            add_field(&currentEntry, std::move(key), std::move(value));
        }
    }
    if (!currentEntry.items.empty()) {
        parsed.entries.push_back(std::move(currentEntry));
    }

    const auto formatIt = parsed.header.lookup.find("format");
    if (formatIt == parsed.header.lookup.end() ||
        formatIt->second.rfind("skia_path_signature_v", 0) != 0) {
        if (error) {
            *error = "not a path signature file";
        }
        return false;
    }

    *outSignature = std::move(parsed);
    return true;
}

static bool compare_ordered_fields(const OrderedFields& lhs,
                                   const OrderedFields& rhs,
                                   const std::string& kind,
                                   const std::string& context,
                                   std::string* outDetail) {
    std::unordered_set<std::string> visited;
    visited.reserve(lhs.items.size() + rhs.items.size());

    for (const auto& [key, lhsValue] : lhs.items) {
        visited.insert(key);
        const auto rhsIt = rhs.lookup.find(key);
        if (rhsIt == rhs.lookup.end()) {
            *outDetail = diff_message(kind, context, key, lhsValue, "<missing>");
            return false;
        }
        if (lhsValue != rhsIt->second) {
            *outDetail = diff_message(kind, context, key, lhsValue, rhsIt->second);
            return false;
        }
    }
    for (const auto& [key, rhsValue] : rhs.items) {
        if (visited.find(key) != visited.end()) {
            continue;
        }
        *outDetail = diff_message(kind, context, key, "<missing>", rhsValue);
        return false;
    }
    return true;
}

static bool compare_path_signature_files(const std::string& lhsPath,
                                         const std::string& rhsPath,
                                         std::string* outDetail) {
    std::string lhsText;
    std::string rhsText;
    std::string error;
    if (!read_text_file(lhsPath, &lhsText, &error) ||
        !read_text_file(rhsPath, &rhsText, &error)) {
        return false;
    }

    ParsedPathSignature lhs;
    ParsedPathSignature rhs;
    if (!parse_path_signature(lhsText, &lhs, &error) ||
        !parse_path_signature(rhsText, &rhs, &error)) {
        return false;
    }

    if (!compare_ordered_fields(lhs.header, rhs.header, "path signature header", "header", outDetail)) {
        return false;
    }
    if (lhs.entries.size() != rhs.entries.size()) {
        std::ostringstream oss;
        oss << "[compare] different path signature entry count"
            << " lhs=" << lhs.entries.size()
            << " rhs=" << rhs.entries.size();
        *outDetail = oss.str();
        return false;
    }
    for (size_t i = 0; i < lhs.entries.size(); ++i) {
        const std::string context = pathsig_context(lhs.entries[i]);
        if (!compare_ordered_fields(lhs.entries[i], rhs.entries[i], "path signature", context, outDetail)) {
            return false;
        }
    }

    *outDetail = "[compare] parsed path signatures are identical";
    return true;
}

static bool compare_bytes_with_context(const std::vector<uint8_t>& lhs,
                                       const std::vector<uint8_t>& rhs,
                                       const std::string& kind,
                                       const std::string& context,
                                       const std::string& field,
                                       std::string* outDetail) {
    if (lhs.size() != rhs.size()) {
        *outDetail = diff_message(kind,
                                  context,
                                  field + ".size",
                                  std::to_string(lhs.size()),
                                  std::to_string(rhs.size()));
        return false;
    }
    for (size_t i = 0; i < lhs.size(); ++i) {
        if (lhs[i] != rhs[i]) {
            std::ostringstream oss;
            oss << "[compare] different " << kind << " at " << context
                << " field=" << field
                << " byteOffset=" << i
                << " lhs=" << static_cast<uint32_t>(lhs[i])
                << " rhs=" << static_cast<uint32_t>(rhs[i]);
            *outDetail = oss.str();
            return false;
        }
    }
    return true;
}

static bool compare_draw_command(const TessDrawCommand& lhs,
                                 const TessDrawCommand& rhs,
                                 const std::string& context,
                                 size_t commandIndex,
                                 std::string* outDetail) {
    const std::string prefix = "passes.drawCommands[" + std::to_string(commandIndex) + "]";
    auto diff = [&](const std::string& field, const std::string& lv, const std::string& rv) {
        *outDetail = diff_message("plan dump", context, prefix + "." + field, lv, rv);
        return false;
    };

    if (lhs.kind != rhs.kind) return diff("kind", format_enum(static_cast<uint32_t>(lhs.kind)), format_enum(static_cast<uint32_t>(rhs.kind)));
    if (lhs.elementCount != rhs.elementCount) return diff("elementCount", format_u32(lhs.elementCount), format_u32(rhs.elementCount));
    if (lhs.baseIndex != rhs.baseIndex) return diff("baseIndex", format_u32(lhs.baseIndex), format_u32(rhs.baseIndex));
    if (lhs.instanceCount != rhs.instanceCount) return diff("instanceCount", format_u32(lhs.instanceCount), format_u32(rhs.instanceCount));
    if (lhs.baseInstance != rhs.baseInstance) return diff("baseInstance", format_u32(lhs.baseInstance), format_u32(rhs.baseInstance));
    if (lhs.baseVertex != rhs.baseVertex) return diff("baseVertex", format_u32(lhs.baseVertex), format_u32(rhs.baseVertex));
    if (lhs.boundIndexBufferBytes != rhs.boundIndexBufferBytes) return diff("boundIndexBufferBytes", format_u32(lhs.boundIndexBufferBytes), format_u32(rhs.boundIndexBufferBytes));
    if (lhs.boundInstanceBufferBytes != rhs.boundInstanceBufferBytes) return diff("boundInstanceBufferBytes", format_u32(lhs.boundInstanceBufferBytes), format_u32(rhs.boundInstanceBufferBytes));
    if (lhs.boundVertexBufferBytes != rhs.boundVertexBufferBytes) return diff("boundVertexBufferBytes", format_u32(lhs.boundVertexBufferBytes), format_u32(rhs.boundVertexBufferBytes));
    return true;
}

static bool compare_program_info(const TessProgramInfo& lhs,
                                 const TessProgramInfo& rhs,
                                 const std::string& context,
                                 size_t passIndex,
                                 std::string* outDetail) {
    const std::string prefix = "passes[" + std::to_string(passIndex) + "].programInfo";
    auto diff = [&](const std::string& field, const std::string& lv, const std::string& rv) {
        *outDetail = diff_message("plan dump", context, prefix + "." + field, lv, rv);
        return false;
    };

    if (lhs.kind != rhs.kind) return diff("kind", format_enum(static_cast<uint32_t>(lhs.kind)), format_enum(static_cast<uint32_t>(rhs.kind)));
    if (lhs.primitiveType != rhs.primitiveType) return diff("primitiveType", format_enum(static_cast<uint32_t>(lhs.primitiveType)), format_enum(static_cast<uint32_t>(rhs.primitiveType)));
    if (lhs.numSamples != rhs.numSamples) return diff("numSamples", format_u32(lhs.numSamples), format_u32(rhs.numSamples));
    if (lhs.patchAttribMask != rhs.patchAttribMask) return diff("patchAttribMask", format_u32(lhs.patchAttribMask), format_u32(rhs.patchAttribMask));
    if (lhs.usesVertexID != rhs.usesVertexID) return diff("usesVertexID", format_bool(lhs.usesVertexID), format_bool(rhs.usesVertexID));
    if (lhs.hasStencilClip != rhs.hasStencilClip) return diff("hasStencilClip", format_bool(lhs.hasStencilClip), format_bool(rhs.hasStencilClip));
    if (lhs.wireframe != rhs.wireframe) return diff("wireframe", format_bool(lhs.wireframe), format_bool(rhs.wireframe));
    if (lhs.stencilOnly != rhs.stencilOnly) return diff("stencilOnly", format_bool(lhs.stencilOnly), format_bool(rhs.stencilOnly));

    if (lhs.layout.kind != rhs.layout.kind) return diff("layout.kind", format_enum(static_cast<uint32_t>(lhs.layout.kind)), format_enum(static_cast<uint32_t>(rhs.layout.kind)));
    if (lhs.layout.vertexStrideBytes != rhs.layout.vertexStrideBytes) return diff("layout.vertexStrideBytes", format_u32(lhs.layout.vertexStrideBytes), format_u32(rhs.layout.vertexStrideBytes));
    if (lhs.layout.instanceStrideBytes != rhs.layout.instanceStrideBytes) return diff("layout.instanceStrideBytes", format_u32(lhs.layout.instanceStrideBytes), format_u32(rhs.layout.instanceStrideBytes));
    if (lhs.layout.vertexAttributeCount != rhs.layout.vertexAttributeCount) return diff("layout.vertexAttributeCount", format_u32(lhs.layout.vertexAttributeCount), format_u32(rhs.layout.vertexAttributeCount));
    if (lhs.layout.instanceAttributeCount != rhs.layout.instanceAttributeCount) return diff("layout.instanceAttributeCount", format_u32(lhs.layout.instanceAttributeCount), format_u32(rhs.layout.instanceAttributeCount));
    if (lhs.layout.hasVertexAttributes != rhs.layout.hasVertexAttributes) return diff("layout.hasVertexAttributes", format_bool(lhs.layout.hasVertexAttributes), format_bool(rhs.layout.hasVertexAttributes));
    if (lhs.layout.hasInstanceAttributes != rhs.layout.hasInstanceAttributes) return diff("layout.hasInstanceAttributes", format_bool(lhs.layout.hasInstanceAttributes), format_bool(rhs.layout.hasInstanceAttributes));
    if (lhs.layout.usesVertexID != rhs.layout.usesVertexID) return diff("layout.usesVertexID", format_bool(lhs.layout.usesVertexID), format_bool(rhs.layout.usesVertexID));

    const auto& ls = lhs.stencilSettings;
    const auto& rs = rhs.stencilSettings;
    if (ls.kind != rs.kind) return diff("stencilSettings.kind", format_enum(static_cast<uint32_t>(ls.kind)), format_enum(static_cast<uint32_t>(rs.kind)));
    if (ls.usesStencil != rs.usesStencil) return diff("stencilSettings.usesStencil", format_bool(ls.usesStencil), format_bool(rs.usesStencil));
    if (ls.testsStencil != rs.testsStencil) return diff("stencilSettings.testsStencil", format_bool(ls.testsStencil), format_bool(rs.testsStencil));
    if (ls.writesStencil != rs.writesStencil) return diff("stencilSettings.writesStencil", format_bool(ls.writesStencil), format_bool(rs.writesStencil));
    if (ls.resetsStencil != rs.resetsStencil) return diff("stencilSettings.resetsStencil", format_bool(ls.resetsStencil), format_bool(rs.resetsStencil));
    if (ls.usesClipBit != rs.usesClipBit) return diff("stencilSettings.usesClipBit", format_bool(ls.usesClipBit), format_bool(rs.usesClipBit));
    if (ls.twoSided != rs.twoSided) return diff("stencilSettings.twoSided", format_bool(ls.twoSided), format_bool(rs.twoSided));

    auto compare_face = [&](const char* faceName,
                            const decltype(ls.front)& lf,
                            const decltype(rs.front)& rf) -> bool {
        const std::string facePrefix = std::string("stencilSettings.") + faceName;
        if (lf.ref != rf.ref) return diff(facePrefix + ".ref", format_u32(lf.ref), format_u32(rf.ref));
        if (lf.test != rf.test) return diff(facePrefix + ".test", format_enum(static_cast<uint32_t>(lf.test)), format_enum(static_cast<uint32_t>(rf.test)));
        if (lf.testMask != rf.testMask) return diff(facePrefix + ".testMask", format_u32(lf.testMask), format_u32(rf.testMask));
        if (lf.passOp != rf.passOp) return diff(facePrefix + ".passOp", format_enum(static_cast<uint32_t>(lf.passOp)), format_enum(static_cast<uint32_t>(rf.passOp)));
        if (lf.failOp != rf.failOp) return diff(facePrefix + ".failOp", format_enum(static_cast<uint32_t>(lf.failOp)), format_enum(static_cast<uint32_t>(rf.failOp)));
        if (lf.writeMask != rf.writeMask) return diff(facePrefix + ".writeMask", format_u32(lf.writeMask), format_u32(rf.writeMask));
        return true;
    };
    if (!compare_face("front", ls.front, rs.front) || !compare_face("back", ls.back, rs.back)) {
        return false;
    }

    if (lhs.stroke.enabled != rhs.stroke.enabled) return diff("stroke.enabled", format_bool(lhs.stroke.enabled), format_bool(rhs.stroke.enabled));
    if (lhs.stroke.hasDynamicStroke != rhs.stroke.hasDynamicStroke) return diff("stroke.hasDynamicStroke", format_bool(lhs.stroke.hasDynamicStroke), format_bool(rhs.stroke.hasDynamicStroke));
    if (lhs.stroke.hairline != rhs.stroke.hairline) return diff("stroke.hairline", format_bool(lhs.stroke.hairline), format_bool(rhs.stroke.hairline));
    if (lhs.stroke.numRadialSegmentsPerRadian != rhs.stroke.numRadialSegmentsPerRadian) return diff("stroke.numRadialSegmentsPerRadian", hex_f32(lhs.stroke.numRadialSegmentsPerRadian), hex_f32(rhs.stroke.numRadialSegmentsPerRadian));
    if (lhs.stroke.joinType != rhs.stroke.joinType) return diff("stroke.joinType", hex_f32(lhs.stroke.joinType), hex_f32(rhs.stroke.joinType));
    if (lhs.stroke.strokeRadius != rhs.stroke.strokeRadius) return diff("stroke.strokeRadius", hex_f32(lhs.stroke.strokeRadius), hex_f32(rhs.stroke.strokeRadius));

    return true;
}

static bool compare_patch_buffer(const PatchBufferData& lhs,
                                 const PatchBufferData& rhs,
                                 const std::string& context,
                                 size_t passIndex,
                                 std::string* outDetail) {
    const std::string prefix = "passes[" + std::to_string(passIndex) + "].patchBuffer";
    auto diff = [&](const std::string& field, const std::string& lv, const std::string& rv) {
        *outDetail = diff_message("plan dump", context, prefix + "." + field, lv, rv);
        return false;
    };

    if (lhs.patchStrideBytes != rhs.patchStrideBytes) return diff("patchStrideBytes", format_u32(lhs.patchStrideBytes), format_u32(rhs.patchStrideBytes));
    if (lhs.patchCount != rhs.patchCount) return diff("patchCount", format_u32(lhs.patchCount), format_u32(rhs.patchCount));
    if (lhs.attribMask != rhs.attribMask) return diff("attribMask", format_u32(lhs.attribMask), format_u32(rhs.attribMask));
    if (lhs.preallocPatchCount != rhs.preallocPatchCount) return diff("preallocPatchCount", format_u32(lhs.preallocPatchCount), format_u32(rhs.preallocPatchCount));
    if (lhs.requiredResolveLevel != rhs.requiredResolveLevel) return diff("requiredResolveLevel", format_i32(lhs.requiredResolveLevel), format_i32(rhs.requiredResolveLevel));
    if (lhs.maxFixedCountVertexCount != rhs.maxFixedCountVertexCount) return diff("maxFixedCountVertexCount", format_i32(lhs.maxFixedCountVertexCount), format_i32(rhs.maxFixedCountVertexCount));
    if (lhs.fixedVertexStrideBytes != rhs.fixedVertexStrideBytes) return diff("fixedVertexStrideBytes", format_u32(lhs.fixedVertexStrideBytes), format_u32(rhs.fixedVertexStrideBytes));
    if (lhs.fixedVertexCount != rhs.fixedVertexCount) return diff("fixedVertexCount", format_u32(lhs.fixedVertexCount), format_u32(rhs.fixedVertexCount));
    if (lhs.fixedIndexCount != rhs.fixedIndexCount) return diff("fixedIndexCount", format_u32(lhs.fixedIndexCount), format_u32(rhs.fixedIndexCount));

    if (lhs.chunks.size() != rhs.chunks.size()) return diff("chunks.size", std::to_string(lhs.chunks.size()), std::to_string(rhs.chunks.size()));
    for (size_t i = 0; i < lhs.chunks.size(); ++i) {
        const auto& lc = lhs.chunks[i];
        const auto& rc = rhs.chunks[i];
        const std::string chunkPrefix = "chunks[" + std::to_string(i) + "]";
        if (lc.basePatch != rc.basePatch) return diff(chunkPrefix + ".basePatch", format_u32(lc.basePatch), format_u32(rc.basePatch));
        if (lc.patchCount != rc.patchCount) return diff(chunkPrefix + ".patchCount", format_u32(lc.patchCount), format_u32(rc.patchCount));
        if (lc.byteOffset != rc.byteOffset) return diff(chunkPrefix + ".byteOffset", format_u32(lc.byteOffset), format_u32(rc.byteOffset));
        if (lc.byteSize != rc.byteSize) return diff(chunkPrefix + ".byteSize", format_u32(lc.byteSize), format_u32(rc.byteSize));
    }

    if (!compare_bytes_with_context(lhs.data, rhs.data, "plan dump", context, prefix + ".data", outDetail) ||
        !compare_bytes_with_context(lhs.fixedVertexBufferTemplate, rhs.fixedVertexBufferTemplate, "plan dump", context, prefix + ".fixedVertexBufferTemplate", outDetail) ||
        !compare_bytes_with_context(lhs.fixedIndexBufferTemplate, rhs.fixedIndexBufferTemplate, "plan dump", context, prefix + ".fixedIndexBufferTemplate", outDetail)) {
        return false;
    }

    return true;
}

static bool compare_pass_plan(const TessPassPlan& lhs,
                              const TessPassPlan& rhs,
                              const std::string& context,
                              size_t passIndex,
                              std::string* outDetail) {
    const std::string prefix = "passes[" + std::to_string(passIndex) + "]";
    auto diff = [&](const std::string& field, const std::string& lv, const std::string& rv) {
        *outDetail = diff_message("plan dump", context, prefix + "." + field, lv, rv);
        return false;
    };

    if (lhs.kind != rhs.kind) return diff("kind", format_enum(static_cast<uint32_t>(lhs.kind)), format_enum(static_cast<uint32_t>(rhs.kind)));
    if (lhs.debugName != rhs.debugName) return diff("debugName", lhs.debugName, rhs.debugName);
    if (format_mat3(lhs.shaderMatrix) != format_mat3(rhs.shaderMatrix)) return diff("shaderMatrix", format_mat3(lhs.shaderMatrix), format_mat3(rhs.shaderMatrix));
    if (!compare_program_info(lhs.programInfo, rhs.programInfo, context, passIndex, outDetail)) {
        return false;
    }
    if (!compare_patch_buffer(lhs.patchBuffer, rhs.patchBuffer, context, passIndex, outDetail)) {
        return false;
    }

    if (lhs.triangleMesh.vertices.size() != rhs.triangleMesh.vertices.size()) {
        return diff("triangleMesh.vertices.size",
                    std::to_string(lhs.triangleMesh.vertices.size()),
                    std::to_string(rhs.triangleMesh.vertices.size()));
    }
    for (size_t i = 0; i < lhs.triangleMesh.vertices.size(); ++i) {
        if (lhs.triangleMesh.vertices[i].x != rhs.triangleMesh.vertices[i].x ||
            lhs.triangleMesh.vertices[i].y != rhs.triangleMesh.vertices[i].y) {
            return diff("triangleMesh.vertices[" + std::to_string(i) + "]",
                        format_vec2(lhs.triangleMesh.vertices[i]),
                        format_vec2(rhs.triangleMesh.vertices[i]));
        }
    }
    if (lhs.triangleMesh.indices != rhs.triangleMesh.indices) {
        size_t diffIndex = 0;
        while (diffIndex < lhs.triangleMesh.indices.size() &&
               diffIndex < rhs.triangleMesh.indices.size() &&
               lhs.triangleMesh.indices[diffIndex] == rhs.triangleMesh.indices[diffIndex]) {
            ++diffIndex;
        }
        return diff("triangleMesh.indices[" + std::to_string(diffIndex) + "]",
                    diffIndex < lhs.triangleMesh.indices.size() ? format_u32(lhs.triangleMesh.indices[diffIndex]) : "<missing>",
                    diffIndex < rhs.triangleMesh.indices.size() ? format_u32(rhs.triangleMesh.indices[diffIndex]) : "<missing>");
    }

    if (lhs.instanceBuffer.strideBytes != rhs.instanceBuffer.strideBytes) return diff("instanceBuffer.strideBytes", format_u32(lhs.instanceBuffer.strideBytes), format_u32(rhs.instanceBuffer.strideBytes));
    if (lhs.instanceBuffer.instanceCount != rhs.instanceBuffer.instanceCount) return diff("instanceBuffer.instanceCount", format_u32(lhs.instanceBuffer.instanceCount), format_u32(rhs.instanceBuffer.instanceCount));
    if (!compare_bytes_with_context(lhs.instanceBuffer.data, rhs.instanceBuffer.data, "plan dump", context, prefix + ".instanceBuffer.data", outDetail)) {
        return false;
    }

    if (lhs.drawCommands.size() != rhs.drawCommands.size()) return diff("drawCommands.size", std::to_string(lhs.drawCommands.size()), std::to_string(rhs.drawCommands.size()));
    for (size_t i = 0; i < lhs.drawCommands.size(); ++i) {
        if (!compare_draw_command(lhs.drawCommands[i], rhs.drawCommands[i], context, i, outDetail)) {
            return false;
        }
    }
    return true;
}

static bool compare_input_path_info(const TessInputPathInfo& lhs,
                                    const TessInputPathInfo& rhs,
                                    const std::string& context,
                                    std::string* outDetail) {
    auto diff = [&](const std::string& field, const std::string& lv, const std::string& rv) {
        *outDetail = diff_message("plan dump", context, "inputPath." + field, lv, rv);
        return false;
    };

    if (lhs.fillType != rhs.fillType) return diff("fillType", format_u32(lhs.fillType), format_u32(rhs.fillType));
    if (lhs.inverseFill != rhs.inverseFill) return diff("inverseFill", format_bool(lhs.inverseFill), format_bool(rhs.inverseFill));
    if (lhs.isFinite != rhs.isFinite) return diff("isFinite", format_bool(lhs.isFinite), format_bool(rhs.isFinite));
    if (lhs.isVolatile != rhs.isVolatile) return diff("isVolatile", format_bool(lhs.isVolatile), format_bool(rhs.isVolatile));
    if (lhs.isLastContourClosed != rhs.isLastContourClosed) return diff("isLastContourClosed", format_bool(lhs.isLastContourClosed), format_bool(rhs.isLastContourClosed));
    if (lhs.isLine != rhs.isLine) return diff("isLine", format_bool(lhs.isLine), format_bool(rhs.isLine));
    if (lhs.isRect != rhs.isRect) return diff("isRect", format_bool(lhs.isRect), format_bool(rhs.isRect));
    if (lhs.rectClosed != rhs.rectClosed) return diff("rectClosed", format_bool(lhs.rectClosed), format_bool(rhs.rectClosed));
    if (lhs.rectDirection != rhs.rectDirection) return diff("rectDirection", format_u32(lhs.rectDirection), format_u32(rhs.rectDirection));
    if (lhs.isOval != rhs.isOval) return diff("isOval", format_bool(lhs.isOval), format_bool(rhs.isOval));
    if (lhs.isRRect != rhs.isRRect) return diff("isRRect", format_bool(lhs.isRRect), format_bool(rhs.isRRect));
    if (lhs.rrectType != rhs.rrectType) return diff("rrectType", format_u32(lhs.rrectType), format_u32(rhs.rrectType));
    if (lhs.segmentMask != rhs.segmentMask) return diff("segmentMask", format_u32(lhs.segmentMask), format_u32(rhs.segmentMask));
    if (lhs.verbCount != rhs.verbCount) return diff("verbCount", format_u32(lhs.verbCount), format_u32(rhs.verbCount));
    if (lhs.pointCount != rhs.pointCount) return diff("pointCount", format_u32(lhs.pointCount), format_u32(rhs.pointCount));
    if (lhs.conicWeightCount != rhs.conicWeightCount) return diff("conicWeightCount", format_u32(lhs.conicWeightCount), format_u32(rhs.conicWeightCount));
    if (format_rectf(lhs.bounds) != format_rectf(rhs.bounds)) return diff("bounds", format_rectf(lhs.bounds), format_rectf(rhs.bounds));
    if (format_rectf(lhs.tightBounds) != format_rectf(rhs.tightBounds)) return diff("tightBounds", format_rectf(lhs.tightBounds), format_rectf(rhs.tightBounds));
    if (format_rectf(lhs.rectBounds) != format_rectf(rhs.rectBounds)) return diff("rectBounds", format_rectf(lhs.rectBounds), format_rectf(rhs.rectBounds));
    if (format_rectf(lhs.ovalBounds) != format_rectf(rhs.ovalBounds)) return diff("ovalBounds", format_rectf(lhs.ovalBounds), format_rectf(rhs.ovalBounds));
    if (format_rectf(lhs.rrectBounds) != format_rectf(rhs.rrectBounds)) return diff("rrectBounds", format_rectf(lhs.rrectBounds), format_rectf(rhs.rrectBounds));
    for (int i = 0; i < 2; ++i) {
        if (format_vec2(lhs.linePoints[i]) != format_vec2(rhs.linePoints[i])) {
            return diff("linePoints[" + std::to_string(i) + "]", format_vec2(lhs.linePoints[i]), format_vec2(rhs.linePoints[i]));
        }
    }
    for (int i = 0; i < 4; ++i) {
        if (format_vec2(lhs.rrectRadii[i]) != format_vec2(rhs.rrectRadii[i])) {
            return diff("rrectRadii[" + std::to_string(i) + "]", format_vec2(lhs.rrectRadii[i]), format_vec2(rhs.rrectRadii[i]));
        }
    }
    return true;
}

static bool compare_node_style_info(const TessNodeStyleInfo& lhs,
                                    const TessNodeStyleInfo& rhs,
                                    const std::string& context,
                                    std::string* outDetail) {
    auto diff = [&](const std::string& field, const std::string& lv, const std::string& rv) {
        *outDetail = diff_message("plan dump", context, "nodeStyle." + field, lv, rv);
        return false;
    };

    if (lhs.fillRule != rhs.fillRule) return diff("fillRule", format_enum(static_cast<uint32_t>(lhs.fillRule)), format_enum(static_cast<uint32_t>(rhs.fillRule)));
    if (lhs.strokeWidth != rhs.strokeWidth) return diff("strokeWidth", hex_f32(lhs.strokeWidth), hex_f32(rhs.strokeWidth));
    if (lhs.strokeMiterLimit != rhs.strokeMiterLimit) return diff("strokeMiterLimit", hex_f32(lhs.strokeMiterLimit), hex_f32(rhs.strokeMiterLimit));
    if (lhs.strokeCap != rhs.strokeCap) return diff("strokeCap", format_enum(static_cast<uint32_t>(lhs.strokeCap)), format_enum(static_cast<uint32_t>(rhs.strokeCap)));
    if (lhs.strokeJoin != rhs.strokeJoin) return diff("strokeJoin", format_enum(static_cast<uint32_t>(lhs.strokeJoin)), format_enum(static_cast<uint32_t>(rhs.strokeJoin)));
    if (lhs.dashOffset != rhs.dashOffset) return diff("dashOffset", hex_f32(lhs.dashOffset), hex_f32(rhs.dashOffset));
    if (lhs.dashArray.size() != rhs.dashArray.size()) return diff("dashArray.size", std::to_string(lhs.dashArray.size()), std::to_string(rhs.dashArray.size()));
    for (size_t i = 0; i < lhs.dashArray.size(); ++i) {
        if (lhs.dashArray[i] != rhs.dashArray[i]) {
            return diff("dashArray[" + std::to_string(i) + "]", hex_f32(lhs.dashArray[i]), hex_f32(rhs.dashArray[i]));
        }
    }
    return true;
}

static bool compare_node_paint_info(const TessNodePaintInfo& lhs,
                                    const TessNodePaintInfo& rhs,
                                    const std::string& context,
                                    std::string* outDetail) {
    auto diff = [&](const std::string& field, const std::string& lv, const std::string& rv) {
        *outDetail = diff_message("plan dump", context, "nodePaint." + field, lv, rv);
        return false;
    };

    if (format_mat3(lhs.nodeTransform) != format_mat3(rhs.nodeTransform)) return diff("nodeTransform", format_mat3(lhs.nodeTransform), format_mat3(rhs.nodeTransform));
    for (int i = 0; i < 4; ++i) {
        if (lhs.currentColor[i] != rhs.currentColor[i]) return diff("currentColor[" + std::to_string(i) + "]", hex_f32(lhs.currentColor[i]), hex_f32(rhs.currentColor[i]));
        if (lhs.resolvedColor[i] != rhs.resolvedColor[i]) return diff("resolvedColor[" + std::to_string(i) + "]", hex_f32(lhs.resolvedColor[i]), hex_f32(rhs.resolvedColor[i]));
    }
    if (lhs.opacity != rhs.opacity) return diff("opacity", hex_f32(lhs.opacity), hex_f32(rhs.opacity));
    if (lhs.fillOpacity != rhs.fillOpacity) return diff("fillOpacity", hex_f32(lhs.fillOpacity), hex_f32(rhs.fillOpacity));
    if (lhs.strokeOpacity != rhs.strokeOpacity) return diff("strokeOpacity", hex_f32(lhs.strokeOpacity), hex_f32(rhs.strokeOpacity));
    return true;
}

static bool compare_plan_dump_files(const std::string& lhsPath,
                                    const std::string& rhsPath,
                                    std::string* outDetail) {
    std::vector<TessCapturePlan> lhsPlans;
    std::vector<TessCapturePlan> rhsPlans;
    std::string error;
    if (!skia_port::ReadPlanDumpFile(lhsPath, &lhsPlans, &error) ||
        !skia_port::ReadPlanDumpFile(rhsPath, &rhsPlans, &error)) {
        return false;
    }

    if (lhsPlans.size() != rhsPlans.size()) {
        std::ostringstream oss;
        oss << "[compare] different plan dump shape count"
            << " lhs=" << lhsPlans.size()
            << " rhs=" << rhsPlans.size();
        *outDetail = oss.str();
        return false;
    }

    for (size_t i = 0; i < lhsPlans.size(); ++i) {
        const TessCapturePlan& lhs = lhsPlans[i];
        const TessCapturePlan& rhs = rhsPlans[i];
        const std::string context = plan_context(i, lhs);
        auto diff = [&](const std::string& field, const std::string& lv, const std::string& rv) {
            *outDetail = diff_message("plan dump", context, field, lv, rv);
            return false;
        };

        if (lhs.opKind != rhs.opKind) return diff("opKind", format_enum(static_cast<uint32_t>(lhs.opKind)), format_enum(static_cast<uint32_t>(rhs.opKind)));
        if (lhs.usedOriginalSkiaCore != rhs.usedOriginalSkiaCore) return diff("usedOriginalSkiaCore", format_bool(lhs.usedOriginalSkiaCore), format_bool(rhs.usedOriginalSkiaCore));
        if (lhs.complete != rhs.complete) return diff("complete", format_bool(lhs.complete), format_bool(rhs.complete));
        if (lhs.node.nodeTag != rhs.node.nodeTag) return diff("node.nodeTag", lhs.node.nodeTag, rhs.node.nodeTag);
        if (lhs.node.nodeId != rhs.node.nodeId) return diff("node.nodeId", lhs.node.nodeId, rhs.node.nodeId);
        if (lhs.node.nodeIndex != rhs.node.nodeIndex) return diff("node.nodeIndex", format_u32(lhs.node.nodeIndex), format_u32(rhs.node.nodeIndex));
        if (lhs.node.contourIndex != rhs.node.contourIndex) return diff("node.contourIndex", format_u32(lhs.node.contourIndex), format_u32(rhs.node.contourIndex));

        for (int c = 0; c < 4; ++c) {
            if (lhs.color[c] != rhs.color[c]) {
                return diff("color[" + std::to_string(c) + "]", hex_f32(lhs.color[c]), hex_f32(rhs.color[c]));
            }
        }
        if (!compare_input_path_info(lhs.inputPath, rhs.inputPath, context, outDetail) ||
            !compare_node_style_info(lhs.nodeStyle, rhs.nodeStyle, context, outDetail) ||
            !compare_node_paint_info(lhs.nodePaint, rhs.nodePaint, context, outDetail)) {
            return false;
        }

        if (lhs.passes.size() != rhs.passes.size()) {
            return diff("passes.size", std::to_string(lhs.passes.size()), std::to_string(rhs.passes.size()));
        }
        for (size_t passIndex = 0; passIndex < lhs.passes.size(); ++passIndex) {
            if (!compare_pass_plan(lhs.passes[passIndex], rhs.passes[passIndex], context, passIndex, outDetail)) {
                return false;
            }
        }
    }

    *outDetail = "[compare] parsed plan dumps are identical";
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        print_usage();
        return 1;
    }

    const std::string lhsPath = argv[1] ? argv[1] : "";
    const std::string rhsPath = argv[2] ? argv[2] : "";
    if (lhsPath.empty() || rhsPath.empty()) {
        print_usage();
        return 1;
    }

    bool equal = false;
    uint64_t firstDiffOffset = 0;
    uint64_t lhsSize = 0;
    uint64_t rhsSize = 0;
    std::string error;
    if (!skia_port::CompareBinaryFiles(lhsPath,
                                       rhsPath,
                                       &equal,
                                       &firstDiffOffset,
                                       &lhsSize,
                                       &rhsSize,
                                       &error)) {
        std::cerr << "[compare][error] " << error << std::endl;
        return 1;
    }

    if (equal) {
        std::cout << "[compare] identical bytes, size=" << lhsSize << std::endl;
        return 0;
    }

    std::string semanticDetail;
    if (!compare_plan_dump_files(lhsPath, rhsPath, &semanticDetail)) {
        if (!semanticDetail.empty()) {
            std::cout << semanticDetail << std::endl;
            return 2;
        }
    } else {
        std::cout << semanticDetail << std::endl;
        return 0;
    }

    semanticDetail.clear();
    if (!compare_path_signature_files(lhsPath, rhsPath, &semanticDetail)) {
        if (!semanticDetail.empty()) {
            std::cout << semanticDetail << std::endl;
            return 2;
        }
    } else {
        std::cout << semanticDetail << std::endl;
        return 0;
    }

    std::cout << "[compare] different bytes"
              << " firstDiffOffset=" << firstDiffOffset
              << " lhsSize=" << lhsSize
              << " rhsSize=" << rhsSize
              << std::endl;
    return 2;
}
