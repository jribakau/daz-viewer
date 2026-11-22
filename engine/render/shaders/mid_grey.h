// Mid grey: the reflectance a light meter exposes for, which the picture's stops are counted from
// (Display › Exposure's bands, local exposure's curve, the pixel readout's stops) and the scene's
// photometry is calibrated by (scene::kMidGrey). One value for the shaders and C++.
#ifndef FV_MID_GREY_H
#define FV_MID_GREY_H

/// Mid grey's reflectance, as the shaders (shaderio::kMidGrey) and the scene (scene::kMidGrey) take it
#define FV_MID_GREY 0.18

#ifdef __cplusplus
namespace fv::render::shaderio {
/// Mid grey's reflectance (FV_MID_GREY)
inline constexpr float kMidGrey = float(FV_MID_GREY);
}  // namespace fv::render::shaderio
#else
/// Mid grey's reflectance (FV_MID_GREY)
static const float kMidGrey = float(FV_MID_GREY);
#endif

#endif
