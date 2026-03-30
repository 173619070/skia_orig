/*
 * Minimal path tessellation shader that preserves attribute layout.
 */

#ifndef GrPathTessellationShader_DEFINED
#define GrPathTessellationShader_DEFINED

#include "include/core/SkString.h"
#include "include/core/SkMatrix.h"
#include "include/private/gpu/ganesh/GrTypesPriv.h"
#include "include/private/base/SkTArray.h"
#include "src/base/SkArenaAlloc.h"
#include "src/core/SkColorData.h"
#include "src/core/SkSLTypeShared.h"
#include "src/gpu/ganesh/GrAppliedClip.h"
#include "src/gpu/ganesh/GrGeometryProcessor.h"
#include "src/gpu/ganesh/GrPipeline.h"
#include "src/gpu/ganesh/GrUserStencilSettings.h"
#include "src/gpu/ganesh/glsl/GrGLSLUniformHandler.h"
#include "src/gpu/ganesh/tessellate/GrTessellationShader.h"
#include "src/gpu/tessellate/Tessellation.h"

struct GrShaderCaps;
class GrAppliedHardClip;
class GrGLSLProgramDataManager;
class GrGLSLVaryingHandler;
class GrGLSLVertexBuilder;

class GrPathTessellationShader : public GrTessellationShader {
protected:
    using PatchAttribs = skgpu::tess::PatchAttribs;

public:
    static GrPathTessellationShader* MakeSimpleTriangleShader(SkArenaAlloc* arena,
                                                              const SkMatrix& viewMatrix,
                                                              const SkPMColor4f& color) {
        class SimpleTriangleShader final : public GrPathTessellationShader {
        public:
            SimpleTriangleShader(const SkMatrix& vm, const SkPMColor4f& c)
                    : GrPathTessellationShader(kTessellate_SimpleTriangleShader_ClassID,
                                               GrPrimitiveType::kTriangles,
                                               vm,
                                               c,
                                               PatchAttribs::kNone) {
                this->setLayoutKind(LayoutKind::kSimpleTriangle);
                static const Attribute kInputPointAttrib{"inputPoint",
                                                         kFloat2_GrVertexAttribType,
                                                         SkSLType::kFloat2};
                this->setVertexAttributesWithImplicitOffsets(&kInputPointAttrib, 1);
            }
        };
        return arena->make<SimpleTriangleShader>(viewMatrix, color);
    }

    static GrPathTessellationShader* Make(const GrShaderCaps& shaderCaps,
                                          SkArenaAlloc* arena,
                                          const SkMatrix& viewMatrix,
                                          const SkPMColor4f& color,
                                          PatchAttribs attribs) {
        // Use explicit curve type only when infinity isn't supported.
        (void)shaderCaps;
        class MiddleOutShader final : public GrPathTessellationShader {
        public:
            MiddleOutShader(const SkMatrix& vm, const SkPMColor4f& c, PatchAttribs attribs)
                    : GrPathTessellationShader(kTessellate_MiddleOutShader_ClassID,
                                               GrPrimitiveType::kTriangles,
                                               vm,
                                               c,
                                               attribs) {
                this->setLayoutKind(LayoutKind::kMiddleOut);
                fInstanceAttribs.emplace_back("p01", kFloat4_GrVertexAttribType,
                                              SkSLType::kFloat4);
                fInstanceAttribs.emplace_back("p23", kFloat4_GrVertexAttribType,
                                              SkSLType::kFloat4);
                if (fAttribs & PatchAttribs::kFanPoint) {
                    fInstanceAttribs.emplace_back("fanPointAttrib",
                                                  kFloat2_GrVertexAttribType,
                                                  SkSLType::kFloat2);
                }
                if (fAttribs & PatchAttribs::kColor) {
                    fInstanceAttribs.emplace_back("colorAttrib",
                                                  (fAttribs & PatchAttribs::kWideColorIfEnabled)
                                                          ? kFloat4_GrVertexAttribType
                                                          : kUByte4_norm_GrVertexAttribType,
                                                  SkSLType::kHalf4);
                }
                if (fAttribs & PatchAttribs::kExplicitCurveType) {
                    fInstanceAttribs.emplace_back("curveType",
                                                  kFloat_GrVertexAttribType,
                                                  SkSLType::kFloat);
                }
                this->setInstanceAttributesWithImplicitOffsets(fInstanceAttribs.data(),
                                                               fInstanceAttribs.size());
                static const Attribute kVertexAttrib("resolveLevel_and_idx",
                                                     kFloat2_GrVertexAttribType,
                                                     SkSLType::kFloat2);
                this->setVertexAttributesWithImplicitOffsets(&kVertexAttrib, 1);
            }

        private:
            skia_private::STArray<5, Attribute> fInstanceAttribs;
        };

        return arena->make<MiddleOutShader>(viewMatrix, color, attribs);
    }

    static const GrUserStencilSettings* StencilPathSettings(GrFillRule fillRule) {
        constexpr static GrUserStencilSettings kIncrDecrStencil(
            GrUserStencilSettings::StaticInitSeparate<
                0x0000,                                0x0000,
                GrUserStencilTest::kAlwaysIfInClip,    GrUserStencilTest::kAlwaysIfInClip,
                0xffff,                                0xffff,
                GrUserStencilOp::kIncWrap,             GrUserStencilOp::kDecWrap,
                GrUserStencilOp::kKeep,                GrUserStencilOp::kKeep,
                0xffff,                                0xffff>());

        constexpr static GrUserStencilSettings kInvertStencil(
            GrUserStencilSettings::StaticInit<
                0x0000,
                GrUserStencilTest::kAlwaysIfInClip,
                0xffff,
                GrUserStencilOp::kInvert,
                GrUserStencilOp::kKeep,
                0x0001>());

        return (fillRule == GrFillRule::kNonzero) ? &kIncrDecrStencil : &kInvertStencil;
    }

    static const GrUserStencilSettings* TestAndResetStencilSettings(bool isInverseFill = false) {
        constexpr static GrUserStencilSettings kTestAndResetStencil(
            GrUserStencilSettings::StaticInit<
                0x0000,
                GrUserStencilTest::kNotEqual,
                0xffff,
                GrUserStencilOp::kZero,
                GrUserStencilOp::kKeep,
                0xffff>());

        constexpr static GrUserStencilSettings kTestAndResetStencilInverted(
            GrUserStencilSettings::StaticInit<
                0x0000,
                GrUserStencilTest::kEqual,
                0xffff,
                GrUserStencilOp::kKeep,
                GrUserStencilOp::kZero,
                0xffff>());

        return isInverseFill ? &kTestAndResetStencilInverted : &kTestAndResetStencil;
    }

    static const GrPipeline* MakeStencilOnlyPipeline(const ProgramArgs& args,
                                                     GrAAType,
                                                     const GrAppliedHardClip& hardClip,
                                                     GrPipeline::InputFlags flags =
                                                             GrPipeline::InputFlags::kNone) {
        return args.fArena->make<GrPipeline>(hardClip, flags, true);
    }

    PatchAttribs patchAttribs() const { return fAttribs; }

protected:
    GrPathTessellationShader(uint32_t classID,
                             GrPrimitiveType primitiveType,
                             const SkMatrix& viewMatrix,
                             const SkPMColor4f& color,
                             PatchAttribs attribs)
            : GrTessellationShader(classID, primitiveType, viewMatrix, color)
            , fAttribs(attribs) {}

    // Default path tessellation shader implementation that manages a uniform matrix and color.
    class Impl : public ProgramImpl {
    public:
        void onEmitCode(EmitArgs& args, GrGPArgs* gpArgs) final {
            if (args.fShaderCaps && args.fVertBuilder) {
                this->emitVertexCode(*args.fShaderCaps,
                                     args.fGeomProc.cast<GrPathTessellationShader>(),
                                     args.fVertBuilder,
                                     args.fVaryingHandler,
                                     gpArgs);
            }
        }

        void setData(const GrGLSLProgramDataManager&,
                     const GrShaderCaps&,
                     const GrGeometryProcessor&) override {}

    protected:
        inline static const char* kEvalRationalCubicFn = "";

        virtual void emitVertexCode(const GrShaderCaps&,
                                    const GrPathTessellationShader&,
                                    GrGLSLVertexBuilder*,
                                    GrGLSLVaryingHandler*,
                                    GrGPArgs*) = 0;

        GrGLSLUniformHandler::UniformHandle fAffineMatrixUniform;
        GrGLSLUniformHandler::UniformHandle fTranslateUniform;
        GrGLSLUniformHandler::UniformHandle fColorUniform;
        SkString fVaryingColorName;
    };

    const PatchAttribs fAttribs;
};

#endif  // GrPathTessellationShader_DEFINED
