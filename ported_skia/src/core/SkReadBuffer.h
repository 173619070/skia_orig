/*
 * Copyright 2011 Google Inc.
 *
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 */

#ifndef SkReadBuffer_DEFINED
#define SkReadBuffer_DEFINED

#include "include/core/SkPathEffect.h"
#include "include/core/SkRefCnt.h"
#include "include/core/SkScalar.h"
#include "include/core/SkSerialProcs.h"
#include "include/core/SkSpan.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

class SkData;

class SkReadBuffer {
public:
    SkReadBuffer() = default;
    SkReadBuffer(const void* data, size_t size) {
        this->setMemory(data, size);
    }

    void setMemory(const void* data, size_t size) {
        fBase = static_cast<const uint8_t*>(data);
        fCurr = fBase;
        fStop = fBase + size;
        fError = false;
    }

    SkScalar readScalar() {
        SkScalar value = 0;
        if (!this->readPod(&value)) {
            return 0;
        }
        return value;
    }

    int32_t readInt() {
        int32_t value = 0;
        if (!this->readPod(&value)) {
            return 0;
        }
        return value;
    }

    uint32_t getArrayCount() {
        uint32_t value = 0;
        if (!this->readPod(&value)) {
            return 0;
        }
        return value;
    }

    bool readScalarArray(SkSpan<SkScalar> array) {
        const size_t bytes = array.size_bytes();
        if (!this->validate(bytes <= this->available())) {
            return false;
        }
        if (bytes != 0) {
            std::memcpy(array.data(), fCurr, bytes);
            fCurr += bytes;
        }
        return true;
    }

    template <typename T>
    bool validateCanReadN(size_t n) {
        return this->validate(n <= (this->available() / sizeof(T)));
    }

    bool validate(bool isValid) {
        if (!isValid) {
            fError = true;
        }
        return !fError;
    }

    size_t available() const {
        return static_cast<size_t>(fStop - fCurr);
    }

    sk_sp<SkPathEffect> readPathEffect() { return nullptr; }
    void setDeserialProcs(const SkDeserialProcs& procs) { fProcs = procs; }
    const SkDeserialProcs& getDeserialProcs() const { return fProcs; }

private:
    template <typename T>
    bool readPod(T* value) {
        if (!this->validate(sizeof(T) <= this->available())) {
            *value = T{};
            return false;
        }
        std::memcpy(value, fCurr, sizeof(T));
        fCurr += sizeof(T);
        return true;
    }

    const uint8_t* fBase = nullptr;
    const uint8_t* fCurr = nullptr;
    const uint8_t* fStop = nullptr;
    bool fError = false;
    SkDeserialProcs fProcs;
};

#endif
