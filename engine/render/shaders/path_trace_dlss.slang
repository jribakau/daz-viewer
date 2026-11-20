// The path tracer as a frame for DLSS Ray Reconstruction (path_trace.slang): one sample of each pixel
// at the network's input size, through the frame's jitter, with the guides it denoises it by.

#define FV_DLSS_FRAME 1
#include "path_trace.slang"
