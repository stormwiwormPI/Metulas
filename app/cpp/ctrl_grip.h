// Where a controller model lies in the hand. All of Metulas' controller models and hand poses share one frame; this says where that frame is seen from
// the grip pose, which the headset defines on the real controller itself. Used by Metulas (main.cpp) and by the menu inside games (xr_shim.cpp).
#pragma once
#include <sys/system_properties.h>
struct CtrlGrip { V3 p; Q4 q; };
// Touch Plus (Quest 3 and 3S). Metulas' own Quest 3 model was laid over the headset's (XR_FB_render_model, whose origin is the grip pose): 1.3 mm apart on average.
// The other controllers have another shape, so each has its own numbers: the handle, the plate and the trigger lie on those of the real one.
static const CtrlGrip CTRL_PLUS[8][2] = {
    {{{.0028f, -.0178f, -.0465f}, {-.4555f, -.0294f, .0969f, .8844f}}, {{-.0026f, -.0174f, -.0466f}, {-.4572f, .0290f, -.1072f, .8824f}}},  // Quest 2
    {{{.0017f, -.0201f, -.0433f}, {-.4901f, .0015f, .0808f, .8679f}}, {{-.0016f, -.0196f, -.0433f}, {-.4921f, -.0014f, -.0910f, .8658f}}},  // Quest 1
    {{{.0029f, -.0203f, -.0496f}, {-.4979f, -.0301f, .1127f, .8594f}}, {{-.0027f, -.0199f, -.0496f}, {-.4994f, .0302f, -.1230f, .8571f}}},  // Quest 3
    {{{.0018f, -.0194f, -.0497f}, {-.4724f, -.0319f, .1236f, .8721f}}, {{-.0016f, -.0190f, -.0497f}, {-.4739f, .0317f, -.1339f, .8698f}}},  // Quest Pro
    {{{.0044f, -.0144f, -.0422f}, {-.4568f, -.0111f, -.0263f, .8891f}}, {{-.0042f, -.0139f, -.0422f}, {-.4593f, .0111f, .0159f, .8881f}}},  // Rift
    {{{.0040f, -.0216f, -.0500f}, {-.4327f, -.0864f, .1448f, .8856f}}, {{-.0038f, -.0211f, -.0500f}, {-.4336f, .0856f, -.1552f, .8835f}}},  // Go
    {{{-.0112f, -.0235f, -.0487f}, {-.4979f, -.0301f, .1127f, .8594f}}, {{.0113f, -.0234f, -.0486f}, {-.4994f, .0302f, -.1230f, .8571f}}},  // Index
    {{{.0106f, -.0175f, -.0549f}, {-.4504f, -.1277f, .1113f, .8766f}}, {{-.0103f, -.0170f, -.0549f}, {-.4511f, .1272f, -.1218f, .8749f}}},  // Steam Frame
};
static bool gCtrlOther = false;        // a Quest 3 that is used with Quest Pro controllers
/** nullptr on devices whose own controller model hasn't been measured; those keep the old way, from the aim pose. */
static const CtrlGrip *ctrlGrip(int h, int model) {
    static int plus = -1;
    if (plus < 0) { char m[PROP_VALUE_MAX] = ""; __system_property_get("ro.product.model", m); plus = strstr(m, "Quest 3") != nullptr; }
    return plus == 1 && !gCtrlOther ? &CTRL_PLUS[model < 0 || model > 7 ? 2 : model][h] : nullptr;
}
