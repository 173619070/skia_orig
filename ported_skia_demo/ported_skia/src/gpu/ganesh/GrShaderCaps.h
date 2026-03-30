#pragma once

struct GrShaderCaps {
    bool infinitySupport() const { return fInfinitySupport; }
    bool vertexIDSupport() const { return fVertexIDSupport; }
    void setInfinitySupport(bool v) { fInfinitySupport = v; }
    void setVertexIDSupport(bool v) { fVertexIDSupport = v; }

    bool fInfinitySupport = false;
    bool fVertexIDSupport = true;
};
