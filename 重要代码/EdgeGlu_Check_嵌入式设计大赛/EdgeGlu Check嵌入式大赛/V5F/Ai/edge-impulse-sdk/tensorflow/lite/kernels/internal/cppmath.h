#ifndef TENSORFLOW_LITE_KERNELS_INTERNAL_CPPMATH_H_
#define TENSORFLOW_LITE_KERNELS_INTERNAL_CPPMATH_H_

#include <cmath>
#include <math.h>

// GCC 8.2 workaround: round and expm1 not in std namespace
namespace std {
#ifndef __STRICT_ANSI__
  using ::round;
  using ::roundf;
  using ::expm1;
  using ::expm1f;
#endif
}

namespace tflite {

template <typename T>
T TfLiteRound(T x) {
  return ::round(x);
}

template <typename T>
T TfLiteExpm1(T x) {
  return ::expm1(x);
}

}  // namespace tflite

#endif  // TENSORFLOW_LITE_KERNELS_INTERNAL_CPPMATH_H_
