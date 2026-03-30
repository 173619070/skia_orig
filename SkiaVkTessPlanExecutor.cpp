#include "SkiaVkTessPlanExecutor.h"
#include <ported_skia/src/gpu/tessellate/Tessellation.h>

#include <algorithm>
#include <stdexcept>
#include <cstring>
#include <iostream>

namespace skia_port {

enum class TessExecutorShaderRoute {
    kUnknown,
    kBoundingBox,
    kHull,
    kStroke,
    kSimpleTriangles,
    kMiddleOutTriangles,
    kPatches,
};

static const char* to_string(TessLayoutKind kind) {
    switch (kind) {
        case TessLayoutKind::kMiddleOut: return "MiddleOut";
        case TessLayoutKind::kBoundingBox: return "BoundingBox";
        case TessLayoutKind::kHull: return "Hull";
        case TessLayoutKind::kStroke: return "Stroke";
        case TessLayoutKind::kUnknown:
        default:
            return "Unknown";
    }
}

static const char* to_string(TessPrimitiveType type) {
    switch (type) {
        case TessPrimitiveType::kTriangles: return "Triangles";
        case TessPrimitiveType::kTriangleStrip: return "TriangleStrip";
        case TessPrimitiveType::kPatches: return "Patches";
        case TessPrimitiveType::kUnknown:
        default:
            return "Unknown";
    }
}

static const char* to_string(TessExecutorShaderRoute route) {
    switch (route) {
        case TessExecutorShaderRoute::kBoundingBox: return "BoundingBox";
        case TessExecutorShaderRoute::kHull: return "Hull";
        case TessExecutorShaderRoute::kStroke: return "Stroke";
        case TessExecutorShaderRoute::kSimpleTriangles: return "SimpleTriangles";
        case TessExecutorShaderRoute::kMiddleOutTriangles: return "MiddleOutTriangles";
        case TessExecutorShaderRoute::kPatches: return "Patches";
        case TessExecutorShaderRoute::kUnknown:
        default:
            return "Unknown";
    }
}

static std::string describe_program(const TessProgramInfo& info,
                                    TessExecutorShaderRoute route) {
    std::string desc = "route=";
    desc += to_string(route);
    desc += " primitive=";
    desc += to_string(info.primitiveType);
    desc += " layout=";
    desc += to_string(info.layout.kind);
    desc += " usesVertexID=";
    desc += info.usesVertexID ? "1" : "0";
    desc += " stencilOnly=";
    desc += info.stencilOnly ? "1" : "0";
    desc += " usesStencil=";
    desc += info.stencilSettings.usesStencil ? "1" : "0";
    desc += " vertexStride=";
    desc += std::to_string(info.layout.vertexStrideBytes);
    desc += " instanceStride=";
    desc += std::to_string(info.layout.instanceStrideBytes);
    desc += " patchAttribMask=";
    desc += std::to_string(info.patchAttribMask);
    return desc;
}

static void FillShaderMatrix(const Mat3& m, float row0[4], float row1[4]) {
    row0[0] = m.v[0];
    row0[1] = m.v[1];
    row0[2] = m.v[2];
    row0[3] = 0.0f;
    row1[0] = m.v[3];
    row1[1] = m.v[4];
    row1[2] = m.v[5];
    row1[3] = 0.0f;
}

static bool binds_instance_at_slot_one_only(const TessProgramInfo& info) {
    return info.usesVertexID &&
           (info.layout.kind == TessLayoutKind::kBoundingBox ||
            info.layout.kind == TessLayoutKind::kHull ||
            info.layout.kind == TessLayoutKind::kStroke) &&
           info.layout.instanceStrideBytes > 0;
}

static TessExecutorShaderRoute executor_shader_route(const TessProgramInfo& info) {
    if (info.layout.kind == TessLayoutKind::kBoundingBox) {
        return TessExecutorShaderRoute::kBoundingBox;
    }
    if (info.layout.kind == TessLayoutKind::kHull) {
        return TessExecutorShaderRoute::kHull;
    }
    if (info.layout.kind == TessLayoutKind::kStroke) {
        return TessExecutorShaderRoute::kStroke;
    }
    if (info.layout.kind == TessLayoutKind::kMiddleOut &&
        info.primitiveType == TessPrimitiveType::kTriangles) {
        return TessExecutorShaderRoute::kMiddleOutTriangles;
    }
    if (info.primitiveType == TessPrimitiveType::kTriangles) {
        return TessExecutorShaderRoute::kSimpleTriangles;
    }
    if (info.primitiveType == TessPrimitiveType::kPatches) {
        return TessExecutorShaderRoute::kPatches;
    }
    return TessExecutorShaderRoute::kUnknown;
}

SkiaVkTessPlanExecutor::SkiaVkTessPlanExecutor() {}
SkiaVkTessPlanExecutor::~SkiaVkTessPlanExecutor() { cleanup(); }

static VkCompareOp ToVkCompareOp(TessStencilTestKind test) {
    switch (test) {
        case TessStencilTestKind::kAlwaysIfInClip:
        case TessStencilTestKind::kAlways:
            return VK_COMPARE_OP_ALWAYS;
        case TessStencilTestKind::kEqualIfInClip:
        case TessStencilTestKind::kEqual:
            return VK_COMPARE_OP_EQUAL;
        case TessStencilTestKind::kLessIfInClip:
        case TessStencilTestKind::kLess:
            return VK_COMPARE_OP_LESS;
        case TessStencilTestKind::kLEqualIfInClip:
        case TessStencilTestKind::kLEqual:
            return VK_COMPARE_OP_LESS_OR_EQUAL;
        case TessStencilTestKind::kNever:
            return VK_COMPARE_OP_NEVER;
        case TessStencilTestKind::kGreater:
            return VK_COMPARE_OP_GREATER;
        case TessStencilTestKind::kGEqual:
            return VK_COMPARE_OP_GREATER_OR_EQUAL;
        case TessStencilTestKind::kNotEqual:
            return VK_COMPARE_OP_NOT_EQUAL;
        default:
            return VK_COMPARE_OP_ALWAYS;
    }
}

static bool IsClippedStencilTest(TessStencilTestKind test) {
    return test == TessStencilTestKind::kAlwaysIfInClip ||
           test == TessStencilTestKind::kEqualIfInClip ||
           test == TessStencilTestKind::kLessIfInClip ||
           test == TessStencilTestKind::kLEqualIfInClip;
}

static uint16_t ExecutorClipBit(int numStencilBits) {
    return static_cast<uint16_t>(1u << (numStencilBits - 1));
}

static uint16_t ExecutorUserMask(int numStencilBits) {
    return static_cast<uint16_t>(ExecutorClipBit(numStencilBits) - 1u);
}

static uint16_t ConcreteStencilWriteMask(const TessStencilFaceInfo& face,
                                         int numStencilBits) {
    const uint16_t userMask = ExecutorUserMask(numStencilBits);
    const uint16_t clipBit = ExecutorClipBit(numStencilBits);
    const int maxOp = std::max(static_cast<int>(face.passOp), static_cast<int>(face.failOp));

    if (maxOp <= static_cast<int>(TessStencilOpKind::kDecMaybeClamp)) {
        return static_cast<uint16_t>(face.writeMask & userMask);
    }
    if (maxOp <= static_cast<int>(TessStencilOpKind::kInvertClipBit)) {
        return clipBit;
    }
    return static_cast<uint16_t>(clipBit | (face.writeMask & userMask));
}

static uint16_t ConcreteStencilTestMask(const TessStencilFaceInfo& face,
                                        bool hasStencilClip,
                                        int numStencilBits) {
    const uint16_t userMask = ExecutorUserMask(numStencilBits);
    const uint16_t clipBit = ExecutorClipBit(numStencilBits);

    if (!hasStencilClip || !IsClippedStencilTest(face.test)) {
        return static_cast<uint16_t>(face.testMask & userMask);
    }
    if (face.test != TessStencilTestKind::kAlwaysIfInClip) {
        return static_cast<uint16_t>(clipBit | (face.testMask & userMask));
    }
    return clipBit;
}

static TessStencilTestKind ConcreteStencilTest(const TessStencilFaceInfo& face,
                                               bool hasStencilClip) {
    if (hasStencilClip && face.test == TessStencilTestKind::kAlwaysIfInClip) {
        return TessStencilTestKind::kEqual;
    }
    return face.test;
}

static uint16_t ConcreteStencilReference(const TessStencilFaceInfo& face,
                                         uint16_t concreteTestMask,
                                         uint16_t concreteWriteMask,
                                         int numStencilBits) {
    const uint16_t clipBit = ExecutorClipBit(numStencilBits);
    return static_cast<uint16_t>((clipBit | face.ref) & (concreteTestMask | concreteWriteMask));
}

static VkStencilOp ToVkStencilOp(TessStencilOpKind op) {
    switch (op) {
        case TessStencilOpKind::kKeep: return VK_STENCIL_OP_KEEP;
        case TessStencilOpKind::kZero:
        case TessStencilOpKind::kZeroClipBit:
        case TessStencilOpKind::kZeroClipAndUserBits:
            return VK_STENCIL_OP_ZERO;
        case TessStencilOpKind::kReplace:
        case TessStencilOpKind::kSetClipBit:
        case TessStencilOpKind::kSetClipAndReplaceUserBits:
            return VK_STENCIL_OP_REPLACE;
        case TessStencilOpKind::kInvert:
        case TessStencilOpKind::kInvertClipBit:
            return VK_STENCIL_OP_INVERT;
        case TessStencilOpKind::kIncWrap: return VK_STENCIL_OP_INCREMENT_AND_WRAP;
        case TessStencilOpKind::kDecWrap: return VK_STENCIL_OP_DECREMENT_AND_WRAP;
        case TessStencilOpKind::kIncMaybeClamp: return VK_STENCIL_OP_INCREMENT_AND_CLAMP;
        case TessStencilOpKind::kDecMaybeClamp: return VK_STENCIL_OP_DECREMENT_AND_CLAMP;
        default:
            return VK_STENCIL_OP_KEEP;
    }
}

static VkStencilOpState MakeStencilOpStateFromFace(const TessStencilFaceInfo& face,
                                                   bool hasStencilClip,
                                                   int numStencilBits) {
    const uint16_t concreteWriteMask = ConcreteStencilWriteMask(face, numStencilBits);
    const uint16_t concreteTestMask = ConcreteStencilTestMask(face, hasStencilClip,
                                                              numStencilBits);
    const uint16_t concreteRef = ConcreteStencilReference(face,
                                                          concreteTestMask,
                                                          concreteWriteMask,
                                                          numStencilBits);
    const TessStencilTestKind concreteTest = ConcreteStencilTest(face, hasStencilClip);

    VkStencilOpState out{};
    out.failOp = ToVkStencilOp(face.failOp);
    out.passOp = ToVkStencilOp(face.passOp);
    out.depthFailOp = VK_STENCIL_OP_KEEP;
    out.compareOp = ToVkCompareOp(concreteTest);
    out.compareMask = concreteTestMask;
    out.writeMask = concreteWriteMask;
    out.reference = concreteRef;
    return out;
}

static VkStencilOpState MakeStencilOpStateBack(const TessStencilSettingsInfo& stencil,
                                               bool hasStencilClip,
                                               int numStencilBits) {
    return MakeStencilOpStateFromFace(stencil.twoSided ? stencil.back : stencil.front,
                                      hasStencilClip,
                                      numStencilBits);
}

static VkStencilOpState MakeStencilOpStateFront(const TessStencilSettingsInfo& stencil,
                                                bool hasStencilClip,
                                                int numStencilBits) {
    return MakeStencilOpStateFromFace(stencil.front, hasStencilClip, numStencilBits);
}

static bool StencilFaceEq(const TessStencilFaceInfo& a, const TessStencilFaceInfo& b) {
    return a.ref == b.ref &&
           a.test == b.test &&
           a.testMask == b.testMask &&
           a.passOp == b.passOp &&
           a.failOp == b.failOp &&
           a.writeMask == b.writeMask;
}

static bool InfoEq(const TessProgramInfo& a, const TessProgramInfo& b) {
    return a.kind == b.kind &&
           a.primitiveType == b.primitiveType &&
           a.stencilSettings.kind == b.stencilSettings.kind &&
           a.stencilSettings.usesStencil == b.stencilSettings.usesStencil &&
           a.stencilSettings.writesStencil == b.stencilSettings.writesStencil &&
           a.stencilSettings.resetsStencil == b.stencilSettings.resetsStencil &&
           a.stencilSettings.testsStencil == b.stencilSettings.testsStencil &&
           a.stencilSettings.usesClipBit == b.stencilSettings.usesClipBit &&
           a.stencilSettings.twoSided == b.stencilSettings.twoSided &&
           StencilFaceEq(a.stencilSettings.front, b.stencilSettings.front) &&
           StencilFaceEq(a.stencilSettings.back, b.stencilSettings.back) &&
           a.layout.kind == b.layout.kind &&
           a.layout.vertexStrideBytes == b.layout.vertexStrideBytes &&
           a.layout.instanceStrideBytes == b.layout.instanceStrideBytes &&
           a.patchAttribMask == b.patchAttribMask &&
           a.usesVertexID == b.usesVertexID &&
           a.wireframe == b.wireframe &&
           a.stencilOnly == b.stencilOnly &&
           a.stroke.enabled == b.stroke.enabled &&
           a.stroke.hasDynamicStroke == b.stroke.hasDynamicStroke &&
           a.stroke.hairline == b.stroke.hairline &&
           a.stroke.numRadialSegmentsPerRadian == b.stroke.numRadialSegmentsPerRadian &&
           a.stroke.joinType == b.stroke.joinType &&
           a.stroke.strokeRadius == b.stroke.strokeRadius;
}

namespace {

struct PatchAttribLayout {
    bool hasFanPoint = false;
    bool hasCurveType = false;
    uint32_t fanPointOffset = 0;
    uint32_t curveTypeOffset = 0;
};

static PatchAttribLayout CalcPatchAttribLayout(uint32_t patchAttribMask) {
    using PatchAttribs = skgpu::tess::PatchAttribs;
    PatchAttribLayout layout;
    PatchAttribs attribs = static_cast<PatchAttribs>(patchAttribMask);
    uint32_t offset = static_cast<uint32_t>(sizeof(float) * 8);  // p0..p3

    if (attribs & PatchAttribs::kJoinControlPoint) {
        offset += sizeof(float) * 2;
    }
    if (attribs & PatchAttribs::kFanPoint) {
        layout.hasFanPoint = true;
        layout.fanPointOffset = offset;
        offset += sizeof(float) * 2;
    }
    if (attribs & PatchAttribs::kStrokeParams) {
        offset += sizeof(float) * 2;
    }
    if (attribs & PatchAttribs::kColor) {
        if (attribs & PatchAttribs::kWideColorIfEnabled) {
            offset += sizeof(float) * 4;
        } else {
            offset += sizeof(uint8_t) * 4;
        }
    }
    if (attribs & PatchAttribs::kPaintDepth) {
        offset += sizeof(float);
    }
    if (attribs & PatchAttribs::kExplicitCurveType) {
        layout.hasCurveType = true;
        layout.curveTypeOffset = offset;
        offset += sizeof(float);
    }
    if (attribs & PatchAttribs::kSsboIndex) {
        offset += sizeof(uint32_t);
    }

    return layout;
}

static VkPipelineShaderStageCreateInfo MakeShaderStage(VkShaderStageFlagBits stage,
                                                       VkShaderModule shader) {
    return {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
            nullptr,
            0,
            stage,
            shader,
            "main",
            nullptr};
}

static void AddBinding(std::vector<VkVertexInputBindingDescription>* bindings,
                       uint32_t binding,
                       uint32_t stride,
                       VkVertexInputRate inputRate) {
    VkVertexInputBindingDescription desc{};
    desc.binding = binding;
    desc.stride = stride;
    desc.inputRate = inputRate;
    bindings->push_back(desc);
}

static void AddAttribute(std::vector<VkVertexInputAttributeDescription>* attrs,
                         uint32_t location,
                         uint32_t binding,
                         VkFormat format,
                         uint32_t offset) {
    VkVertexInputAttributeDescription attr{};
    attr.location = location;
    attr.binding = binding;
    attr.format = format;
    attr.offset = offset;
    attrs->push_back(attr);
}

static void AddPatchPointInstanceAttributes(
        std::vector<VkVertexInputAttributeDescription>* attrs) {
    AddAttribute(attrs, 1, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 0);
    AddAttribute(attrs, 2, 1, VK_FORMAT_R32G32B32A32_SFLOAT, sizeof(float) * 4);
}

static void AddOptionalCurveTypeAttribute(
        std::vector<VkVertexInputAttributeDescription>* attrs,
        uint32_t location,
        const PatchAttribLayout& patchLayout) {
    if (patchLayout.hasCurveType) {
        AddAttribute(attrs,
                     location,
                     1,
                     VK_FORMAT_R32_SFLOAT,
                     patchLayout.curveTypeOffset);
    }
}

static uint32_t BuildPipelineStages(VkPipelineShaderStageCreateInfo stages[4],
                                    TessExecutorShaderRoute route,
                                    const PatchAttribLayout& patchLayout,
                                    VkShaderModule patchVert,
                                    VkShaderModule patchFanVert,
                                    VkShaderModule patchTesc,
                                    VkShaderModule patchTese,
                                    VkShaderModule patchFrag,
                                    VkShaderModule strokeVert,
                                    VkShaderModule strokeFrag,
                                    VkShaderModule bboxVert,
                                    VkShaderModule hullVert,
                                    VkShaderModule tessFillVert,
                                    VkShaderModule tessFillFrag) {
    switch (route) {
        case TessExecutorShaderRoute::kBoundingBox:
            stages[0] = MakeShaderStage(VK_SHADER_STAGE_VERTEX_BIT, bboxVert);
            stages[1] = MakeShaderStage(VK_SHADER_STAGE_FRAGMENT_BIT, tessFillFrag);
            return 2;
        case TessExecutorShaderRoute::kHull:
            stages[0] = MakeShaderStage(VK_SHADER_STAGE_VERTEX_BIT, hullVert);
            stages[1] = MakeShaderStage(VK_SHADER_STAGE_FRAGMENT_BIT, tessFillFrag);
            return 2;
        case TessExecutorShaderRoute::kStroke:
            stages[0] = MakeShaderStage(VK_SHADER_STAGE_VERTEX_BIT, strokeVert);
            stages[1] = MakeShaderStage(VK_SHADER_STAGE_FRAGMENT_BIT, strokeFrag);
            return 2;
        case TessExecutorShaderRoute::kMiddleOutTriangles: {
            const VkShaderModule vs = patchLayout.hasFanPoint ? patchFanVert : patchVert;
            stages[0] = MakeShaderStage(VK_SHADER_STAGE_VERTEX_BIT, vs);
            stages[1] = MakeShaderStage(VK_SHADER_STAGE_FRAGMENT_BIT, patchFrag);
            return 2;
        }
        case TessExecutorShaderRoute::kSimpleTriangles:
            stages[0] = MakeShaderStage(VK_SHADER_STAGE_VERTEX_BIT, tessFillVert);
            stages[1] = MakeShaderStage(VK_SHADER_STAGE_FRAGMENT_BIT, tessFillFrag);
            return 2;
        case TessExecutorShaderRoute::kPatches: {
            const VkShaderModule vs = patchLayout.hasFanPoint ? patchFanVert : patchVert;
            stages[0] = MakeShaderStage(VK_SHADER_STAGE_VERTEX_BIT, vs);
            stages[1] = MakeShaderStage(VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT, patchTesc);
            stages[2] = MakeShaderStage(VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT, patchTese);
            stages[3] = MakeShaderStage(VK_SHADER_STAGE_FRAGMENT_BIT, patchFrag);
            return 4;
        }
        case TessExecutorShaderRoute::kUnknown:
            return 0;
    }
    return 0;
}

static void BuildMiddleOutTriangleInput(const TessProgramInfo& info,
                                        const PatchAttribLayout& patchLayout,
                                        std::vector<VkVertexInputBindingDescription>* bindings,
                                        std::vector<VkVertexInputAttributeDescription>* attrs) {
    AddBinding(bindings, 0, info.layout.vertexStrideBytes, VK_VERTEX_INPUT_RATE_VERTEX);
    AddAttribute(attrs, 0, 0, VK_FORMAT_R32G32_SFLOAT, 0);

    if (info.layout.instanceStrideBytes == 0) {
        return;
    }

    AddBinding(bindings, 1, info.layout.instanceStrideBytes, VK_VERTEX_INPUT_RATE_INSTANCE);
    AddPatchPointInstanceAttributes(attrs);
    if (patchLayout.hasFanPoint) {
        AddAttribute(attrs, 3, 1, VK_FORMAT_R32G32_SFLOAT, patchLayout.fanPointOffset);
    }
    AddOptionalCurveTypeAttribute(attrs, 4, patchLayout);
}

static void BuildSimpleTriangleInput(const TessProgramInfo& info,
                                     std::vector<VkVertexInputBindingDescription>* bindings,
                                     std::vector<VkVertexInputAttributeDescription>* attrs) {
    AddBinding(bindings, 0, info.layout.vertexStrideBytes, VK_VERTEX_INPUT_RATE_VERTEX);
    AddAttribute(attrs, 0, 0, VK_FORMAT_R32G32_SFLOAT, 0);
}

static void BuildBoundingBoxTriangleStripInput(
        const TessProgramInfo& info,
        std::vector<VkVertexInputBindingDescription>* bindings,
        std::vector<VkVertexInputAttributeDescription>* attrs) {
    if (!info.usesVertexID && info.layout.vertexStrideBytes > 0) {
        AddBinding(bindings, 0, info.layout.vertexStrideBytes, VK_VERTEX_INPUT_RATE_VERTEX);
        AddAttribute(attrs, 0, 0, VK_FORMAT_R32G32_SFLOAT, 0);
    }

    if (info.layout.instanceStrideBytes == 0) {
        return;
    }

    AddBinding(bindings, 1, info.layout.instanceStrideBytes, VK_VERTEX_INPUT_RATE_INSTANCE);
    AddAttribute(attrs, 1, 1, VK_FORMAT_R32G32B32A32_SFLOAT, 0);
    AddAttribute(attrs, 2, 1, VK_FORMAT_R32G32_SFLOAT, sizeof(float) * 4);
    AddAttribute(attrs, 3, 1, VK_FORMAT_R32G32B32A32_SFLOAT, sizeof(float) * 6);
}

static void BuildHullTriangleStripInput(
        const TessProgramInfo& info,
        const PatchAttribLayout& patchLayout,
        std::vector<VkVertexInputBindingDescription>* bindings,
        std::vector<VkVertexInputAttributeDescription>* attrs) {
    if (!info.usesVertexID && info.layout.vertexStrideBytes > 0) {
        AddBinding(bindings, 0, info.layout.vertexStrideBytes, VK_VERTEX_INPUT_RATE_VERTEX);
        AddAttribute(attrs, 0, 0, VK_FORMAT_R32_SFLOAT, 0);
    }

    if (info.layout.instanceStrideBytes == 0) {
        return;
    }

    AddBinding(bindings, 1, info.layout.instanceStrideBytes, VK_VERTEX_INPUT_RATE_INSTANCE);
    AddPatchPointInstanceAttributes(attrs);
    AddOptionalCurveTypeAttribute(attrs, 3, patchLayout);
}

static void BuildStrokeTriangleStripInput(
        const TessProgramInfo& info,
        const PatchAttribLayout& patchLayout,
        std::vector<VkVertexInputBindingDescription>* bindings,
        std::vector<VkVertexInputAttributeDescription>* attrs) {
    if (!info.usesVertexID && info.layout.vertexStrideBytes > 0) {
        AddBinding(bindings, 0, info.layout.vertexStrideBytes, VK_VERTEX_INPUT_RATE_VERTEX);
        AddAttribute(attrs, 0, 0, VK_FORMAT_R32_SFLOAT, 0);
    }

    if (info.layout.instanceStrideBytes == 0) {
        return;
    }

    AddBinding(bindings, 1, info.layout.instanceStrideBytes, VK_VERTEX_INPUT_RATE_INSTANCE);
    AddPatchPointInstanceAttributes(attrs);
    AddAttribute(attrs, 3, 1, VK_FORMAT_R32G32_SFLOAT, sizeof(float) * 8);
    AddOptionalCurveTypeAttribute(attrs, 4, patchLayout);
}

static void BuildPatchInput(const TessProgramInfo& info,
                            const PatchAttribLayout& patchLayout,
                            std::vector<VkVertexInputBindingDescription>* bindings,
                            std::vector<VkVertexInputAttributeDescription>* attrs) {
    AddBinding(bindings, 0, info.layout.vertexStrideBytes, VK_VERTEX_INPUT_RATE_VERTEX);
    AddBinding(bindings, 1, info.layout.instanceStrideBytes, VK_VERTEX_INPUT_RATE_INSTANCE);
    AddAttribute(attrs, 0, 0, VK_FORMAT_R32G32_SFLOAT, 0);
    AddPatchPointInstanceAttributes(attrs);
    if (patchLayout.hasFanPoint) {
        AddAttribute(attrs, 3, 1, VK_FORMAT_R32G32_SFLOAT, patchLayout.fanPointOffset);
    }
    AddOptionalCurveTypeAttribute(attrs, 4, patchLayout);
}

static void BuildVertexInput(const TessProgramInfo& info,
                             const PatchAttribLayout& patchLayout,
                             std::vector<VkVertexInputBindingDescription>* bindings,
                             std::vector<VkVertexInputAttributeDescription>* attrs) {
    if (info.layout.kind == TessLayoutKind::kMiddleOut &&
        info.primitiveType == TessPrimitiveType::kTriangles) {
        BuildMiddleOutTriangleInput(info, patchLayout, bindings, attrs);
        return;
    }

    if (info.primitiveType == TessPrimitiveType::kTriangles) {
        BuildSimpleTriangleInput(info, bindings, attrs);
        return;
    }

    if (info.primitiveType == TessPrimitiveType::kTriangleStrip) {
        switch (info.layout.kind) {
            case TessLayoutKind::kBoundingBox:
                BuildBoundingBoxTriangleStripInput(info, bindings, attrs);
                return;
            case TessLayoutKind::kHull:
                BuildHullTriangleStripInput(info, patchLayout, bindings, attrs);
                return;
            case TessLayoutKind::kStroke:
                BuildStrokeTriangleStripInput(info, patchLayout, bindings, attrs);
                return;
            default:
                return;
        }
    }

    if (info.primitiveType == TessPrimitiveType::kPatches) {
        BuildPatchInput(info, patchLayout, bindings, attrs);
    }
}

static VkPipelineVertexInputStateCreateInfo MakeVertexInputState(
        const std::vector<VkVertexInputBindingDescription>& bindings,
        const std::vector<VkVertexInputAttributeDescription>& attrs) {
    VkPipelineVertexInputStateCreateInfo vin{};
    vin.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vin.vertexBindingDescriptionCount = static_cast<uint32_t>(bindings.size());
    vin.pVertexBindingDescriptions = bindings.empty() ? nullptr : bindings.data();
    vin.vertexAttributeDescriptionCount = static_cast<uint32_t>(attrs.size());
    vin.pVertexAttributeDescriptions = attrs.empty() ? nullptr : attrs.data();
    return vin;
}

static VkPrimitiveTopology ToVkPrimitiveTopology(TessPrimitiveType primitiveType) {
    switch (primitiveType) {
        case TessPrimitiveType::kTriangleStrip:
            return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
        case TessPrimitiveType::kPatches:
            return VK_PRIMITIVE_TOPOLOGY_PATCH_LIST;
        case TessPrimitiveType::kTriangles:
        case TessPrimitiveType::kUnknown:
        default:
            return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    }
}

static VkPipelineInputAssemblyStateCreateInfo MakeInputAssemblyState(
        TessPrimitiveType primitiveType) {
    VkPipelineInputAssemblyStateCreateInfo ia{};
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = ToVkPrimitiveTopology(primitiveType);
    return ia;
}

static VkPipelineTessellationStateCreateInfo MakeTessellationState() {
    VkPipelineTessellationStateCreateInfo ts{};
    ts.sType = VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_STATE_CREATE_INFO;
    ts.patchControlPoints = 4;
    return ts;
}

struct ViewportStateBundle {
    VkViewport viewport{};
    VkRect2D scissor{};
    VkPipelineViewportStateCreateInfo state{};
};

static void BuildViewportState(VkExtent2D extent, ViewportStateBundle* bundle) {
    if (!bundle) {
        return;
    }
    bundle->viewport = {};
    bundle->viewport.width = static_cast<float>(extent.width);
    bundle->viewport.height = static_cast<float>(extent.height);
    bundle->viewport.minDepth = 0.0f;
    bundle->viewport.maxDepth = 1.0f;

    bundle->scissor = {};
    bundle->scissor.extent = extent;

    bundle->state = {};
    bundle->state.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    bundle->state.viewportCount = 1;
    bundle->state.pViewports = &bundle->viewport;
    bundle->state.scissorCount = 1;
    bundle->state.pScissors = &bundle->scissor;
}

static VkPipelineRasterizationStateCreateInfo MakeRasterizationState(bool wireframe) {
    VkPipelineRasterizationStateCreateInfo rs{};
    rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.polygonMode = wireframe ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;
    return rs;
}

static VkPipelineMultisampleStateCreateInfo MakeMultisampleState(
        VkSampleCountFlagBits samples) {
    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = samples;
    return ms;
}

static VkPipelineDepthStencilStateCreateInfo MakeDepthStencilState(
        const TessStencilSettingsInfo& stencil) {
    constexpr bool kHasStencilClip = false;
    constexpr int kNumStencilBits = 8;

    VkPipelineDepthStencilStateCreateInfo ds{};
    ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    ds.depthTestEnable = VK_FALSE;
    ds.depthWriteEnable = VK_FALSE;
    ds.depthCompareOp = VK_COMPARE_OP_ALWAYS;
    ds.stencilTestEnable = stencil.usesStencil ? VK_TRUE : VK_FALSE;
    ds.front = MakeStencilOpStateFront(stencil, kHasStencilClip, kNumStencilBits);
    ds.back = MakeStencilOpStateBack(stencil, kHasStencilClip, kNumStencilBits);
    return ds;
}

static VkPipelineColorBlendAttachmentState MakeColorBlendAttachmentState(bool stencilOnly) {
    VkPipelineColorBlendAttachmentState cba{};
    cba.blendEnable = VK_TRUE;
    cba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    cba.colorBlendOp = VK_BLEND_OP_ADD;
    cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    cba.alphaBlendOp = VK_BLEND_OP_ADD;
    cba.colorWriteMask = stencilOnly
            ? 0
            : (VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
               VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT);
    return cba;
}

static VkPipelineColorBlendStateCreateInfo MakeColorBlendState(
        const VkPipelineColorBlendAttachmentState* attachment) {
    VkPipelineColorBlendStateCreateInfo cb{};
    cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = 1;
    cb.pAttachments = attachment;
    return cb;
}

static VkGraphicsPipelineCreateInfo MakeGraphicsPipelineCreateInfo(
        uint32_t stageCount,
        const VkPipelineShaderStageCreateInfo* stages,
        const VkPipelineVertexInputStateCreateInfo* vin,
        const VkPipelineInputAssemblyStateCreateInfo* ia,
        const VkPipelineTessellationStateCreateInfo* ts,
        const VkPipelineViewportStateCreateInfo* vpState,
        const VkPipelineRasterizationStateCreateInfo* rs,
        const VkPipelineMultisampleStateCreateInfo* ms,
        const VkPipelineDepthStencilStateCreateInfo* ds,
        const VkPipelineColorBlendStateCreateInfo* cb,
        VkPipelineLayout pipelineLayout,
        VkRenderPass renderPass) {
    VkGraphicsPipelineCreateInfo pi{};
    pi.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pi.stageCount = stageCount;
    pi.pStages = stages;
    pi.pVertexInputState = vin;
    pi.pInputAssemblyState = ia;
    if (stageCount == 4) {
        pi.pTessellationState = ts;
    }
    pi.pViewportState = vpState;
    pi.pRasterizationState = rs;
    pi.pMultisampleState = ms;
    pi.pDepthStencilState = ds;
    pi.pColorBlendState = cb;
    pi.layout = pipelineLayout;
    pi.renderPass = renderPass;
    return pi;
}

template <typename PipelineCacheList>
static VkPipeline FindCachedPipeline(const PipelineCacheList& pipelines,
                                     const TessProgramInfo& info) {
    for (const auto& cached : pipelines) {
        if (InfoEq(cached.info, info)) {
            return cached.pipeline;
        }
    }
    return VK_NULL_HANDLE;
}

template <typename PipelineCacheList>
static void DestroyCachedPipelines(VkDevice device, PipelineCacheList* pipelines) {
    if (device != VK_NULL_HANDLE) {
        for (auto& cache : *pipelines) {
            if (cache.pipeline != VK_NULL_HANDLE) {
                vkDestroyPipeline(device, cache.pipeline, nullptr);
            }
        }
    }
    pipelines->clear();
}

template <typename PipelineCacheList>
static void StoreCachedPipeline(PipelineCacheList* pipelines,
                                const TessProgramInfo& info,
                                VkPipeline pipeline) {
    typename PipelineCacheList::value_type cache{};
    cache.info = info;
    cache.pipeline = pipeline;
    pipelines->push_back(cache);
}

struct ExecutorProbeContext {
    VkDescriptorSet descriptorSet = VK_NULL_HANDLE;
    const std::vector<std::vector<TessProbePassInfo>>* passInfos = nullptr;
};

struct PipelineBuildState {
    PatchAttribLayout patchLayout{};
    TessExecutorShaderRoute route = TessExecutorShaderRoute::kUnknown;
    uint32_t stageCount = 0;
    VkPipelineShaderStageCreateInfo stages[4]{};
    std::vector<VkVertexInputBindingDescription> bindings;
    std::vector<VkVertexInputAttributeDescription> attrs;
    VkPipelineVertexInputStateCreateInfo vin{};
    VkPipelineInputAssemblyStateCreateInfo ia{};
    VkPipelineTessellationStateCreateInfo ts{};
    ViewportStateBundle viewportState{};
    VkPipelineRasterizationStateCreateInfo rs{};
    VkPipelineMultisampleStateCreateInfo ms{};
    VkPipelineDepthStencilStateCreateInfo ds{};
    VkPipelineColorBlendAttachmentState cba{};
    VkPipelineColorBlendStateCreateInfo cb{};
    VkGraphicsPipelineCreateInfo pi{};
};

static void BuildPipelineFixedStates(const TessProgramInfo& info,
                                     const ExecutorContext& ctx,
                                     PipelineBuildState* outState) {
    BuildViewportState(ctx.msaaExtent, &outState->viewportState);
    outState->rs = MakeRasterizationState(info.wireframe);
    outState->ms = MakeMultisampleState(ctx.msaaSamples);
    outState->ds = MakeDepthStencilState(info.stencilSettings);
    outState->cba = MakeColorBlendAttachmentState(info.stencilOnly);
    outState->cb = MakeColorBlendState(&outState->cba);
}

static void FinalizePipelineCreateInfo(const ExecutorContext& ctx,
                                       VkPipelineLayout pipelineLayout,
                                       PipelineBuildState* outState) {
    outState->pi = MakeGraphicsPipelineCreateInfo(outState->stageCount,
                                                  outState->stages,
                                                  &outState->vin,
                                                  &outState->ia,
                                                  &outState->ts,
                                                  &outState->viewportState.state,
                                                  &outState->rs,
                                                  &outState->ms,
                                                  &outState->ds,
                                                  &outState->cb,
                                                  pipelineLayout,
                                                  ctx.renderPass);
}

static bool BuildPipelineState(const TessProgramInfo& info,
                               const ExecutorContext& ctx,
                               VkPipelineLayout pipelineLayout,
                               const ExecutorShaderModules& shaders,
                               PipelineBuildState* outState) {
    if (!outState) {
        return false;
    }

    outState->patchLayout = CalcPatchAttribLayout(info.patchAttribMask);
    outState->route = executor_shader_route(info);
    if (outState->route == TessExecutorShaderRoute::kUnknown) {
        const std::string desc = describe_program(info, outState->route);
        std::cerr << "Unsupported tessellation executor route for primitive/layout combination: "
                  << desc << std::endl;
        return false;
    }

    outState->stageCount = BuildPipelineStages(outState->stages,
                                               outState->route,
                                               outState->patchLayout,
                                               shaders.patchVert,
                                               shaders.patchFanVert,
                                               shaders.patchTesc,
                                               shaders.patchTese,
                                               shaders.patchFrag,
                                               shaders.strokeVert,
                                               shaders.strokeFrag,
                                               shaders.bboxVert,
                                               shaders.hullVert,
                                               shaders.tessFillVert,
                                               shaders.tessFillFrag);

    outState->bindings.clear();
    outState->attrs.clear();
    BuildVertexInput(info, outState->patchLayout, &outState->bindings, &outState->attrs);
    outState->vin = MakeVertexInputState(outState->bindings, outState->attrs);
    outState->ia = MakeInputAssemblyState(info.primitiveType);
    outState->ts = MakeTessellationState();
    BuildPipelineFixedStates(info, ctx, outState);
    FinalizePipelineCreateInfo(ctx, pipelineLayout, outState);
    return true;
}

static bool HasProbeContext(const ExecutorProbeContext& probe) {
    return probe.descriptorSet != VK_NULL_HANDLE && probe.passInfos != nullptr;
}

static const TessProbePassInfo* TryGetProbePassInfo(const ExecutorProbeContext& probe,
                                                    size_t shapeIndex,
                                                    size_t passIndex) {
    if (!HasProbeContext(probe) ||
        shapeIndex >= probe.passInfos->size() ||
        passIndex >= (*probe.passInfos)[shapeIndex].size()) {
        return nullptr;
    }
    return &(*probe.passInfos)[shapeIndex][passIndex];
}

static uint32_t CalcStrokeFlags(const TessProgramInfo& info) {
    uint32_t strokeFlags = 0;
    if (info.usesVertexID) {
        strokeFlags |= 1u;
    }
    if ((info.patchAttribMask &
         static_cast<uint32_t>(skgpu::tess::PatchAttribs::kExplicitCurveType)) != 0) {
        strokeFlags |= 2u;
    }
    if (info.stroke.hairline) {
        strokeFlags |= 4u;
    }
    return strokeFlags;
}

static void FillProbeConstants(
        TessPushConstants* pcd,
        size_t shapeIndex,
        size_t passIndex,
        const TessProgramInfo& info,
        const ExecutorProbeContext& probe) {
    pcd->probeShapeIndex = 0;
    pcd->probePassIndex = 0;
    pcd->probeVertexBase = 0;
    pcd->probeVertexCount = 0;
    pcd->probeInstanceBase = 0;
    pcd->probeInstanceCount = 0;
    pcd->probeRecordBase = 0;
    pcd->probeFlags = 0;

    const TessProbePassInfo* probeInfo = TryGetProbePassInfo(probe, shapeIndex, passIndex);
    if (!probeInfo) {
        return;
    }

    pcd->probeShapeIndex = static_cast<uint32_t>(shapeIndex);
    pcd->probePassIndex = static_cast<uint32_t>(passIndex);
    pcd->probeVertexBase = probeInfo->vertexBase;
    pcd->probeVertexCount = probeInfo->vertexCount;
    pcd->probeInstanceBase = probeInfo->instanceBase;
    pcd->probeInstanceCount = probeInfo->instanceCount;
    pcd->probeRecordBase = probeInfo->recordBase;
    pcd->probeFlags = 1u;
    if (info.layout.kind == TessLayoutKind::kMiddleOut &&
        info.primitiveType == TessPrimitiveType::kTriangles) {
        pcd->probeFlags |= 2u;
    }
}

static void FillPassPushConstants(TessPushConstants* pcd,
                                  const TessPushConstants& pc,
                                  size_t shapeIndex,
                                  size_t passIndex,
                                  const VkTessShapeGpu& shape,
                                  const VkTessPassGpu& pass,
                                  const ExecutorProbeContext& probe) {
    *pcd = pc;
    pcd->fillColor[0] = shape.plan.color[0];
    pcd->fillColor[1] = shape.plan.color[1];
    pcd->fillColor[2] = shape.plan.color[2];
    pcd->fillColor[3] = shape.plan.color[3];

    float maxResolveLevel = pc.maxResolveLevel;
    if (pass.plan.patchBuffer.patchCount > 0) {
        maxResolveLevel = static_cast<float>(pass.plan.patchBuffer.requiredResolveLevel);
    }
    const float maxAllowed = static_cast<float>(skgpu::tess::kMaxResolveLevel);
    pcd->maxResolveLevel = std::clamp(maxResolveLevel, 0.0f, maxAllowed);
    FillShaderMatrix(pass.plan.shaderMatrix, pcd->shaderMatrixRow0, pcd->shaderMatrixRow1);
    pcd->strokeTessArgs[0] = pass.plan.programInfo.stroke.numRadialSegmentsPerRadian;
    pcd->strokeTessArgs[1] = pass.plan.programInfo.stroke.joinType;
    pcd->strokeTessArgs[2] = pass.plan.programInfo.stroke.strokeRadius;
    pcd->strokeTessArgs[3] = static_cast<float>(CalcStrokeFlags(pass.plan.programInfo));

    FillProbeConstants(pcd,
                       shapeIndex,
                       passIndex,
                       pass.plan.programInfo,
                       probe);
}

static TessPushConstants MakePassPushConstants(const TessPushConstants& pc,
                                               size_t shapeIndex,
                                               size_t passIndex,
                                               const VkTessShapeGpu& shape,
                                               const VkTessPassGpu& pass,
                                               const ExecutorProbeContext& probe) {
    TessPushConstants out{};
    FillPassPushConstants(&out, pc, shapeIndex, passIndex, shape, pass, probe);
    return out;
}

static void BindProbeDescriptorSet(VkCommandBuffer cmd,
                                   VkPipelineLayout pipelineLayout,
                                   const ExecutorProbeContext& probe) {
    if (!HasProbeContext(probe)) {
        return;
    }
    vkCmdBindDescriptorSets(cmd,
                            VK_PIPELINE_BIND_POINT_GRAPHICS,
                            pipelineLayout,
                            0,
                            1,
                            &probe.descriptorSet,
                            0,
                            nullptr);
}

static constexpr VkShaderStageFlags kTessPushConstantStages =
        VK_SHADER_STAGE_VERTEX_BIT |
        VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT |
        VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT |
        VK_SHADER_STAGE_FRAGMENT_BIT;

static void PushPassConstants(VkCommandBuffer cmd,
                              VkPipelineLayout pipelineLayout,
                              const TessPushConstants& pcd) {
    vkCmdPushConstants(cmd,
                       pipelineLayout,
                       kTessPushConstantStages,
                       0,
                       sizeof(pcd),
                       &pcd);
}

template <typename Fn>
static void ForEachShapePass(const std::vector<VkTessShapeGpu>& shapes, Fn&& fn) {
    for (const auto& shape : shapes) {
        for (const auto& pass : shape.passes) {
            fn(pass);
        }
    }
}

static void BindPassVertexBuffers(VkCommandBuffer cmd, const VkTessPassGpu& pass) {
    if (binds_instance_at_slot_one_only(pass.plan.programInfo) &&
        pass.instanceBuffer.buffer != VK_NULL_HANDLE &&
        pass.vertexBuffer.buffer == VK_NULL_HANDLE) {
        const VkBuffer instanceBuffer = pass.instanceBuffer.buffer;
        const VkDeviceSize offset = 0;
        vkCmdBindVertexBuffers(cmd, 1, 1, &instanceBuffer, &offset);
        return;
    }

    if (pass.vertexBuffer.buffer == VK_NULL_HANDLE &&
        pass.instanceBuffer.buffer == VK_NULL_HANDLE) {
        return;
    }

    VkBuffer vertexBuffers[2]{};
    VkDeviceSize offsets[2]{};
    uint32_t count = 0;
    if (pass.vertexBuffer.buffer != VK_NULL_HANDLE) {
        vertexBuffers[count] = pass.vertexBuffer.buffer;
        offsets[count] = 0;
        ++count;
    }
    if (pass.instanceBuffer.buffer != VK_NULL_HANDLE) {
        vertexBuffers[count] = pass.instanceBuffer.buffer;
        offsets[count] = 0;
        ++count;
    }
    vkCmdBindVertexBuffers(cmd, 0, count, vertexBuffers, offsets);
}

static void ExecuteDrawCommand(VkCommandBuffer cmd, const TessDrawCommand& drawCmd) {
    switch (drawCmd.kind) {
        case TessDrawCommandKind::kDraw:
            vkCmdDraw(cmd,
                      drawCmd.elementCount,
                      drawCmd.instanceCount,
                      drawCmd.baseVertex,
                      drawCmd.baseInstance);
            break;
        case TessDrawCommandKind::kIndexedInstanced:
            vkCmdDrawIndexed(cmd,
                             drawCmd.elementCount,
                             drawCmd.instanceCount,
                             drawCmd.baseIndex,
                             drawCmd.baseVertex,
                             drawCmd.baseInstance);
            break;
        case TessDrawCommandKind::kInstanced:
            vkCmdDraw(cmd,
                      drawCmd.elementCount,
                      drawCmd.instanceCount,
                      drawCmd.baseVertex,
                      drawCmd.baseInstance);
            break;
        default:
            break;
    }
}

template <typename PipelineCacheList>
static VkPipeline FindPassPipeline(const PipelineCacheList& pipelines, const VkTessPassGpu& pass) {
    return FindCachedPipeline(pipelines, pass.plan.programInfo);
}

static void BindPassIndexBuffer(VkCommandBuffer cmd, const VkTessPassGpu& pass) {
    if (pass.indexBuffer.buffer != VK_NULL_HANDLE) {
        vkCmdBindIndexBuffer(cmd, pass.indexBuffer.buffer, 0, pass.indexType);
    }
}

static void BindPassResources(VkCommandBuffer cmd,
                              VkPipeline pipeline,
                              VkPipelineLayout pipelineLayout,
                              const ExecutorProbeContext& probe,
                              const VkTessPassGpu& pass) {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    BindProbeDescriptorSet(cmd, pipelineLayout, probe);
    BindPassVertexBuffers(cmd, pass);
    BindPassIndexBuffer(cmd, pass);
}

static void ExecutePassDrawCommands(VkCommandBuffer cmd, const VkTessPassGpu& pass) {
    for (const auto& drawCmd : pass.plan.drawCommands) {
        ExecuteDrawCommand(cmd, drawCmd);
    }
}

struct PassExecutionContext {
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    const TessPushConstants* baseConstants = nullptr;
    const ExecutorProbeContext* probe = nullptr;
};

struct PassExecutionCounters {
    size_t* executedPasses = nullptr;
    size_t* skippedPasses = nullptr;
};

static void CountExecutedPass(const PassExecutionCounters& counters) {
    if (counters.executedPasses) {
        ++*counters.executedPasses;
    }
}

static void CountSkippedPass(const PassExecutionCounters& counters) {
    if (counters.skippedPasses) {
        ++*counters.skippedPasses;
    }
}

template <typename PipelineCacheList>
static void ExecuteShapePass(const PassExecutionContext& execCtx,
                             const PipelineCacheList& pipelines,
                             size_t shapeIndex,
                             size_t passIndex,
                             const VkTessShapeGpu& shape,
                             const VkTessPassGpu& pass,
                             const PassExecutionCounters& counters) {
    VkPipeline pipeline = FindPassPipeline(pipelines, pass);
    if (pipeline == VK_NULL_HANDLE) {
        CountSkippedPass(counters);
        return;
    }

    const TessPushConstants pcd =
            MakePassPushConstants(*execCtx.baseConstants,
                                  shapeIndex,
                                  passIndex,
                                  shape,
                                  pass,
                                  *execCtx.probe);
    PushPassConstants(execCtx.cmd, execCtx.pipelineLayout, pcd);
    BindPassResources(execCtx.cmd, pipeline, execCtx.pipelineLayout, *execCtx.probe, pass);
    ExecutePassDrawCommands(execCtx.cmd, pass);
    CountExecutedPass(counters);
}

template <typename Fn>
static void ForEachIndexedShapePass(const std::vector<VkTessShapeGpu>& shapes, Fn&& fn) {
    for (size_t shapeIndex = 0; shapeIndex < shapes.size(); ++shapeIndex) {
        const auto& shape = shapes[shapeIndex];
        for (size_t passIndex = 0; passIndex < shape.passes.size(); ++passIndex) {
            fn(shapeIndex, passIndex, shape, shape.passes[passIndex]);
        }
    }
}

}  // namespace

bool SkiaVkTessPlanExecutor::init(const ExecutorContext& ctx) {
    if (!m_pipelines.empty()) {
        DestroyCachedPipelines(m_ctx.device, &m_pipelines);
    }
    m_ctx = ctx;
    return true;
}

void SkiaVkTessPlanExecutor::cleanup() {
    DestroyCachedPipelines(m_ctx.device, &m_pipelines);
}

bool SkiaVkTessPlanExecutor::preparePipelines(const std::vector<VkTessShapeGpu>& shapes,
                                              VkPipelineLayout pipelineLayout,
                                              const ExecutorShaderModules& shaders) {
    bool allReady = true;
    auto prewarmPassPipeline = [&](const VkTessPassGpu& pass) {
        if (getOrCreatePipeline(pass.plan.programInfo,
                                pipelineLayout,
                                shaders) != VK_NULL_HANDLE) {
            return;
        }
        allReady = false;
    };
    ForEachShapePass(shapes, prewarmPassPipeline);
    return allReady;
}

VkPipeline SkiaVkTessPlanExecutor::getOrCreatePipeline(const TessProgramInfo& info,
                                                       VkPipelineLayout pipelineLayout,
                                                       const ExecutorShaderModules& shaders) {
    if (VkPipeline existing = FindCachedPipeline(m_pipelines, info)) {
        return existing;
    }

    PipelineBuildState state{};
    if (!BuildPipelineState(info, m_ctx, pipelineLayout, shaders, &state)) {
        return VK_NULL_HANDLE;
    }

    VkPipeline out = VK_NULL_HANDLE;
    const VkResult result =
            vkCreateGraphicsPipelines(m_ctx.device, VK_NULL_HANDLE, 1, &state.pi, nullptr, &out);
    if (result != VK_SUCCESS) {
        const std::string desc = describe_program(info, state.route);
        std::cerr << "Failed to create pipeline in VkTessPlanExecutor: " << desc
                  << " vkResult=" << result << std::endl;
        return VK_NULL_HANDLE;
    }

    StoreCachedPipeline(&m_pipelines, info, out);
    return out;
}

void SkiaVkTessPlanExecutor::execute(
        VkCommandBuffer cmd,
        const std::vector<VkTessShapeGpu>& shapes,
        VkPipelineLayout pipelineLayout,
        const TessPushConstants& pc,
        VkDescriptorSet probeDescriptorSet,
        const std::vector<std::vector<TessProbePassInfo>>* probePasses) {
    const ExecutorProbeContext probe{probeDescriptorSet, probePasses};
    const PassExecutionContext execCtx{cmd, pipelineLayout, &pc, &probe};
    const PassExecutionCounters counters{};
    ForEachIndexedShapePass(shapes, [&](size_t shapeIndex,
                                        size_t passIndex,
                                        const VkTessShapeGpu& shape,
                                        const VkTessPassGpu& pass) {
        ExecuteShapePass(
                execCtx,
                m_pipelines,
                shapeIndex,
                passIndex,
                shape,
                pass,
                counters);
    });
}

} // namespace skia_port
