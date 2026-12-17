#pragma once

#include <stdexcept>

namespace pf::compute
{
enum class ComputeErrorCode
{
    DimensionOutOfRange,
    InvalidPassParameters,
    SubResolutionPass,
    PassLimit,
};

class ComputeError final : public std::invalid_argument
{
  public:
    ComputeError(ComputeErrorCode code, const char* message) : std::invalid_argument(message), reason(code) {}
    ComputeErrorCode code() const noexcept { return reason; }

  private:
    ComputeErrorCode reason;
};
} // namespace pf::compute
