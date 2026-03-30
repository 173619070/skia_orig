#include "SkiaTessPlanVk.h"

#include <cstring>
#include <vector>

namespace skia_port {

namespace {

enum class TessUploadBytesRoute {
    kInvalid,
    kPatch,
    kTriangles,
    kBoundingBox,
};

static void SetError(std::string* error, const char* msg) {
    if (error) {
        *error = msg ? msg : "";
    }
}

static void FlattenTriangleVertices(const MeshData& mesh, std::vector<uint8_t>* out) {
    if (!out) {
        return;
    }
    std::vector<float> flatVertices;
    flatVertices.reserve(mesh.vertices.size() * 2);
    for (const Vec2& vertex : mesh.vertices) {
        flatVertices.push_back(vertex.x);
        flatVertices.push_back(vertex.y);
    }
    out->resize(flatVertices.size() * sizeof(float));
    if (!flatVertices.empty()) {
        std::memcpy(out->data(), flatVertices.data(), out->size());
    }
}

static void ResetUploadBytes(VkTessPassUploadBytes* out,
                             uint32_t vertexStrideBytes,
                             uint32_t instanceStrideBytes) {
    if (!out) {
        return;
    }
    out->vertexBytes.clear();
    out->indexBytes.clear();
    out->instanceBytes.clear();
    out->vertexStrideBytes = vertexStrideBytes;
    out->instanceStrideBytes = instanceStrideBytes;
    out->indexType = VK_INDEX_TYPE_UINT16;
}

static bool BuildPatchPassUploadBytes(const TessPassPlan& pass,
                                      VkTessPassUploadBytes* out,
                                      std::string* error) {
    if (!out) {
        SetError(error, "BuildPatchPassUploadBytes: out is null");
        return false;
    }
    ResetUploadBytes(out,
                     pass.patchBuffer.fixedVertexStrideBytes,
                     pass.patchBuffer.patchStrideBytes);
    out->vertexBytes = pass.patchBuffer.fixedVertexBufferTemplate;
    out->indexBytes = pass.patchBuffer.fixedIndexBufferTemplate;
    out->instanceBytes = pass.patchBuffer.data;
    return true;
}

static bool BuildTrianglePassUploadBytes(const TessPassPlan& pass,
                                         VkTessPassUploadBytes* out,
                                         std::string* error) {
    if (!out) {
        SetError(error, "BuildTrianglePassUploadBytes: out is null");
        return false;
    }
    ResetUploadBytes(out, sizeof(float) * 2, 0);
    FlattenTriangleVertices(pass.triangleMesh, &out->vertexBytes);
    return true;
}

static bool BuildBBoxPassUploadBytes(const TessPassPlan& pass,
                                     VkTessPassUploadBytes* out,
                                     std::string* error) {
    if (!out) {
        SetError(error, "BuildBBoxPassUploadBytes: out is null");
        return false;
    }
    ResetUploadBytes(out,
                     pass.patchBuffer.fixedVertexStrideBytes,
                     pass.instanceBuffer.strideBytes);
    out->vertexBytes = pass.patchBuffer.fixedVertexBufferTemplate;
    out->instanceBytes = pass.instanceBuffer.data;
    return true;
}

static TessUploadBytesRoute ClassifyUploadBytesRoute(TessPlanPassKind kind) {
    switch (kind) {
        case TessPlanPassKind::kStencilCurvePatches:
        case TessPlanPassKind::kStencilWedgePatches:
        case TessPlanPassKind::kCoverHulls:
        case TessPlanPassKind::kStrokePatches:
            return TessUploadBytesRoute::kPatch;
        case TessPlanPassKind::kStencilFanTriangles:
        case TessPlanPassKind::kFillFanTriangles:
            return TessUploadBytesRoute::kTriangles;
        case TessPlanPassKind::kCoverBoundingBoxes:
            return TessUploadBytesRoute::kBoundingBox;
        case TessPlanPassKind::kUnknown:
        default:
            return TessUploadBytesRoute::kInvalid;
    }
}

static bool BuildUploadBytesForRoute(TessUploadBytesRoute route,
                                     const TessPassPlan& pass,
                                     VkTessPassUploadBytes* out,
                                     std::string* error) {
    switch (route) {
        case TessUploadBytesRoute::kPatch:
            return BuildPatchPassUploadBytes(pass, out, error);
        case TessUploadBytesRoute::kTriangles:
            return BuildTrianglePassUploadBytes(pass, out, error);
        case TessUploadBytesRoute::kBoundingBox:
            return BuildBBoxPassUploadBytes(pass, out, error);
        case TessUploadBytesRoute::kInvalid:
        default:
            SetError(error, "BuildTessPassUploadBytes: unsupported pass kind");
            return false;
    }
}

static bool UploadBufferBytes(const VulkanUploadContext& ctx,
                              const std::vector<uint8_t>& bytes,
                              VkBufferUsageFlags usage,
                              VkOwnedBuffer* out,
                              std::string* error) {
    return CreateDeviceLocalBufferWithData(ctx,
                                           bytes.data(),
                                           bytes.size(),
                                           usage,
                                           out,
                                           error);
}

static void FinalizeUploadedPass(const TessPassPlan& pass,
                                 const VkTessPassUploadBytes& bytes,
                                 VkTessPassGpu* out) {
    if (!out) {
        return;
    }
    out->plan = pass;
    out->vertexStrideBytes = bytes.vertexStrideBytes;
    out->instanceStrideBytes = bytes.instanceStrideBytes;
    out->indexType = bytes.indexType;
}

static void DestroyUploadedPassBuffers(const VulkanUploadContext& ctx, VkTessPassGpu* pass) {
    if (!pass) {
        return;
    }
    DestroyOwnedBuffer(ctx, &pass->vertexBuffer);
    DestroyOwnedBuffer(ctx, &pass->indexBuffer);
    DestroyOwnedBuffer(ctx, &pass->instanceBuffer);
}

static bool UploadPassBytes(const VulkanUploadContext& ctx,
                            const TessPassPlan& pass,
                            const VkTessPassUploadBytes& bytes,
                            VkTessPassGpu* out,
                            std::string* error) {
    if (!out) {
        SetError(error, "UploadPassBytes: out is null");
        return false;
    }
    if (!UploadBufferBytes(ctx,
                           bytes.vertexBytes,
                           VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                           &out->vertexBuffer,
                           error) ||
        !UploadBufferBytes(ctx,
                           bytes.indexBytes,
                           VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                           &out->indexBuffer,
                           error) ||
        !UploadBufferBytes(ctx,
                           bytes.instanceBytes,
                           VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                           &out->instanceBuffer,
                           error)) {
        return false;
    }

    FinalizeUploadedPass(pass, bytes, out);
    return true;
}

static bool UploadTessPassToGpu(const VulkanUploadContext& ctx,
                                const TessPassPlan& pass,
                                VkTessPassGpu* out,
                                std::string* error) {
    VkTessPassUploadBytes bytes;
    if (!BuildTessPassUploadBytes(pass, &bytes, error)) {
        return false;
    }
    if (!UploadPassBytes(ctx, pass, bytes, out, error)) {
        DestroyUploadedPassBuffers(ctx, out);
        return false;
    }
    return true;
}

static void DestroyUploadedShapePasses(const VulkanUploadContext& ctx, VkTessShapeGpu* shape) {
    if (!shape) {
        return;
    }
    for (VkTessPassGpu& pass : shape->passes) {
        DestroyUploadedPassBuffers(ctx, &pass);
    }
    shape->passes.clear();
}

}  // namespace

bool BuildTessPassUploadBytes(const TessPassPlan& pass,
                              VkTessPassUploadBytes* out,
                              std::string* error) {
    if (!out) {
        SetError(error, "BuildTessPassUploadBytes: out is null");
        return false;
    }
    *out = {};
    const TessUploadBytesRoute route = ClassifyUploadBytesRoute(pass.kind);
    return BuildUploadBytesForRoute(route, pass, out, error);
}

bool UploadTessCapturePlanToGpu(const VulkanUploadContext& ctx,
                                const TessCapturePlan& plan,
                                VkTessShapeGpu* out,
                                std::string* error) {
    if (!out) {
        SetError(error, "UploadTessCapturePlanToGpu: out is null");
        return false;
    }

    DestroyTessCapturePlanGpu(ctx, out);
    out->plan = plan;
    out->passes.clear();
    out->passes.reserve(plan.passes.size());

    for (const TessPassPlan& pass : plan.passes) {
        VkTessPassGpu uploadedPass{};
        if (!UploadTessPassToGpu(ctx, pass, &uploadedPass, error)) {
            DestroyTessCapturePlanGpu(ctx, out);
            return false;
        }
        out->passes.push_back(std::move(uploadedPass));
    }

    return true;
}

void DestroyTessCapturePlanGpu(const VulkanUploadContext& ctx, VkTessShapeGpu* shape) {
    if (!shape) {
        return;
    }
    DestroyUploadedShapePasses(ctx, shape);
    shape->plan = {};
}

}  // namespace skia_port
