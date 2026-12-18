#pragma once

namespace pf::compute
{
// The editable profile and the native plan use different string types.
// Keep the rules for dormant and inherited finishing tools identical.
template<class Cut>
const auto& cutToolFor(const Cut& cut, bool finishing)
{
    return finishing && cut.finishPass && cut.finishTool.size() != 0 ? cut.finishTool : cut.tool;
}

enum class CutStages { None, Single, Both, RoughOnly, FinishOnly };

template<class Cut, class Id>
CutStages cutStages(const Cut& cut, const Id& id)
{
    if (!cut.finishPass)
        return cut.tool == id ? CutStages::Single : CutStages::None;
    const bool finishes = cutToolFor(cut, true) == id;
    if (cut.tool == id)
        return finishes ? CutStages::Both : CutStages::RoughOnly;
    return finishes ? CutStages::FinishOnly : CutStages::None;
}
} // namespace pf::compute
