#include "include/core/SkData.h"
#include "include/core/SkFlattenable.h"

SkFlattenable::Factory SkFlattenable::NameToFactory(const char[]) {
    return nullptr;
}

const char* SkFlattenable::FactoryToName(Factory) {
    return nullptr;
}

void SkFlattenable::Register(const char[], Factory) {}

sk_sp<SkData> SkFlattenable::serialize(const SkSerialProcs*) const {
    return nullptr;
}

size_t SkFlattenable::serialize(void*, size_t, const SkSerialProcs*) const {
    return 0;
}

sk_sp<SkFlattenable> SkFlattenable::Deserialize(Type, const void*, size_t,
                                                const SkDeserialProcs*) {
    return nullptr;
}

void SkFlattenable::PrivateInitializer::InitEffects() {}
void SkFlattenable::PrivateInitializer::InitImageFilters() {}
void SkFlattenable::RegisterFlattenablesIfNeeded() {}
void SkFlattenable::Finalize() {}
