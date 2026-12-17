#include "selfsynth/common/rng.hpp"

// Rng is header-only by design; this translation unit keeps the module a real
// static library and gives future common utilities a home.
namespace selfsynth::common {

static_assert(Rng{42}.next() != Rng{43}.next(), "seeds must produce distinct streams");

} // namespace selfsynth::common
