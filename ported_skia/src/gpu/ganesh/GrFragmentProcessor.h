/*
 * Copyright 2014 Google Inc.
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#ifndef GrFragmentProcessor_DEFINED
#define GrFragmentProcessor_DEFINED

#include "include/private/gpu/ganesh/GrTypesPriv.h"
#include "src/gpu/ganesh/GrProcessor.h"

#include <cstddef>
#include <memory>
#include <new>
#include <utility>

class GrFragmentProcessor : public GrProcessor {
public:
    class ProgramImpl;

    static std::unique_ptr<GrFragmentProcessor> Compose(std::unique_ptr<GrFragmentProcessor> f,
                                                        std::unique_ptr<GrFragmentProcessor> g);

    virtual ~GrFragmentProcessor() = default;

    bool isEqual(const GrFragmentProcessor& that) const {
        return this->classID() == that.classID() && this->onIsEqual(that);
    }

    void visitProxies(const GrVisitProxyFunc& func) const {
        this->onVisitProxies(func);
    }

    virtual std::unique_ptr<GrFragmentProcessor> clone() const = 0;

protected:
    explicit GrFragmentProcessor(ClassID classID) : INHERITED(classID) {}
    explicit GrFragmentProcessor(const GrFragmentProcessor& src) : INHERITED(src.classID()) {}

private:
    class ComposeFragmentProcessor;

    virtual bool onIsEqual(const GrFragmentProcessor&) const = 0;
    virtual void onVisitProxies(const GrVisitProxyFunc&) const {}

    using INHERITED = GrProcessor;
};

class GrFragmentProcessor::ProgramImpl {
public:
    virtual ~ProgramImpl() = default;
};

class GrFragmentProcessor::ComposeFragmentProcessor final : public GrFragmentProcessor {
public:
    ComposeFragmentProcessor(std::unique_ptr<GrFragmentProcessor> f,
                             std::unique_ptr<GrFragmentProcessor> g)
            : INHERITED(kSeriesFragmentProcessor_ClassID)
            , fF(std::move(f))
            , fG(std::move(g)) {}

    static void* operator new(size_t size) { return ::operator new(size); }
    static void operator delete(void* p) { ::operator delete(p); }

    const char* name() const override { return "SeriesFragmentProcessor"; }

    std::unique_ptr<GrFragmentProcessor> clone() const override {
        return std::unique_ptr<GrFragmentProcessor>(new ComposeFragmentProcessor(
                fF ? fF->clone() : nullptr,
                fG ? fG->clone() : nullptr));
    }

private:
    static bool Equal(const GrFragmentProcessor* a, const GrFragmentProcessor* b) {
        if (a == b) {
            return true;
        }
        return a && b && a->isEqual(*b);
    }

    bool onIsEqual(const GrFragmentProcessor& that) const override {
        const auto& other = static_cast<const ComposeFragmentProcessor&>(that);
        return Equal(fF.get(), other.fF.get()) && Equal(fG.get(), other.fG.get());
    }

    void onVisitProxies(const GrVisitProxyFunc& func) const override {
        if (fF) {
            fF->visitProxies(func);
        }
        if (fG) {
            fG->visitProxies(func);
        }
    }

    std::unique_ptr<GrFragmentProcessor> fF;
    std::unique_ptr<GrFragmentProcessor> fG;

    using INHERITED = GrFragmentProcessor;
};

inline std::unique_ptr<GrFragmentProcessor> GrFragmentProcessor::Compose(
        std::unique_ptr<GrFragmentProcessor> f,
        std::unique_ptr<GrFragmentProcessor> g) {
    if (!f) {
        return g;
    }
    if (!g) {
        return f;
    }
    return std::unique_ptr<GrFragmentProcessor>(
            new ComposeFragmentProcessor(std::move(f), std::move(g)));
}

#endif
