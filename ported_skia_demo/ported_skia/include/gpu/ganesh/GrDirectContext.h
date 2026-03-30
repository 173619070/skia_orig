/*
 * Minimal direct-context shell for ported Ganesh runtime adapters.
 */

#ifndef GrDirectContext_DEFINED
#define GrDirectContext_DEFINED

#include "include/gpu/ganesh/GrRecordingContext.h"
#include "src/gpu/ganesh/GrProxyProvider.h"

class GrDirectContextPriv;

class GrDirectContext : public GrRecordingContext {
public:
    explicit GrDirectContext(GrCaps* caps = nullptr)
            : GrRecordingContext(caps)
            , fProxyProvider(caps) {}

    GrDirectContextPriv priv();
    const GrDirectContextPriv priv() const;  // NOLINT(readability-const-return-type)

private:
    friend class GrDirectContextPriv;

    GrProxyProvider* proxyProvider() { return &fProxyProvider; }
    const GrProxyProvider* proxyProvider() const { return &fProxyProvider; }

    GrProxyProvider fProxyProvider;
};

#endif
