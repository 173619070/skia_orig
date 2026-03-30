/*
 * Minimal direct-context privileged view for ported Ganesh runtime adapters.
 */

#ifndef GrDirectContextPriv_DEFINED
#define GrDirectContextPriv_DEFINED

#include "include/gpu/ganesh/GrDirectContext.h"

class GrDirectContextPriv {
public:
    explicit GrDirectContextPriv(GrDirectContext* directContext)
            : fDirectContext(directContext) {}

    GrProxyProvider* proxyProvider() const {
        return fDirectContext ? fDirectContext->proxyProvider() : nullptr;
    }

    const GrCaps* caps() const {
        return fDirectContext ? fDirectContext->GrRecordingContext::priv().caps() : nullptr;
    }

private:
    GrDirectContext* fDirectContext = nullptr;
};

inline GrDirectContextPriv GrDirectContext::priv() {
    return GrDirectContextPriv(this);
}

inline const GrDirectContextPriv GrDirectContext::priv() const {  // NOLINT(readability-const-return-type)
    return GrDirectContextPriv(const_cast<GrDirectContext*>(this));
}

#endif
