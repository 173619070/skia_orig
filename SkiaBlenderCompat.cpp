#include "include/core/SkBlender.h"
#include "src/core/SkBlenderBase.h"

#include <optional>

namespace {

class ModeBlender final : public SkBlenderBase {
public:
    explicit ModeBlender(SkBlendMode mode) : fMode(mode) {}

    Factory getFactory() const override { return nullptr; }
    const char* getTypeName() const override { return "ModeBlenderCompat"; }
    BlenderType type() const override { return BlenderType::kBlendMode; }
    std::optional<SkBlendMode> asBlendMode() const override { return fMode; }
    bool onAppendStages(const SkStageRec&) const override { return false; }

private:
    SkBlendMode fMode;
};

}  // namespace

sk_sp<SkBlender> SkBlender::Mode(SkBlendMode mode) {
    return sk_sp<SkBlender>(new ModeBlender(mode));
}
