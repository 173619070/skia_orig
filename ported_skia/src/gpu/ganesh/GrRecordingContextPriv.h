#pragma once

#include "src/base/SkArenaAlloc.h"
#include "src/gpu/ganesh/GrCaps.h"

class GrProgramInfo;

class GrRecordingContextPriv {
public:
    explicit GrRecordingContextPriv(GrCaps* caps = nullptr)
            : fCaps(caps) {}

    SkArenaAlloc* recordTimeAllocator() { return &fArena; }
    const GrCaps* caps() const { return fCaps; }

    void recordProgramInfo(const GrProgramInfo*) {}

private:
    GrCaps* fCaps = nullptr;
    SkArenaAlloc fArena{1024 * 16};
};
