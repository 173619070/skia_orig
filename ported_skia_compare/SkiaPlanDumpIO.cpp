#include "SkiaPlanDumpIO.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

namespace skia_port {

namespace {

constexpr std::array<char, 8> kMagic = {'S', 'K', 'P', 'L', 'A', 'N', '0', '1'};
constexpr uint32_t kVersion = 6;
constexpr size_t kCompareChunkSize = 64 * 1024;

static_assert(sizeof(float) == 4, "Plan dump expects 32-bit float.");

static void set_error(std::string* error, const std::string& text) {
    if (error) {
        *error = text;
    }
}

static bool write_bytes(std::ofstream* out, const void* data, size_t size, std::string* error) {
    if (!out || !out->good()) {
        set_error(error, "invalid output stream");
        return false;
    }
    if (size == 0) {
        return true;
    }
    out->write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
    if (!out->good()) {
        set_error(error, "failed to write dump bytes");
        return false;
    }
    return true;
}

static bool read_bytes(std::ifstream* in, void* data, size_t size, std::string* error) {
    if (!in || !in->good()) {
        set_error(error, "invalid input stream");
        return false;
    }
    if (size == 0) {
        return true;
    }
    in->read(static_cast<char*>(data), static_cast<std::streamsize>(size));
    if (in->gcount() != static_cast<std::streamsize>(size)) {
        set_error(error, "unexpected EOF while reading dump");
        return false;
    }
    return true;
}

template <typename T>
static bool write_scalar(std::ofstream* out, const T& value, std::string* error) {
    return write_bytes(out, &value, sizeof(T), error);
}

template <typename T>
static bool read_scalar(std::ifstream* in, T* value, std::string* error) {
    return read_bytes(in, value, sizeof(T), error);
}

static bool write_u8(std::ofstream* out, uint8_t value, std::string* error) {
    return write_scalar<uint8_t>(out, value, error);
}

static bool write_u32(std::ofstream* out, uint32_t value, std::string* error) {
    return write_scalar<uint32_t>(out, value, error);
}

static bool write_i32(std::ofstream* out, int32_t value, std::string* error) {
    return write_scalar<int32_t>(out, value, error);
}

static bool write_f32(std::ofstream* out, float value, std::string* error) {
    return write_scalar<float>(out, value, error);
}

static bool read_u8(std::ifstream* in, uint8_t* value, std::string* error) {
    return read_scalar<uint8_t>(in, value, error);
}

static bool read_u32(std::ifstream* in, uint32_t* value, std::string* error) {
    return read_scalar<uint32_t>(in, value, error);
}

static bool read_i32(std::ifstream* in, int32_t* value, std::string* error) {
    return read_scalar<int32_t>(in, value, error);
}

static bool read_f32(std::ifstream* in, float* value, std::string* error) {
    return read_scalar<float>(in, value, error);
}

template <typename T>
static bool checked_u32_size(size_t size, const char* what, std::string* error) {
    if (size > static_cast<size_t>(std::numeric_limits<uint32_t>::max())) {
        set_error(error, std::string("too many items in ") + what);
        return false;
    }
    return true;
}

static bool write_bool(std::ofstream* out, bool value, std::string* error) {
    return write_u8(out, value ? 1u : 0u, error);
}

static bool read_bool(std::ifstream* in, bool* value, std::string* error) {
    uint8_t raw = 0;
    if (!read_u8(in, &raw, error)) {
        return false;
    }
    *value = (raw != 0);
    return true;
}

static bool write_string(std::ofstream* out, const std::string& value, std::string* error) {
    if (!checked_u32_size<char>(value.size(), "string", error)) {
        return false;
    }
    return write_u32(out, static_cast<uint32_t>(value.size()), error) &&
           write_bytes(out, value.data(), value.size(), error);
}

static bool read_string(std::ifstream* in, std::string* value, std::string* error) {
    if (!value) {
        set_error(error, "read_string: value is null");
        return false;
    }
    uint32_t size = 0;
    if (!read_u32(in, &size, error)) {
        return false;
    }
    value->assign(size, '\0');
    return read_bytes(in, value->data(), value->size(), error);
}

template <typename EnumT>
static bool write_enum(std::ofstream* out, EnumT value, std::string* error) {
    return write_u32(out, static_cast<uint32_t>(value), error);
}

template <typename EnumT>
static bool read_enum(std::ifstream* in, EnumT* value, std::string* error) {
    uint32_t raw = 0;
    if (!read_u32(in, &raw, error)) {
        return false;
    }
    *value = static_cast<EnumT>(raw);
    return true;
}

static bool write_vec2(std::ofstream* out, const Vec2& value, std::string* error) {
    return write_f32(out, value.x, error) && write_f32(out, value.y, error);
}

static bool read_vec2(std::ifstream* in, Vec2* value, std::string* error) {
    return read_f32(in, &value->x, error) && read_f32(in, &value->y, error);
}

static bool write_mat3(std::ofstream* out, const Mat3& value, std::string* error) {
    for (float element : value.v) {
        if (!write_f32(out, element, error)) {
            return false;
        }
    }
    return true;
}

static bool read_mat3(std::ifstream* in, Mat3* value, std::string* error) {
    for (float& element : value->v) {
        if (!read_f32(in, &element, error)) {
            return false;
        }
    }
    return true;
}

static bool write_rectf(std::ofstream* out, const RectF& value, std::string* error) {
    return write_f32(out, value.left, error) &&
           write_f32(out, value.top, error) &&
           write_f32(out, value.right, error) &&
           write_f32(out, value.bottom, error);
}

static bool read_rectf(std::ifstream* in, RectF* value, std::string* error) {
    return read_f32(in, &value->left, error) &&
           read_f32(in, &value->top, error) &&
           read_f32(in, &value->right, error) &&
           read_f32(in, &value->bottom, error);
}

static bool write_input_path_info(std::ofstream* out,
                                  const TessInputPathInfo& info,
                                  std::string* error) {
    if (!write_u32(out, info.fillType, error) ||
        !write_bool(out, info.inverseFill, error) ||
        !write_bool(out, info.isFinite, error) ||
        !write_bool(out, info.isVolatile, error) ||
        !write_bool(out, info.isLastContourClosed, error) ||
        !write_bool(out, info.isLine, error) ||
        !write_bool(out, info.isRect, error) ||
        !write_bool(out, info.rectClosed, error) ||
        !write_u32(out, info.rectDirection, error) ||
        !write_bool(out, info.isOval, error) ||
        !write_bool(out, info.isRRect, error) ||
        !write_u32(out, info.rrectType, error) ||
        !write_u32(out, info.segmentMask, error) ||
        !write_u32(out, info.verbCount, error) ||
        !write_u32(out, info.pointCount, error) ||
        !write_u32(out, info.conicWeightCount, error) ||
        !write_rectf(out, info.bounds, error) ||
        !write_rectf(out, info.tightBounds, error) ||
        !write_rectf(out, info.rectBounds, error) ||
        !write_rectf(out, info.ovalBounds, error) ||
        !write_rectf(out, info.rrectBounds, error)) {
        return false;
    }
    for (const Vec2& point : info.linePoints) {
        if (!write_vec2(out, point, error)) {
            return false;
        }
    }
    for (const Vec2& radius : info.rrectRadii) {
        if (!write_vec2(out, radius, error)) {
            return false;
        }
    }
    return true;
}

static bool read_input_path_info(std::ifstream* in,
                                 TessInputPathInfo* info,
                                 std::string* error) {
    if (!read_u32(in, &info->fillType, error) ||
        !read_bool(in, &info->inverseFill, error) ||
        !read_bool(in, &info->isFinite, error) ||
        !read_bool(in, &info->isVolatile, error) ||
        !read_bool(in, &info->isLastContourClosed, error) ||
        !read_bool(in, &info->isLine, error) ||
        !read_bool(in, &info->isRect, error) ||
        !read_bool(in, &info->rectClosed, error) ||
        !read_u32(in, &info->rectDirection, error) ||
        !read_bool(in, &info->isOval, error) ||
        !read_bool(in, &info->isRRect, error) ||
        !read_u32(in, &info->rrectType, error) ||
        !read_u32(in, &info->segmentMask, error) ||
        !read_u32(in, &info->verbCount, error) ||
        !read_u32(in, &info->pointCount, error) ||
        !read_u32(in, &info->conicWeightCount, error) ||
        !read_rectf(in, &info->bounds, error) ||
        !read_rectf(in, &info->tightBounds, error) ||
        !read_rectf(in, &info->rectBounds, error) ||
        !read_rectf(in, &info->ovalBounds, error) ||
        !read_rectf(in, &info->rrectBounds, error)) {
        return false;
    }
    for (Vec2& point : info->linePoints) {
        if (!read_vec2(in, &point, error)) {
            return false;
        }
    }
    for (Vec2& radius : info->rrectRadii) {
        if (!read_vec2(in, &radius, error)) {
            return false;
        }
    }
    return true;
}

static bool write_node_style_info(std::ofstream* out,
                                  const TessNodeStyleInfo& info,
                                  std::string* error) {
    if (!checked_u32_size<float>(info.dashArray.size(), "nodeStyle.dashArray", error) ||
        !write_enum(out, info.fillRule, error) ||
        !write_f32(out, info.strokeWidth, error) ||
        !write_f32(out, info.strokeMiterLimit, error) ||
        !write_enum(out, info.strokeCap, error) ||
        !write_enum(out, info.strokeJoin, error) ||
        !write_f32(out, info.dashOffset, error) ||
        !write_u32(out, static_cast<uint32_t>(info.dashArray.size()), error)) {
        return false;
    }
    for (float dash : info.dashArray) {
        if (!write_f32(out, dash, error)) {
            return false;
        }
    }
    return true;
}

static bool write_node_paint_info(std::ofstream* out,
                                  const TessNodePaintInfo& info,
                                  std::string* error) {
    if (!write_mat3(out, info.nodeTransform, error)) {
        return false;
    }
    for (float value : info.currentColor) {
        if (!write_f32(out, value, error)) {
            return false;
        }
    }
    for (float value : info.resolvedColor) {
        if (!write_f32(out, value, error)) {
            return false;
        }
    }
    return write_f32(out, info.opacity, error) &&
           write_f32(out, info.fillOpacity, error) &&
           write_f32(out, info.strokeOpacity, error);
}

static bool read_node_style_info(std::ifstream* in,
                                 TessNodeStyleInfo* info,
                                 std::string* error) {
    uint32_t dashCount = 0;
    if (!read_enum(in, &info->fillRule, error) ||
        !read_f32(in, &info->strokeWidth, error) ||
        !read_f32(in, &info->strokeMiterLimit, error) ||
        !read_enum(in, &info->strokeCap, error) ||
        !read_enum(in, &info->strokeJoin, error) ||
        !read_f32(in, &info->dashOffset, error) ||
        !read_u32(in, &dashCount, error)) {
        return false;
    }
    info->dashArray.resize(dashCount);
    for (float& dash : info->dashArray) {
        if (!read_f32(in, &dash, error)) {
            return false;
        }
    }
    return true;
}

static bool read_node_paint_info(std::ifstream* in,
                                 TessNodePaintInfo* info,
                                 std::string* error) {
    if (!read_mat3(in, &info->nodeTransform, error)) {
        return false;
    }
    for (float& value : info->currentColor) {
        if (!read_f32(in, &value, error)) {
            return false;
        }
    }
    for (float& value : info->resolvedColor) {
        if (!read_f32(in, &value, error)) {
            return false;
        }
    }
    return read_f32(in, &info->opacity, error) &&
           read_f32(in, &info->fillOpacity, error) &&
           read_f32(in, &info->strokeOpacity, error);
}

static bool write_patch_buffer(std::ofstream* out,
                               const PatchBufferData& patch,
                               std::string* error) {
    if (!checked_u32_size<PatchBufferData::Chunk>(patch.chunks.size(), "patch.chunks", error) ||
        !checked_u32_size<uint8_t>(patch.data.size(), "patch.data", error) ||
        !checked_u32_size<uint8_t>(patch.fixedVertexBufferTemplate.size(),
                                   "patch.fixedVertexBufferTemplate",
                                   error) ||
        !checked_u32_size<uint8_t>(patch.fixedIndexBufferTemplate.size(),
                                   "patch.fixedIndexBufferTemplate",
                                   error)) {
        return false;
    }

    if (!write_u32(out, patch.patchStrideBytes, error) ||
        !write_u32(out, patch.patchCount, error) ||
        !write_u32(out, patch.attribMask, error) ||
        !write_u32(out, patch.preallocPatchCount, error) ||
        !write_i32(out, patch.requiredResolveLevel, error) ||
        !write_i32(out, patch.maxFixedCountVertexCount, error) ||
        !write_u32(out, patch.fixedVertexStrideBytes, error) ||
        !write_u32(out, patch.fixedVertexCount, error) ||
        !write_u32(out, patch.fixedIndexCount, error) ||
        !write_u32(out, static_cast<uint32_t>(patch.chunks.size()), error) ||
        !write_u32(out, static_cast<uint32_t>(patch.data.size()), error) ||
        !write_u32(out, static_cast<uint32_t>(patch.fixedVertexBufferTemplate.size()), error) ||
        !write_u32(out, static_cast<uint32_t>(patch.fixedIndexBufferTemplate.size()), error)) {
        return false;
    }

    for (const PatchBufferData::Chunk& chunk : patch.chunks) {
        if (!write_u32(out, chunk.basePatch, error) ||
            !write_u32(out, chunk.patchCount, error) ||
            !write_u32(out, chunk.byteOffset, error) ||
            !write_u32(out, chunk.byteSize, error)) {
            return false;
        }
    }

    return write_bytes(out, patch.data.data(), patch.data.size(), error) &&
           write_bytes(out,
                       patch.fixedVertexBufferTemplate.data(),
                       patch.fixedVertexBufferTemplate.size(),
                       error) &&
           write_bytes(out,
                       patch.fixedIndexBufferTemplate.data(),
                       patch.fixedIndexBufferTemplate.size(),
                       error);
}

static bool read_patch_buffer(std::ifstream* in, PatchBufferData* patch, std::string* error) {
    uint32_t chunkCount = 0;
    uint32_t dataSize = 0;
    uint32_t fixedVBSize = 0;
    uint32_t fixedIBSize = 0;
    int32_t requiredResolveLevel = 0;
    int32_t maxFixedCountVertexCount = 0;

    if (!read_u32(in, &patch->patchStrideBytes, error) ||
        !read_u32(in, &patch->patchCount, error) ||
        !read_u32(in, &patch->attribMask, error) ||
        !read_u32(in, &patch->preallocPatchCount, error) ||
        !read_i32(in, &requiredResolveLevel, error) ||
        !read_i32(in, &maxFixedCountVertexCount, error) ||
        !read_u32(in, &patch->fixedVertexStrideBytes, error) ||
        !read_u32(in, &patch->fixedVertexCount, error) ||
        !read_u32(in, &patch->fixedIndexCount, error) ||
        !read_u32(in, &chunkCount, error) ||
        !read_u32(in, &dataSize, error) ||
        !read_u32(in, &fixedVBSize, error) ||
        !read_u32(in, &fixedIBSize, error)) {
        return false;
    }

    patch->requiredResolveLevel = requiredResolveLevel;
    patch->maxFixedCountVertexCount = maxFixedCountVertexCount;
    patch->chunks.resize(chunkCount);
    for (uint32_t i = 0; i < chunkCount; ++i) {
        if (!read_u32(in, &patch->chunks[i].basePatch, error) ||
            !read_u32(in, &patch->chunks[i].patchCount, error) ||
            !read_u32(in, &patch->chunks[i].byteOffset, error) ||
            !read_u32(in, &patch->chunks[i].byteSize, error)) {
            return false;
        }
    }

    patch->data.resize(dataSize);
    patch->fixedVertexBufferTemplate.resize(fixedVBSize);
    patch->fixedIndexBufferTemplate.resize(fixedIBSize);
    return read_bytes(in, patch->data.data(), patch->data.size(), error) &&
           read_bytes(in,
                      patch->fixedVertexBufferTemplate.data(),
                      patch->fixedVertexBufferTemplate.size(),
                      error) &&
           read_bytes(in,
                      patch->fixedIndexBufferTemplate.data(),
                      patch->fixedIndexBufferTemplate.size(),
                      error);
}

static bool write_mesh(std::ofstream* out, const MeshData& mesh, std::string* error) {
    if (!checked_u32_size<Vec2>(mesh.vertices.size(), "mesh.vertices", error) ||
        !checked_u32_size<uint32_t>(mesh.indices.size(), "mesh.indices", error)) {
        return false;
    }
    if (!write_u32(out, static_cast<uint32_t>(mesh.vertices.size()), error) ||
        !write_u32(out, static_cast<uint32_t>(mesh.indices.size()), error)) {
        return false;
    }
    for (const Vec2& v : mesh.vertices) {
        if (!write_vec2(out, v, error)) {
            return false;
        }
    }
    for (uint32_t index : mesh.indices) {
        if (!write_u32(out, index, error)) {
            return false;
        }
    }
    return true;
}

static bool read_mesh(std::ifstream* in, MeshData* mesh, std::string* error) {
    uint32_t vertexCount = 0;
    uint32_t indexCount = 0;
    if (!read_u32(in, &vertexCount, error) || !read_u32(in, &indexCount, error)) {
        return false;
    }
    mesh->vertices.resize(vertexCount);
    mesh->indices.resize(indexCount);
    for (Vec2& v : mesh->vertices) {
        if (!read_vec2(in, &v, error)) {
            return false;
        }
    }
    for (uint32_t& index : mesh->indices) {
        if (!read_u32(in, &index, error)) {
            return false;
        }
    }
    return true;
}

static bool write_instance_buffer(std::ofstream* out,
                                  const TessInstanceBufferData& buffer,
                                  std::string* error) {
    if (!checked_u32_size<uint8_t>(buffer.data.size(), "instanceBuffer.data", error)) {
        return false;
    }
    return write_u32(out, buffer.strideBytes, error) &&
           write_u32(out, buffer.instanceCount, error) &&
           write_u32(out, static_cast<uint32_t>(buffer.data.size()), error) &&
           write_bytes(out, buffer.data.data(), buffer.data.size(), error);
}

static bool read_instance_buffer(std::ifstream* in,
                                 TessInstanceBufferData* buffer,
                                 std::string* error) {
    uint32_t dataSize = 0;
    if (!read_u32(in, &buffer->strideBytes, error) ||
        !read_u32(in, &buffer->instanceCount, error) ||
        !read_u32(in, &dataSize, error)) {
        return false;
    }
    buffer->data.resize(dataSize);
    return read_bytes(in, buffer->data.data(), buffer->data.size(), error);
}

static bool write_stencil_settings(std::ofstream* out,
                                   const TessStencilSettingsInfo& info,
                                   std::string* error) {
    auto write_face = [&](const TessStencilFaceInfo& face) {
        return write_u32(out, face.ref, error) &&
               write_enum(out, face.test, error) &&
               write_u32(out, face.testMask, error) &&
               write_enum(out, face.passOp, error) &&
               write_enum(out, face.failOp, error) &&
               write_u32(out, face.writeMask, error);
    };
    return write_enum(out, info.kind, error) &&
           write_bool(out, info.usesStencil, error) &&
           write_bool(out, info.testsStencil, error) &&
           write_bool(out, info.writesStencil, error) &&
           write_bool(out, info.resetsStencil, error) &&
           write_bool(out, info.usesClipBit, error) &&
           write_bool(out, info.twoSided, error) &&
           write_face(info.front) &&
           write_face(info.back);
}

static bool read_stencil_settings(std::ifstream* in,
                                  TessStencilSettingsInfo* info,
                                  std::string* error) {
    auto read_face = [&](TessStencilFaceInfo* face) {
        uint32_t ref = 0;
        uint32_t testMask = 0;
        uint32_t writeMask = 0;
        if (!read_u32(in, &ref, error) ||
            !read_enum(in, &face->test, error) ||
            !read_u32(in, &testMask, error) ||
            !read_enum(in, &face->passOp, error) ||
            !read_enum(in, &face->failOp, error) ||
            !read_u32(in, &writeMask, error)) {
            return false;
        }
        face->ref = static_cast<uint16_t>(ref);
        face->testMask = static_cast<uint16_t>(testMask);
        face->writeMask = static_cast<uint16_t>(writeMask);
        return true;
    };
    return read_enum(in, &info->kind, error) &&
           read_bool(in, &info->usesStencil, error) &&
           read_bool(in, &info->testsStencil, error) &&
           read_bool(in, &info->writesStencil, error) &&
           read_bool(in, &info->resetsStencil, error) &&
           read_bool(in, &info->usesClipBit, error) &&
           read_bool(in, &info->twoSided, error) &&
           read_face(&info->front) &&
           read_face(&info->back);
}

static bool write_layout(std::ofstream* out,
                         const TessPrimitiveProcessorLayout& layout,
                         std::string* error) {
    return write_enum(out, layout.kind, error) &&
           write_u32(out, layout.vertexStrideBytes, error) &&
           write_u32(out, layout.instanceStrideBytes, error) &&
           write_u32(out, layout.vertexAttributeCount, error) &&
           write_u32(out, layout.instanceAttributeCount, error) &&
           write_bool(out, layout.hasVertexAttributes, error) &&
           write_bool(out, layout.hasInstanceAttributes, error) &&
           write_bool(out, layout.usesVertexID, error);
}

static bool read_layout(std::ifstream* in,
                        TessPrimitiveProcessorLayout* layout,
                        std::string* error) {
    return read_enum(in, &layout->kind, error) &&
           read_u32(in, &layout->vertexStrideBytes, error) &&
           read_u32(in, &layout->instanceStrideBytes, error) &&
           read_u32(in, &layout->vertexAttributeCount, error) &&
           read_u32(in, &layout->instanceAttributeCount, error) &&
           read_bool(in, &layout->hasVertexAttributes, error) &&
           read_bool(in, &layout->hasInstanceAttributes, error) &&
           read_bool(in, &layout->usesVertexID, error);
}

static bool write_program_info(std::ofstream* out,
                               const TessProgramInfo& info,
                               std::string* error) {
    return write_enum(out, info.kind, error) &&
           write_enum(out, info.primitiveType, error) &&
           write_u32(out, info.numSamples, error) &&
           write_stencil_settings(out, info.stencilSettings, error) &&
           write_layout(out, info.layout, error) &&
           write_u32(out, info.patchAttribMask, error) &&
           write_bool(out, info.usesVertexID, error) &&
           write_bool(out, info.hasStencilClip, error) &&
           write_bool(out, info.wireframe, error) &&
           write_bool(out, info.stencilOnly, error) &&
           write_bool(out, info.stroke.enabled, error) &&
           write_bool(out, info.stroke.hasDynamicStroke, error) &&
           write_bool(out, info.stroke.hairline, error) &&
           write_f32(out, info.stroke.numRadialSegmentsPerRadian, error) &&
           write_f32(out, info.stroke.joinType, error) &&
           write_f32(out, info.stroke.strokeRadius, error);
}

static bool read_program_info(std::ifstream* in,
                              uint32_t version,
                              TessProgramInfo* info,
                              std::string* error) {
    if (!read_enum(in, &info->kind, error) ||
        !read_enum(in, &info->primitiveType, error)) {
        return false;
    }
    info->numSamples = 1;
    if (version >= 2 && !read_u32(in, &info->numSamples, error)) {
        return false;
    }
    return read_stencil_settings(in, &info->stencilSettings, error) &&
           read_layout(in, &info->layout, error) &&
           read_u32(in, &info->patchAttribMask, error) &&
           read_bool(in, &info->usesVertexID, error) &&
           read_bool(in, &info->hasStencilClip, error) &&
           read_bool(in, &info->wireframe, error) &&
           read_bool(in, &info->stencilOnly, error) &&
           read_bool(in, &info->stroke.enabled, error) &&
           read_bool(in, &info->stroke.hasDynamicStroke, error) &&
           read_bool(in, &info->stroke.hairline, error) &&
           read_f32(in, &info->stroke.numRadialSegmentsPerRadian, error) &&
           read_f32(in, &info->stroke.joinType, error) &&
           read_f32(in, &info->stroke.strokeRadius, error);
}

static bool read_draw_command(std::ifstream* in,
                              TessDrawCommand* command,
                              std::string* error);

static bool read_pass_plan(std::ifstream* in,
                           uint32_t version,
                           TessPassPlan* pass,
                           std::string* error) {
    uint32_t drawCommandCount = 0;
    if (!read_enum(in, &pass->kind, error) ||
        !read_program_info(in, version, &pass->programInfo, error) ||
        !read_mat3(in, &pass->shaderMatrix, error) ||
        !read_patch_buffer(in, &pass->patchBuffer, error) ||
        !read_mesh(in, &pass->triangleMesh, error) ||
        !read_instance_buffer(in, &pass->instanceBuffer, error) ||
        !read_u32(in, &drawCommandCount, error)) {
        return false;
    }
    pass->drawCommands.resize(drawCommandCount);
    for (TessDrawCommand& command : pass->drawCommands) {
        if (!read_draw_command(in, &command, error)) {
            return false;
        }
    }
    if (version >= 3) {
        if (!read_string(in, &pass->debugName, error)) {
            return false;
        }
    } else {
        pass->debugName.clear();
    }
    return true;
}

static bool read_plan(std::ifstream* in,
                      uint32_t version,
                      TessCapturePlan* plan,
                      std::string* error) {
    uint32_t passCount = 0;
    if (!read_enum(in, &plan->opKind, error) ||
        !read_bool(in, &plan->usedOriginalSkiaCore, error) ||
        !read_bool(in, &plan->complete, error) ||
        !read_u32(in, &passCount, error)) {
        return false;
    }
    for (float& component : plan->color) {
        if (!read_f32(in, &component, error)) {
            return false;
        }
    }
    if (version >= 3) {
        if (!read_string(in, &plan->node.nodeTag, error) ||
            !read_string(in, &plan->node.nodeId, error) ||
            !read_u32(in, &plan->node.nodeIndex, error) ||
            !read_u32(in, &plan->node.contourIndex, error)) {
            return false;
        }
    } else {
        plan->node = {};
    }
    if (version >= 4) {
        if (!read_input_path_info(in, &plan->inputPath, error)) {
            return false;
        }
    } else {
        plan->inputPath = {};
    }
    if (version >= 5) {
        if (!read_node_style_info(in, &plan->nodeStyle, error)) {
            return false;
        }
    } else {
        plan->nodeStyle = {};
    }
    if (version >= 6) {
        if (!read_node_paint_info(in, &plan->nodePaint, error)) {
            return false;
        }
    } else {
        plan->nodePaint = {};
    }
    plan->passes.resize(passCount);
    for (TessPassPlan& pass : plan->passes) {
        if (!read_pass_plan(in, version, &pass, error)) {
            return false;
        }
    }
    return true;
}

static bool write_draw_command(std::ofstream* out,
                               const TessDrawCommand& command,
                               std::string* error) {
    return write_enum(out, command.kind, error) &&
           write_u32(out, command.elementCount, error) &&
           write_u32(out, command.baseIndex, error) &&
           write_u32(out, command.instanceCount, error) &&
           write_u32(out, command.baseInstance, error) &&
           write_u32(out, command.baseVertex, error) &&
           write_u32(out, command.boundIndexBufferBytes, error) &&
           write_u32(out, command.boundInstanceBufferBytes, error) &&
           write_u32(out, command.boundVertexBufferBytes, error);
}

static bool read_draw_command(std::ifstream* in,
                              TessDrawCommand* command,
                              std::string* error) {
    return read_enum(in, &command->kind, error) &&
           read_u32(in, &command->elementCount, error) &&
           read_u32(in, &command->baseIndex, error) &&
           read_u32(in, &command->instanceCount, error) &&
           read_u32(in, &command->baseInstance, error) &&
           read_u32(in, &command->baseVertex, error) &&
           read_u32(in, &command->boundIndexBufferBytes, error) &&
           read_u32(in, &command->boundInstanceBufferBytes, error) &&
           read_u32(in, &command->boundVertexBufferBytes, error);
}

static bool write_pass_plan(std::ofstream* out,
                            const TessPassPlan& pass,
                            std::string* error) {
    if (!checked_u32_size<TessDrawCommand>(pass.drawCommands.size(), "pass.drawCommands", error)) {
        return false;
    }

    if (!write_enum(out, pass.kind, error) ||
        !write_program_info(out, pass.programInfo, error) ||
        !write_mat3(out, pass.shaderMatrix, error) ||
        !write_patch_buffer(out, pass.patchBuffer, error) ||
        !write_mesh(out, pass.triangleMesh, error) ||
        !write_instance_buffer(out, pass.instanceBuffer, error) ||
        !write_u32(out, static_cast<uint32_t>(pass.drawCommands.size()), error)) {
        return false;
    }

    for (const TessDrawCommand& command : pass.drawCommands) {
        if (!write_draw_command(out, command, error)) {
            return false;
        }
    }
    if (!write_string(out, pass.debugName, error)) {
        return false;
    }
    return true;
}

static bool write_plan(std::ofstream* out, const TessCapturePlan& plan, std::string* error) {
    if (!checked_u32_size<TessPassPlan>(plan.passes.size(), "plan.passes", error)) {
        return false;
    }

    if (!write_enum(out, plan.opKind, error) ||
        !write_bool(out, plan.usedOriginalSkiaCore, error) ||
        !write_bool(out, plan.complete, error) ||
        !write_u32(out, static_cast<uint32_t>(plan.passes.size()), error)) {
        return false;
    }

    for (float component : plan.color) {
        if (!write_f32(out, component, error)) {
            return false;
        }
    }
    if (!write_string(out, plan.node.nodeTag, error) ||
        !write_string(out, plan.node.nodeId, error) ||
        !write_u32(out, plan.node.nodeIndex, error) ||
        !write_u32(out, plan.node.contourIndex, error) ||
        !write_input_path_info(out, plan.inputPath, error) ||
        !write_node_style_info(out, plan.nodeStyle, error) ||
        !write_node_paint_info(out, plan.nodePaint, error)) {
        return false;
    }

    for (const TessPassPlan& pass : plan.passes) {
        if (!write_pass_plan(out, pass, error)) {
            return false;
        }
    }
    return true;
}

}  // namespace

bool WritePlanDumpFile(const std::string& dumpPath,
                       const std::vector<TessCapturePlan>& plans,
                       std::string* error) {
    if (!checked_u32_size<TessCapturePlan>(plans.size(), "plans", error)) {
        return false;
    }

    std::ofstream out(dumpPath, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        set_error(error, "failed to open dump file for writing: " + dumpPath);
        return false;
    }

    if (!write_bytes(&out, kMagic.data(), kMagic.size(), error) ||
        !write_u32(&out, kVersion, error) ||
        !write_u32(&out, static_cast<uint32_t>(plans.size()), error)) {
        return false;
    }

    for (const TessCapturePlan& plan : plans) {
        if (!write_plan(&out, plan, error)) {
            return false;
        }
    }

    if (!out.good()) {
        set_error(error, "failed to finalize dump file: " + dumpPath);
        return false;
    }
    return true;
}

bool ReadPlanDumpFile(const std::string& dumpPath,
                      std::vector<TessCapturePlan>* outPlans,
                      std::string* error) {
    if (!outPlans) {
        set_error(error, "outPlans is null");
        return false;
    }

    std::ifstream in(dumpPath, std::ios::binary);
    if (!in.is_open()) {
        set_error(error, "failed to open dump file for reading: " + dumpPath);
        return false;
    }

    std::array<char, kMagic.size()> magic = {};
    if (!read_bytes(&in, magic.data(), magic.size(), error)) {
        return false;
    }
    if (magic != kMagic) {
        set_error(error, "invalid plan dump magic");
        return false;
    }

    uint32_t version = 0;
    if (!read_u32(&in, &version, error)) {
        return false;
    }
    if (version < 1 || version > kVersion) {
        set_error(error, "unsupported plan dump version");
        return false;
    }

    uint32_t planCount = 0;
    if (!read_u32(&in, &planCount, error)) {
        return false;
    }

    outPlans->clear();
    outPlans->resize(planCount);
    for (TessCapturePlan& plan : *outPlans) {
        if (!read_plan(&in, version, &plan, error)) {
            return false;
        }
    }
    return true;
}

bool CompareBinaryFiles(const std::string& lhsPath,
                        const std::string& rhsPath,
                        bool* outEqual,
                        uint64_t* outFirstDiffOffset,
                        uint64_t* outLhsSize,
                        uint64_t* outRhsSize,
                        std::string* error) {
    if (!outEqual) {
        set_error(error, "outEqual is null");
        return false;
    }

    std::ifstream lhs(lhsPath, std::ios::binary);
    if (!lhs.is_open()) {
        set_error(error, "failed to open lhs file: " + lhsPath);
        return false;
    }
    std::ifstream rhs(rhsPath, std::ios::binary);
    if (!rhs.is_open()) {
        set_error(error, "failed to open rhs file: " + rhsPath);
        return false;
    }

    lhs.seekg(0, std::ios::end);
    rhs.seekg(0, std::ios::end);
    const uint64_t lhsSize =
            static_cast<uint64_t>(std::max<std::streamoff>(lhs.tellg(), std::streamoff{0}));
    const uint64_t rhsSize =
            static_cast<uint64_t>(std::max<std::streamoff>(rhs.tellg(), std::streamoff{0}));
    lhs.seekg(0, std::ios::beg);
    rhs.seekg(0, std::ios::beg);

    if (outLhsSize) {
        *outLhsSize = lhsSize;
    }
    if (outRhsSize) {
        *outRhsSize = rhsSize;
    }

    std::vector<uint8_t> lhsBuf(kCompareChunkSize);
    std::vector<uint8_t> rhsBuf(kCompareChunkSize);
    uint64_t offset = 0;
    const uint64_t compareBytes = std::min(lhsSize, rhsSize);
    while (offset < compareBytes) {
        const size_t chunkSize = static_cast<size_t>(
                std::min<uint64_t>(kCompareChunkSize, compareBytes - offset));
        if (!read_bytes(&lhs, lhsBuf.data(), chunkSize, error) ||
            !read_bytes(&rhs, rhsBuf.data(), chunkSize, error)) {
            return false;
        }
        for (size_t i = 0; i < chunkSize; ++i) {
            if (lhsBuf[i] != rhsBuf[i]) {
                *outEqual = false;
                if (outFirstDiffOffset) {
                    *outFirstDiffOffset = offset + i;
                }
                return true;
            }
        }
        offset += chunkSize;
    }

    *outEqual = (lhsSize == rhsSize);
    if (!*outEqual && outFirstDiffOffset) {
        *outFirstDiffOffset = compareBytes;
    }
    return true;
}

}  // namespace skia_port
