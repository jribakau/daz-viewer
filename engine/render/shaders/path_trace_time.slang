// The path tracer's still for Display › Time (path_trace.slang): each sample traced as the picture's,
// timed by the GPU's clock (VK_KHR_shader_clock), and shown as its pixel's time against the frame's
// average, the frame's time summed by what each pixel's camera ray met first.

#define FV_PIXEL_TIME 1
#include "path_trace.slang"
