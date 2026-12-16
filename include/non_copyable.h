#ifndef MGKL_INCLUDE_NON_COPYABLE_H_
#define MGKL_INCLUDE_NON_COPYABLE_H_

namespace mgkl {

class NonCopyable {
 public:
  NonCopyable(const NonCopyable&) = delete;
  NonCopyable& operator=(const NonCopyable&) = delete;

 protected:
  NonCopyable() = default;
  ~NonCopyable() = default;
};

}  // namespace mgkl

#endif  // MGKL_INCLUDE_NON_COPYABLE_H_
