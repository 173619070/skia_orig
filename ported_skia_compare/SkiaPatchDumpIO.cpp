#include "SkiaPatchDumpIO.h"

#include <cstdint>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

namespace skia_port {

namespace {

constexpr char kMagic[8] = {'S', 'K', 'P', 'A', 'T', 'C', 'H', '1'};
constexpr uint32_t kVersion = 1;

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
    in->read(static_cast<char*>(data), static_cast<std::streamsize>(size));
    if (in->gcount() != static_cast<std::streamsize>(size)) {
        set_error(error, "unexpected EOF while reading dump");
        return false;
    }
    return true;
}

template <typename T>
static bool write_scalar(std::ofstream* out, T value, std::string* error) {
    return write_bytes(out, &value, sizeof(T), error);
}

template <typename T>
static bool read_scalar(std::ifstream* in, T* value, std::string* error) {
    return read_bytes(in, value, sizeof(T), error);
}

static bool write_u32(std::ofstream* out, uint32_t value, std::string* error) {
    return write_scalar<uint32_t>(out, value, error);
}

static bool write_i32(std::ofstream* out, int32_t value, std::string* error) {
    return write_scalar<int32_t>(out, value, error);
}

static bool read_u32(std::ifstream* in, uint32_t* value, std::string* error) {
    return read_scalar<uint32_t>(in, value, error);
}

static bool read_i32(std::ifstream* in, int32_t* value, std::string* error) {
    return read_scalar<int32_t>(in, value, error);
}

static bool read_vector(std::ifstream* in,
                        uint32_t size,
                        std::vector<uint8_t>* out,
                        std::string* error) {
    if (!out) {
        set_error(error, "read_vector: output pointer is null");
        return false;
    }
    out->clear();
    if (size == 0) {
        return true;
    }
    out->resize(size);
    return read_bytes(in, out->data(), size, error);
}

}  // namespace

bool WritePatchDumpFile(const std::string& dumpPath,
                        const std::vector<PatchBufferData>& patches,
                        std::string* error) {
    std::ofstream out(dumpPath, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        set_error(error, "failed to open dump file for writing: " + dumpPath);
        return false;
    }

    if (!write_bytes(&out, kMagic, sizeof(kMagic), error)) {
        return false;
    }
    if (!write_u32(&out, kVersion, error)) {
        return false;
    }
    if (patches.size() > static_cast<size_t>(std::numeric_limits<uint32_t>::max())) {
        set_error(error, "too many shapes to write");
        return false;
    }
    if (!write_u32(&out, static_cast<uint32_t>(patches.size()), error)) {
        return false;
    }

    for (const PatchBufferData& patch : patches) {
        if (patch.chunks.size() > static_cast<size_t>(std::numeric_limits<uint32_t>::max())) {
            set_error(error, "too many chunks in one shape");
            return false;
        }
        if (patch.data.size() > static_cast<size_t>(std::numeric_limits<uint32_t>::max()) ||
            patch.fixedVertexBufferTemplate.size() >
                static_cast<size_t>(std::numeric_limits<uint32_t>::max()) ||
            patch.fixedIndexBufferTemplate.size() >
                static_cast<size_t>(std::numeric_limits<uint32_t>::max())) {
            set_error(error, "shape payload too large");
            return false;
        }

        if (!write_u32(&out, patch.patchStrideBytes, error) ||
            !write_u32(&out, patch.patchCount, error) ||
            !write_u32(&out, patch.attribMask, error) ||
            !write_u32(&out, patch.preallocPatchCount, error) ||
            !write_i32(&out, patch.requiredResolveLevel, error) ||
            !write_i32(&out, patch.maxFixedCountVertexCount, error) ||
            !write_u32(&out, patch.fixedVertexStrideBytes, error) ||
            !write_u32(&out, patch.fixedVertexCount, error) ||
            !write_u32(&out, patch.fixedIndexCount, error) ||
            !write_u32(&out, static_cast<uint32_t>(patch.chunks.size()), error) ||
            !write_u32(&out, static_cast<uint32_t>(patch.data.size()), error) ||
            !write_u32(&out, static_cast<uint32_t>(patch.fixedVertexBufferTemplate.size()), error) ||
            !write_u32(&out, static_cast<uint32_t>(patch.fixedIndexBufferTemplate.size()), error)) {
            return false;
        }

        for (const PatchBufferData::Chunk& chunk : patch.chunks) {
            if (!write_u32(&out, chunk.basePatch, error) ||
                !write_u32(&out, chunk.patchCount, error) ||
                !write_u32(&out, chunk.byteOffset, error) ||
                !write_u32(&out, chunk.byteSize, error)) {
                return false;
            }
        }

        if (!patch.data.empty() &&
            !write_bytes(&out, patch.data.data(), patch.data.size(), error)) {
            return false;
        }
        if (!patch.fixedVertexBufferTemplate.empty() &&
            !write_bytes(&out,
                         patch.fixedVertexBufferTemplate.data(),
                         patch.fixedVertexBufferTemplate.size(),
                         error)) {
            return false;
        }
        if (!patch.fixedIndexBufferTemplate.empty() &&
            !write_bytes(&out,
                         patch.fixedIndexBufferTemplate.data(),
                         patch.fixedIndexBufferTemplate.size(),
                         error)) {
            return false;
        }
    }

    if (!out.good()) {
        set_error(error, "failed to finalize dump file: " + dumpPath);
        return false;
    }
    return true;
}

bool ReadPatchDumpFile(const std::string& dumpPath,
                       std::vector<PatchBufferData>* outPatches,
                       std::string* error) {
    if (!outPatches) {
        set_error(error, "outPatches is null");
        return false;
    }

    std::ifstream in(dumpPath, std::ios::binary);
    if (!in.is_open()) {
        set_error(error, "failed to open dump file for reading: " + dumpPath);
        return false;
    }

    char magic[sizeof(kMagic)] = {};
    if (!read_bytes(&in, magic, sizeof(magic), error)) {
        return false;
    }
    for (size_t i = 0; i < sizeof(kMagic); ++i) {
        if (magic[i] != kMagic[i]) {
            set_error(error, "invalid patch dump magic");
            return false;
        }
    }

    uint32_t version = 0;
    if (!read_u32(&in, &version, error)) {
        return false;
    }
    if (version != kVersion) {
        set_error(error, "unsupported patch dump version");
        return false;
    }

    uint32_t shapeCount = 0;
    if (!read_u32(&in, &shapeCount, error)) {
        return false;
    }

    outPatches->clear();
    outPatches->reserve(shapeCount);

    for (uint32_t i = 0; i < shapeCount; ++i) {
        PatchBufferData patch;
        uint32_t chunkCount = 0;
        uint32_t dataSize = 0;
        uint32_t fixedVBSize = 0;
        uint32_t fixedIBSize = 0;
        int32_t requiredResolveLevel = 0;
        int32_t maxFixedCountVertexCount = 0;

        if (!read_u32(&in, &patch.patchStrideBytes, error) ||
            !read_u32(&in, &patch.patchCount, error) ||
            !read_u32(&in, &patch.attribMask, error) ||
            !read_u32(&in, &patch.preallocPatchCount, error) ||
            !read_i32(&in, &requiredResolveLevel, error) ||
            !read_i32(&in, &maxFixedCountVertexCount, error) ||
            !read_u32(&in, &patch.fixedVertexStrideBytes, error) ||
            !read_u32(&in, &patch.fixedVertexCount, error) ||
            !read_u32(&in, &patch.fixedIndexCount, error) ||
            !read_u32(&in, &chunkCount, error) ||
            !read_u32(&in, &dataSize, error) ||
            !read_u32(&in, &fixedVBSize, error) ||
            !read_u32(&in, &fixedIBSize, error)) {
            return false;
        }

        patch.requiredResolveLevel = requiredResolveLevel;
        patch.maxFixedCountVertexCount = maxFixedCountVertexCount;

        patch.chunks.resize(chunkCount);
        for (uint32_t c = 0; c < chunkCount; ++c) {
            PatchBufferData::Chunk chunk;
            if (!read_u32(&in, &chunk.basePatch, error) ||
                !read_u32(&in, &chunk.patchCount, error) ||
                !read_u32(&in, &chunk.byteOffset, error) ||
                !read_u32(&in, &chunk.byteSize, error)) {
                return false;
            }
            patch.chunks[c] = chunk;
        }

        if (!read_vector(&in, dataSize, &patch.data, error) ||
            !read_vector(&in, fixedVBSize, &patch.fixedVertexBufferTemplate, error) ||
            !read_vector(&in, fixedIBSize, &patch.fixedIndexBufferTemplate, error)) {
            return false;
        }

        outPatches->push_back(std::move(patch));
    }

    return true;
}

}  // namespace skia_port

