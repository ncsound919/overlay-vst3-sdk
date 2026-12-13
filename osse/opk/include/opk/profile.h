#pragma once

// Profiling hooks. With OPK_ENABLE_TRACY=ON these map to Tracy zones; in a
// normal build they compile to nothing. Never include Tracy directly.

#if defined(OPK_TRACY_ENABLE) && OPK_TRACY_ENABLE
#include <tracy/Tracy.hpp>
#define OPK_PROFILE_SCOPE(name) ZoneScopedN(name)
#define OPK_PROFILE_FRAME() FrameMark
#define OPK_PROFILE_PLOT(name, value) TracyPlot(name, value)
#else
#define OPK_PROFILE_SCOPE(name) ((void)0)
#define OPK_PROFILE_FRAME() ((void)0)
#define OPK_PROFILE_PLOT(name, value) ((void)0)
#endif
