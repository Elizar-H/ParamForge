#pragma once

#include "nc_circular_candidate.h"
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pf::compute::qualified_job
{
// Offline engineering qualification only. Arc drafts and geometry previews
// cannot create this type through any app release/Parameters API.
enum class MotionKind { Rapid, Line, CircularCw, CircularCcw };
enum class Passage { Park, Air, Cut };
struct Intent
{
    MotionKind kind = MotionKind::Rapid;
    Passage passage = Passage::Air;
    XzTickPoint from, to, center;
    std::int64_t feedQTicks = 0; // 1/10000 mm/rev; zero for rapid.
    bool operator==(const Intent&) const = default;
};

struct Bounds
{
    std::int64_t minZ = 0, maxZ = 0, minR = 0, maxR = 0; // physical 1/20000 mm
    bool operator==(const Bounds&) const = default;
};
struct Setup
{
    std::string id, transition; // canonical offline 010/020 and operation suffix
    XzTickPoint park;
    Bounds travel;
    int tool = 0, corrector = 0, rpm = 0, maxRpm = 0;
    std::vector<Intent> moves; // including explicit Park anchor and return
    bool operator==(const Setup&) const = default;
};
struct Plan
{
    XzArcContract controller = XzArcContract::Unknown;
    std::string sourceSha256, evidenceSha256, qualificationId;
    std::array<Setup, 2> setups;
};
struct Programs
{
    std::string revision;
    std::array<std::string, 2> text;
};
struct Verification
{
    std::array<std::vector<Intent>, 2> moves;
    std::array<double, 2> cuttingMinutes{};
    std::string diagnostic;
    explicit operator bool() const { return diagnostic.empty(); }
};
} // namespace pf::compute::qualified_job
