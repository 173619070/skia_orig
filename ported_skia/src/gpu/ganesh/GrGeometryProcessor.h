#pragma once

#include "src/core/SkSLTypeShared.h"
#include "src/gpu/ganesh/GrShaderVar.h"

#include <cstddef>
#include <cstdint>
#include <memory>

struct GrShaderCaps;
class GrGLSLFPFragmentBuilder;
class GrGLSLProgramDataManager;
class GrGLSLUniformHandler;
class GrGLSLVaryingHandler;
class GrGLSLVertexBuilder;

namespace skgpu {
class KeyBuilder;
}

// Minimal class IDs for tessellation-related geometry processors.
constexpr static uint32_t kTessellate_BoundingBoxShader_ClassID = 1;
constexpr static uint32_t kTessellate_GrStrokeTessellationShader_ClassID = 2;
constexpr static uint32_t kTessellate_HullShader_ClassID = 3;
constexpr static uint32_t kTessellate_MiddleOutShader_ClassID = 4;
constexpr static uint32_t kTessellate_SimpleTriangleShader_ClassID = 5;

class GrGeometryProcessor {
public:
    enum class LayoutKind : uint8_t {
        kUnknown,
        kSimpleTriangle,
        kMiddleOut,
        kBoundingBox,
        kHull,
        kStroke,
    };

    enum GrVertexAttribType : uint8_t {
        kFloat_GrVertexAttribType,
        kFloat2_GrVertexAttribType,
        kFloat3_GrVertexAttribType,
        kFloat4_GrVertexAttribType,
        kUByte4_norm_GrVertexAttribType,
    };

    struct Attribute {
        const char* fName = "";
        GrVertexAttribType fType = kFloat_GrVertexAttribType;
        SkSLType fSkSLType = SkSLType::kFloat;
        constexpr Attribute() = default;
        constexpr Attribute(const char* name, GrVertexAttribType type, SkSLType sksl)
                : fName(name), fType(type), fSkSLType(sksl) {}
    };

    class ProgramImpl {
    public:
        virtual ~ProgramImpl() = default;
        struct EmitArgs {
            EmitArgs(GrGLSLVertexBuilder* vertBuilder,
                     GrGLSLFPFragmentBuilder* fragBuilder,
                     GrGLSLVaryingHandler* varyingHandler,
                     GrGLSLUniformHandler* uniformHandler,
                     const GrShaderCaps* shaderCaps,
                     const GrGeometryProcessor& geomProc,
                     const char* outputColor,
                     const char* outputCoverage)
                    : fVertBuilder(vertBuilder)
                    , fFragBuilder(fragBuilder)
                    , fVaryingHandler(varyingHandler)
                    , fUniformHandler(uniformHandler)
                    , fShaderCaps(shaderCaps)
                    , fGeomProc(geomProc)
                    , fOutputColor(outputColor)
                    , fOutputCoverage(outputCoverage) {}

            GrGLSLVertexBuilder* fVertBuilder = nullptr;
            GrGLSLFPFragmentBuilder* fFragBuilder = nullptr;
            GrGLSLVaryingHandler* fVaryingHandler = nullptr;
            GrGLSLUniformHandler* fUniformHandler = nullptr;
            const GrShaderCaps* fShaderCaps = nullptr;
            const GrGeometryProcessor& fGeomProc;
            const char* fOutputColor = nullptr;
            const char* fOutputCoverage = nullptr;
        };

        virtual void setData(const GrGLSLProgramDataManager&,
                             const GrShaderCaps&,
                             const GrGeometryProcessor&) {}

    protected:
        struct GrGPArgs {
            GrShaderVar fPositionVar;
            GrShaderVar fLocalCoordVar;
        };

        virtual void onEmitCode(EmitArgs&, GrGPArgs*) {}
    };

    GrGeometryProcessor(uint32_t classID, LayoutKind kind = LayoutKind::kUnknown)
            : fClassID(classID)
            , fLayoutKind((kind != LayoutKind::kUnknown) ? kind : inferLayoutKind(classID)) {}

    virtual ~GrGeometryProcessor() = default;
    virtual const char* name() const { return "GrGeometryProcessor"; }
    virtual void addToKey(const GrShaderCaps&, skgpu::KeyBuilder*) const {}
    virtual std::unique_ptr<ProgramImpl> makeProgramImpl(const GrShaderCaps&) const {
        return nullptr;
    }

    size_t vertexStride() const { return fVertexStride; }
    size_t instanceStride() const { return fInstanceStride; }
    bool hasVertexAttributes() const { return fHasVertexAttrs; }
    bool hasInstanceAttributes() const { return fHasInstanceAttrs; }
    int numVertexAttributes() const { return fVertexAttrCount; }
    int numInstanceAttributes() const { return fInstanceAttrCount; }
    uint32_t vertexAttributeCount() const { return static_cast<uint32_t>(fVertexAttrCount); }
    uint32_t instanceAttributeCount() const { return static_cast<uint32_t>(fInstanceAttrCount); }
    LayoutKind layoutKind() const { return fLayoutKind; }
    uint32_t classID() const { return fClassID; }

    int numTextureSamplers() const { return 0; }

    template <typename T>
    const T& cast() const { return static_cast<const T&>(*this); }

protected:
    void setVertexAttributesWithImplicitOffsets(const Attribute* attrs, int count) {
        this->setAttributesWithImplicitOffsets(attrs, count,
                                               &fVertexStride,
                                               &fHasVertexAttrs,
                                               &fVertexAttrCount);
    }

    void setInstanceAttributesWithImplicitOffsets(const Attribute* attrs, int count) {
        this->setAttributesWithImplicitOffsets(attrs, count,
                                               &fInstanceStride,
                                               &fHasInstanceAttrs,
                                               &fInstanceAttrCount);
    }

    void setLayoutKind(LayoutKind kind) { fLayoutKind = kind; }

private:
    static constexpr LayoutKind inferLayoutKind(uint32_t classID) {
        switch (classID) {
            case kTessellate_BoundingBoxShader_ClassID:
                return LayoutKind::kBoundingBox;
            case kTessellate_GrStrokeTessellationShader_ClassID:
                return LayoutKind::kStroke;
            case kTessellate_HullShader_ClassID:
                return LayoutKind::kHull;
            case kTessellate_MiddleOutShader_ClassID:
                return LayoutKind::kMiddleOut;
            case kTessellate_SimpleTriangleShader_ClassID:
                return LayoutKind::kSimpleTriangle;
            default:
                return LayoutKind::kUnknown;
        }
    }

    static size_t attribSize(GrVertexAttribType type) {
        switch (type) {
            case kFloat_GrVertexAttribType: return sizeof(float);
            case kFloat2_GrVertexAttribType: return sizeof(float) * 2;
            case kFloat3_GrVertexAttribType: return sizeof(float) * 3;
            case kFloat4_GrVertexAttribType: return sizeof(float) * 4;
            case kUByte4_norm_GrVertexAttribType: return sizeof(uint8_t) * 4;
        }
        return sizeof(float);
    }

    size_t computeStride(const Attribute* attrs, int count) const {
        size_t stride = 0;
        for (int i = 0; i < count; ++i) {
            stride += attribSize(attrs[i].fType);
        }
        return stride;
    }

    void setAttributesWithImplicitOffsets(const Attribute* attrs,
                                          int count,
                                          size_t* stride,
                                          bool* hasAttrs,
                                          int* attrCount) {
        *stride = this->computeStride(attrs, count);
        *hasAttrs = (count > 0);
        *attrCount = count;
    }

    uint32_t fClassID = 0;
    LayoutKind fLayoutKind = LayoutKind::kUnknown;
    size_t fVertexStride = 0;
    size_t fInstanceStride = 0;
    bool fHasVertexAttrs = false;
    bool fHasInstanceAttrs = false;
    int fVertexAttrCount = 0;
    int fInstanceAttrCount = 0;
};
