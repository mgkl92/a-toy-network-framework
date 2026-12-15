#pragma once

namespace mgkl {

class NonCopyable {
public:
    NonCopyable(const NonCopyable &) = delete;
    NonCopyable & operator=(const NonCopyable &) = delete;

protected:
    NonCopyable() = default;
    ~NonCopyable() = default;
};

}  // namespace mgkl
