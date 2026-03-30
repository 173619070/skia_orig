#pragma once

#include "src/gpu/ganesh/GrRecordingContextPriv.h"

class GrRecordingContext {
public:
    explicit GrRecordingContext(GrCaps* caps = nullptr) : fPriv(caps) {}

    GrRecordingContextPriv& priv() { return fPriv; }
    const GrRecordingContextPriv& priv() const { return fPriv; }

private:
    GrRecordingContextPriv fPriv;
};
